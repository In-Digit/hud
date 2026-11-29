#!/usr/bin/env bash
# Fiona-HUD: сборка/прошивка с окружением и локальным кэшем компонентов.
# Кэш перенаправлен внутрь проекта — ~/.cache недоступен.
set -e

HUD_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$HUD_DIR"

. /home/mrak/.espressif/v5.4/esp-idf/export.sh > "$HUD_DIR/.build-logs/export.log" 2>&1

export IDF_COMPONENT_CACHE_PATH="$HUD_DIR/.cache/component_manager"

exec idf.py "$@"
