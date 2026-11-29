#!/usr/bin/env bash
# Fiona-HUD: накатить локальные патчи на managed_components.
#
# Зачем: esp_lvgl_port не умеет зеркало через PPA (драйвер умеет,
# обёртка не передаёт mirror_x/mirror_y). Мы её допатчили.
# Но managed_components/ в .gitignore и пересоздаётся менеджером
# компонентов при каждой чистой сборке — патч надо накатывать заново.
#
# Запускать после первой сборки (когда managed_components появился)
# или после 'idf.py fullclean'.
#
#   ./apply_patches.sh
#
set -u

HUD_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$HUD_DIR"

PATCH="patches/esp_lvgl_port-mirror.patch"
TARGET="managed_components/espressif__esp_lvgl_port"

if [ ! -d "$TARGET" ]; then
    echo "!!! Нет $TARGET — сначала собери проект (./idf55.sh build)"
    exit 1
fi

if [ ! -f "$PATCH" ]; then
    echo "!!! Нет файла патча $PATCH"
    exit 1
fi

# Проверка: уже накатан?
if grep -q "lvgl_port_disp_set_mirror" "$TARGET/include/esp_lvgl_port_disp.h" 2>/dev/null; then
    echo "=== Патч уже накатан, ничего не делаю ==="
    exit 0
fi

echo "=== Накатываю $PATCH ==="
# Пути в патче относительные (.cache/... vs managed_components/...),
# поэтому применяем через patch с явным указанием цели.
cd "$HUD_DIR"
patch -p0 --forward --dry-run < "$PATCH" > /dev/null 2>&1
if [ $? -ne 0 ]; then
    # Патч сгенерирован с полными путями — правим их на месте.
    sed 's|\.cache/component_manager/service_d92d8f1e/espressif__esp_lvgl_port_2\.9\.2_d6e8ea2e|managed_components/espressif__esp_lvgl_port|g' \
        "$PATCH" | patch -p0 --forward
else
    patch -p0 --forward < "$PATCH"
fi

if grep -q "lvgl_port_disp_set_mirror" "$TARGET/include/esp_lvgl_port_disp.h" 2>/dev/null; then
    echo "=== Готово: зеркало через PPA доступно ==="
else
    echo "!!! Что-то пошло не так, проверь вывод выше"
    exit 1
fi
