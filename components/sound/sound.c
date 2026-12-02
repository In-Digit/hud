/*
 * sound — реализация. См. sound.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "sound.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

#include "esp_log.h"
#include "bsp_board_extra.h"
#include "audio_player.h"

static const char *TAG = "SND";

#define QUEUE_LEN     4
#define PATH_LEN      128
#define TASK_STACK    4096
#define TASK_PRIO     5

typedef struct {
    char    path[PATH_LEN];
    bool    important;
} play_req_t;

static QueueHandle_t      s_queue = NULL;
static SemaphoreHandle_t  s_done  = NULL;   /* сигнал «проиграно» от плеера */
static TaskHandle_t       s_task  = NULL;
static SemaphoreHandle_t  s_lock  = NULL;

static bool     s_initialized   = false;
static volatile bool s_playing  = false;
static volatile bool s_stop_req = false;
static volatile bool s_cur_important = false;
static uint8_t  s_volume = SOUND_VOL_NORMAL;

/* ------------------------------------------------------------------------- */
/*  Callback плеера                                                          */
/* ------------------------------------------------------------------------- */
/*
 * ВАЖНО: audio_player_play() НЕ блокирующая — она лишь ставит событие
 * в очередь плеера и сразу возвращается. Файл продолжает читаться
 * в задаче плеера.
 *
 * Поэтому закрывать FILE* сразу после вызова НЕЛЬЗЯ: плеер ещё читает,
 * и получаем assert spinlock_acquire -> PANIC. Ровно это и случилось.
 *
 * Ждём события IDLE: оно означает «проиграл всё и освободился».
 */
static void player_cb(audio_player_cb_ctx_t *ctx)
{
    if (ctx == NULL) {
        return;
    }
    if (ctx->audio_event == AUDIO_PLAYER_CALLBACK_EVENT_IDLE) {
        if (s_done) {
            xSemaphoreGive(s_done);
        }
    }
}

/* ------------------------------------------------------------------------- */
/*  Задача воспроизведения                                                   */
/* ------------------------------------------------------------------------- */

static void sound_task(void *arg)
{
    (void)arg;
    play_req_t req;

    while (1) {
        if (xQueueReceive(s_queue, &req, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        /* Файла нет — молча пропускаем (на карте может не быть всех фраз). */
        struct stat st;
        if (stat(req.path, &st) != 0) {
            ESP_LOGW(TAG, "нет файла %s", req.path);
            continue;
        }

        FILE *f = fopen(req.path, "rb");
        if (f == NULL) {
            ESP_LOGW(TAG, "не открыть %s", req.path);
            continue;
        }

        s_stop_req = false;
        s_cur_important = req.important;
        s_playing = true;

        ESP_LOGI(TAG, "играю %s (важный=%d)", req.path, (int)req.important);
        esp_err_t err = audio_player_play(f);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "воспроизведение не удалось: %s", esp_err_to_name(err));
            /* При ошибке плеер файл НЕ забрал — закрываем сами. */
            fclose(f);
            s_playing = false;
            s_cur_important = false;
            continue;
        }

        /* ВАЖНО: fclose НЕ ДЕЛАЕМ.
         *
         * Документация audio_player.h: если audio_player_play вернул ESP_OK,
         * файл будет закрыт самим плеером по завершении (или при ошибке).
         * Двойное закрытие ломает внутренние структуры newlib и даёт
         * assert spinlock_acquire -> PANIC. Именно это и падало.
         */

        /* Ждём IDLE, чтобы не запускать следующий файл поверх текущего. */
        if (xSemaphoreTake(s_done, pdMS_TO_TICKS(60000)) != pdTRUE) {
            ESP_LOGW(TAG, "таймаут воспроизведения %s", req.path);
            audio_player_stop();
        }

        s_playing = false;
        s_cur_important = false;
        ESP_LOGI(TAG, "проиграно %s", req.path);
    }
}

/* ------------------------------------------------------------------------- */
/*  Публичный API                                                            */
/* ------------------------------------------------------------------------- */

esp_err_t sound_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        if (s_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    esp_err_t err = bsp_extra_codec_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "кодек не инициализирован: %s (звука не будет)",
                 esp_err_to_name(err));
        return err;
    }

    err = bsp_extra_player_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "плеер не инициализирован: %s", esp_err_to_name(err));
        return err;
    }

    if (s_done == NULL) {
        s_done = xSemaphoreCreateBinary();
        if (s_done == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    /* Регистрируем свой callback через bsp_extra: он сам проксирует
     * события плеера (свой callback уже занят внутри bsp_extra,
     * напрямую audio_player_callback_register его бы перезаписал). */
    bsp_extra_player_register_callback(player_cb, NULL);

    if (s_queue == NULL) {
        s_queue = xQueueCreate(QUEUE_LEN, sizeof(play_req_t));
        if (s_queue == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    if (s_task == NULL) {
        if (xTaskCreate(sound_task, "sound", TASK_STACK, NULL, TASK_PRIO, &s_task) != pdPASS) {
            return ESP_ERR_NO_MEM;
        }
    }

    /* Громкость по умолчанию — обычная (25%). BOOT выставит свою. */
    sound_set_volume(SOUND_VOL_NORMAL);

    s_initialized = true;
    ESP_LOGI(TAG, "движок звука готов, громкость %u%%", s_volume);
    return ESP_OK;
}

void sound_set_volume(uint8_t percent)
{
    if (percent > 100) {
        percent = 100;
    }
    s_volume = percent;
    if (s_initialized) {
        bsp_extra_codec_volume_set((int)percent, NULL);
    }
}

uint8_t sound_get_volume(void)
{
    return s_volume;
}

void sound_play(uint8_t event_id, bool important)
{
    char path[PATH_LEN];

    if (!s_initialized) {
        ESP_LOGW(TAG, "движок не готов, пропускаю событие %u", event_id);
        return;
    }

    if (event_id == 0) {
        snprintf(path, sizeof(path), "%s", SOUND_BOOT_FILE);
    } else {
        snprintf(path, sizeof(path), SOUND_DIR "/%02u.MP3", event_id);
    }

    sound_play_file(path, important);
}

void sound_play_file(const char *path, bool important)
{
    if (!s_initialized || path == NULL) {
        return;
    }

    /* Играет важный, а просим обычный — отбрасываем. */
    if (s_playing && s_cur_important && !important) {
        ESP_LOGD(TAG, "играет важный звук, обычный отброшен");
        return;
    }

    play_req_t req;
    snprintf(req.path, sizeof(req.path), "%s", path);
    req.important = important;

    if (important && s_playing && !s_cur_important) {
        /* Важный пришёл, пока играет обычный — прерываем. */
        ESP_LOGI(TAG, "важный звук прерывает обычный");
        audio_player_stop();
    }

    if (xQueueSend(s_queue, &req, pdMS_TO_TICKS(100)) != pdTRUE) {
        ESP_LOGW(TAG, "очередь звуков переполнена, пропускаю %s", path);
    }
}

void sound_stop(void)
{
    s_stop_req = true;
    if (s_initialized) {
        audio_player_stop();
    }
}

bool sound_is_playing(void)
{
    return s_playing;
}
