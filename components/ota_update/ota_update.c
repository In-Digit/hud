/*
 * ota_update — обновление прошивки по воздуху через файл на SD.
 * См. ota_update.h
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "ota_update.h"

#include <string.h>
#include <stdio.h>
#include <sys/stat.h>
#include <errno.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_app_format.h"
#include "esp_system.h"
#include "esp_timer.h"

#include "logger.h"
#include "data_source.h"
#include "triplog.h"
#include "sound.h"
#include "trip.h"

static const char *TAG = "OTA";

/* Сколько ждать после записи образа перед перезагрузкой — чтобы лог
 * успел уйти на карту. */
#define OTA_REBOOT_DELAY_MS   1500

/* Предохранитель для осушения логгера: 64 порции по 1 КБ. */
#define OTA_DRAIN_MAX_CHUNKS  64

#define OTA_CHUNK_SIZE        4096

static ota_progress_t s_prog;
static bool           s_running = false;

/* ------------------------------------------------------------------------- */

static void set_state(ota_state_t st, int pct, const char *msg)
{
    s_prog.state = st;
    s_prog.percent = pct;
    if (msg != NULL) {
        snprintf(s_prog.message, sizeof(s_prog.message), "%s", msg);
    }
    ESP_LOGI(TAG, "состояние=%d %d%% %s", (int)st, pct,
             s_prog.message[0] ? s_prog.message : "");
}

static bool file_size_ok(const char *path, uint32_t *out_size)
{
    struct stat st;
    if (stat(path, &st) != 0) {
        return false;
    }
    if (st.st_size <= 0 || (uint32_t)st.st_size > OTA_MAX_IMAGE_BYTES) {
        ESP_LOGW(TAG, "размер %ld вне допустимого (макс %u)",
                 (long)st.st_size, (unsigned)OTA_MAX_IMAGE_BYTES);
        return false;
    }
    *out_size = (uint32_t)st.st_size;
    return true;
}

/* Проверить заголовок образа: магия, проект. */
static esp_err_t check_image(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        ESP_LOGW(TAG, "не открыть %s (errno=%d)", path, errno);
        return ESP_ERR_NOT_FOUND;
    }

    esp_app_desc_t desc;
    memset(&desc, 0, sizeof(desc));

    /* esp_app_desc_t лежит по смещению 0x20 от начала образа. */
    if (fseek(f, 0x20, SEEK_SET) != 0) {
        fclose(f);
        return ESP_FAIL;
    }

    size_t n = fread(&desc, 1, sizeof(desc), f);
    fclose(f);

    if (n != sizeof(desc)) {
        ESP_LOGW(TAG, "заголовок образа короче ожидаемого (%u байт)",
                 (unsigned)n);
        return ESP_ERR_INVALID_SIZE;
    }

    if (desc.magic_word != ESP_APP_DESC_MAGIC_WORD) {
        ESP_LOGW(TAG, "магия не та: 0x%08lx (ждали 0x%08X)",
                 (unsigned long)desc.magic_word,
                 (unsigned)ESP_APP_DESC_MAGIC_WORD);
        return ESP_ERR_INVALID_STATE;
    }

    if (strncmp(desc.project_name, OTA_PROJECT_NAME,
                sizeof(desc.project_name)) != 0) {
        ESP_LOGW(TAG, "чужой проект: \"%s\" (ждали \"%s\")",
                 desc.project_name, OTA_PROJECT_NAME);
        return ESP_ERR_INVALID_STATE;
    }

    ESP_LOGI(TAG, "образ: проект=%s версия=%s собран %s %s",
             desc.project_name, desc.version, desc.date, desc.time);
    return ESP_OK;
}

/* ------------------------------------------------------------------------- */
/*  Остановка фона на время прошивки                                         */
/* ------------------------------------------------------------------------- */

/*
 * Пока пишем образ, всё, что может писать в NVS или на карту, должно
 * замолчать. Иначе:
 *   - trip пишет состояние в NVS раз в 30 с — загрузка флеш-контроллера
 *     вперемешку с записью образа;
 *   - triplog пишет CSV на ту же карту, с которой читаем образ;
 *   - UDP-поток вообще не нужен — данных во время прошивки не показываем.
 *
 * ЛОГГЕР НЕ ГЛУШИМ: он переключается на UART (logger_set_paused(true) —
 * карта не трогается, вывод в UART идёт). Это то, что нужно для отладки.
 */
