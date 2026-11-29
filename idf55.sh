#!/usr/bin/env bash
# Fiona-HUD: сборка/прошивка на IDF 5.5 (рабочая версия).
#
# Почему 5.5: все проекты, которые реально запускались на этом экране
# (soul_of_fiona, esp_brookesia_phone, Fiona-HUD), собраны на 5.5.
# На 5.4 Wi-Fi через esp_hosted не поднимается.
#
#   ./idf55.sh build
#   ./idf55.sh -p /dev/ttyACM0 flash
set -u

HUD_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
IDF55="$HUD_DIR/.toolchain/esp-idf-5.5"
TOOLS55="$HUD_DIR/.toolchain/esp-tools"
cd "$HUD_DIR"

if [ ! -f "$IDF55/export.sh" ]; then
    echo "!!! Нет IDF 5.5 в $IDF55"
    exit 1
fi

export IDF_TOOLS_PATH="$TOOLS55"
. "$IDF55/export.sh" > "$HUD_DIR/.build-logs/export55.log" 2>&1 || {
    echo "!!! Не удалось активировать IDF 5.5"
    tail -20 "$HUD_DIR/.build-logs/export55.log"
    exit 1
}
export IDF_COMPONENT_CACHE_PATH="$HUD_DIR/.cache/component_manager"

exec idf.py "$@"
