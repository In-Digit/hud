/*
 * sound — звуковой движок HUD.
 *
 * Воспроизведение голосовых фраз и сигналов с SD-карты.
 * Файлы: /sdcard/SOUNDS/BOOT.WAV (старт) и /sdcard/SOUNDS/NN.MP3 (события).
 *
 * Устройство:
 *   - кодек ES8311 и плеер из bsp_extra;
 *   - очередь запросов: играем по одному, ничего не наслаивается;
 *   - приоритет: ВАЖНЫЕ звуки (аварии) прерывают обычные,
 *     обычные НЕ прерывают важные и отбрасываются;
 *   - громкость: старт 50%, обычные события 25%.
 *
 * Логика событий (что и когда звучит) живёт отдельно, в sound_events.
 * Здесь только механика: взять файл, поставить в очередь, проиграть.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SOUND_DIR        "/sdcard/SOUNDS"
#define SOUND_BOOT_FILE  SOUND_DIR "/BOOT.WAV"

/* Громкость в процентах. */
#define SOUND_VOL_BOOT   50
#define SOUND_VOL_NORMAL 25

/** Инициализация: кодек, плеер, задача воспроизведения. */
esp_err_t sound_init(void);

/**
 * Проиграть событие по номеру.
 * event_id 0 — BOOT.WAV, иначе NN.MP3 (два знака).
 * important=true — авария: прерывает обычные, не прерывается обычными.
 */
void sound_play(uint8_t event_id, bool important);

/** Проиграть произвольный файл по пути. */
void sound_play_file(const char *path, bool important);

/** Остановить воспроизведение. */
void sound_stop(void);

/** Установить громкость (0..100). */
void sound_set_volume(uint8_t percent);

/** Текущая громкость. */
uint8_t sound_get_volume(void);

/** Играет ли что-то сейчас. */
bool sound_is_playing(void);

#ifdef __cplusplus
}
#endif