static data_source_mode_t s_saved_mode = DATA_SOURCE_UDP;

static void background_stop(void)
{
    /* Запоминаем режим источника (UDP/SYNTH) — вернуть именно его,
     * а не всегда UDP: в эмуляторе на столе режим другой. */
    s_saved_mode = data_source_get_mode();
    data_source_stop();
    triplog_set_paused(true);
    sound_stop();
    trip_set_paused(true);
    logger_set_paused(true);    /* карта — только прошивке, лог в UART */

    ESP_LOGI(TAG, "фон остановлен (UDP, журналы, NVS, карта)");
}

static void background_resume(void)
{
    trip_set_paused(false);
    triplog_set_paused(false);
    logger_set_paused(false);
    data_source_start(s_saved_mode);

    ESP_LOGI(TAG, "фон возобновлён");
}

/* ------------------------------------------------------------------------- */
/*  Рабочая задача                                                           */
/* ------------------------------------------------------------------------- */

static void ota_task(void *arg)
{
    (void)arg;

    set_state(OTA_CHECKING, 0, "проверка файла");

    /* Файл: основное имя, при отсутствии — 8.3-вариант от Windows. */
    const char *path = OTA_FILE_PATH;
    uint32_t total = 0;
    if (!file_size_ok(path, &total)) {
        path = OTA_FILE_PATH_ALT;
        if (!file_size_ok(path, &total)) {
            set_state(OTA_FAILED, 0, "FW.BIN не найден");
            s_running = false;
            vTaskDelete(NULL);
            return;
        }
    }
    ESP_LOGI(TAG, "файл %s, %u байт", path, (unsigned)total);

    esp_err_t err = check_image(path);
    if (err != ESP_OK) {
        set_state(OTA_FAILED, 0, "файл не подходит");
        s_running = false;
        vTaskDelete(NULL);
        return;
    }

    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        set_state(OTA_FAILED, 0, "не открыть файл");
        s_running = false;
        vTaskDelete(NULL);
        return;
    }

    const esp_partition_t *target = esp_ota_get_next_update_partition(NULL);
    if (target == NULL) {
        ESP_LOGE(TAG, "нет слота для обновления");
        fclose(f);
        set_state(OTA_FAILED, 0, "нет слота OTA");
        s_running = false;
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "пишу в раздел %s (0x%lx, %lu байт)",
             target->label, (unsigned long)target->address,
             (unsigned long)target->size);

    if (total > target->size) {
        ESP_LOGE(TAG, "образ %u больше слота %lu",
                 (unsigned)total, (unsigned long)target->size);
        fclose(f);
        set_state(OTA_FAILED, 0, "образ больше слота");
        s_running = false;
        vTaskDelete(NULL);
        return;
    }

    /* Всё проверено — глушим фон и пишем. */
    background_stop();

    esp_ota_handle_t handle = 0;
    err = esp_ota_begin(target, OTA_SIZE_UNKNOWN, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_begin: %s", esp_err_to_name(err));
        fclose(f);
        background_resume();
        set_state(OTA_FAILED, 0, "ota_begin не удался");
        s_running = false;
        vTaskDelete(NULL);
        return;
    }

    set_state(OTA_WRITING, 0, "не выключайте питание!");

    static uint8_t buf[OTA_CHUNK_SIZE];
    uint32_t written = 0;
    int last_pct = -1;

    while (written < total) {
        size_t want = total - written;
        if (want > sizeof(buf)) {
            want = sizeof(buf);
        }

        size_t got = fread(buf, 1, want, f);
        if (got == 0) {
            ESP_LOGE(TAG, "файл кончился раньше: %u из %u",
                     (unsigned)written, (unsigned)total);
            fclose(f);
            esp_ota_abort(handle);
            background_resume();
            set_state(OTA_FAILED, 0, "файл неполный");
            s_running = false;
            vTaskDelete(NULL);
            return;
        }

        err = esp_ota_write(handle, buf, got);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "esp_ota_write: %s", esp_err_to_name(err));
            fclose(f);
            esp_ota_abort(handle);
            background_resume();
            set_state(OTA_FAILED, 0, "ошибка записи");
            s_running = false;
            vTaskDelete(NULL);
            return;
        }

        written += got;
        s_prog.bytes_written = written;
        s_prog.bytes_total = total;

        int pct = (int)((uint64_t)written * 100u / total);
        if (pct != last_pct) {
            last_pct = pct;
            s_prog.percent = pct;
            if ((pct % 10) == 0) {
                ESP_LOGI(TAG, "записано %d%% (%u/%u)",
                         pct, (unsigned)written, (unsigned)total);
            }
        }

        /* Уступаем процессор: пусть LVGL рисует прогресс. */
        vTaskDelay(1);
    }

    fclose(f);

    err = esp_ota_end(handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_end: %s", esp_err_to_name(err));
        background_resume();
        set_state(OTA_FAILED, 0, "образ не прошёл проверку");
        s_running = false;
        vTaskDelete(NULL);
        return;
    }

    err = esp_ota_set_boot_partition(target);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "set_boot_partition: %s", esp_err_to_name(err));
        background_resume();
        set_state(OTA_FAILED, 0, "не удалось выбрать слот");
        s_running = false;
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGW(TAG, "ОБРАЗ ЗАПИСАН, следующий старт — из %s", target->label);
    set_state(OTA_DONE, 100, "готово, перезагрузка");

    /* Файл больше не нужен — иначе прошьёмся снова при каждом запуске. */
    if (remove(path) == 0) {
        ESP_LOGI(TAG, "файл прошивки удалён");
    } else {
        ESP_LOGW(TAG, "не удалось удалить %s", path);
    }

    /* Дать LVGL показать 100% и статус. */
    vTaskDelay(pdMS_TO_TICKS(OTA_REBOOT_DELAY_MS));

    /* Слить накопленный лог на карту: запись во флеш закончена,
     * карта свободна, а история обновления сохранится. */
    logger_drain(OTA_DRAIN_MAX_CHUNKS);

    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();

    /* Не доходим. */
    s_running = false;
    vTaskDelete(NULL);
}

/* ------------------------------------------------------------------------- */
/*  Публичное                                                                */
/* ------------------------------------------------------------------------- */

esp_err_t ota_update_start(int speed_kmh)
{
    if (s_running) {
        ESP_LOGW(TAG, "обновление уже идёт");
        return ESP_ERR_INVALID_STATE;
    }

    if (speed_kmh > 0) {
        ESP_LOGW(TAG, "машина едет (%d км/ч) — обновление запрещено", speed_kmh);
        set_state(OTA_FAILED, 0, "остановите машину");
        return ESP_ERR_INVALID_STATE;
    }

    memset(&s_prog, 0, sizeof(s_prog));
    s_running = true;

    if (xTaskCreate(ota_task, "ota_task", 8192, NULL, 5, NULL) != pdPASS) {
        s_running = false;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void ota_update_get_progress(ota_progress_t *out)
{
    if (out != NULL) {
        *out = s_prog;
    }
}

bool ota_update_is_running(void)
{
    return s_running;
}

bool ota_update_file_present(void)
{
    uint32_t sz = 0;
    return file_size_ok(OTA_FILE_PATH, &sz) ||
           file_size_ok(OTA_FILE_PATH_ALT, &sz);
}

uint32_t ota_update_file_size(void)
{
    uint32_t sz = 0;
    if (file_size_ok(OTA_FILE_PATH, &sz)) {
        return sz;
    }
    if (file_size_ok(OTA_FILE_PATH_ALT, &sz)) {
        return sz;
    }
    return 0;
}

void ota_mark_running_valid(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;

    if (esp_ota_get_state_partition(running, &state) == ESP_OK) {
        ESP_LOGI(TAG, "раздел %s, состояние образа %d",
                 running->label, (int)state);
        if (state == ESP_OTA_IMG_PENDING_VERIFY) {
            esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
            if (err == ESP_OK) {
                ESP_LOGW(TAG, "образ помечен валидным (откат отменён)");
            } else {
                ESP_LOGE(TAG, "не удалось пометить образ: %s",
                         esp_err_to_name(err));
            }
        }
    } else {
        ESP_LOGW(TAG, "не удалось узнать состояние образа");
    }
}
