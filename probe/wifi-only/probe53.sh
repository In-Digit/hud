#!/usr/bin/env bash
# Сборка/прошивка/лог зонда wifi-only на IDF 5.3.
#
# Гипотеза: связка IDF 5.4 + esp_hosted 2.12 падает на нашем железе,
# а IDF 5.3 + hosted 2.11 (как в esp_brookesia_phone) работает.
#
#   ./probe53.sh build
#   ./probe53.sh all /dev/ttyACM0 40
set -u

PROBE_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
HUD_DIR="$(cd "$PROBE_DIR/../.." && pwd)"
cd "$PROBE_DIR"

# Отдельный build-каталог, чтобы не мешать сборке на 5.4.
export IDF_CCACHE_ENABLE=0
BUILD_DIR="build53"

. /home/mrak/.espressif/v5.3/esp-idf/export.sh > "$HUD_DIR/.build-logs/export53.log" 2>&1 || {
    echo "!!! Не удалось активировать IDF 5.3"
    exit 1
}
export IDF_COMPONENT_CACHE_PATH="$HUD_DIR/.cache/component_manager"

CMD="${1:-build}"
PORT="${2:-/dev/ttyACM0}"
DUR="${3:-40}"

case "$CMD" in
  build)
    exec idf.py -B "$BUILD_DIR" build
    ;;
  flash)
    exec idf.py -B "$BUILD_DIR" -p "$PORT" flash
    ;;
  all)
    idf.py -B "$BUILD_DIR" -p "$PORT" flash || exit 1
    exec python "$HUD_DIR/bootlog.py" "$PORT" "$DUR"
    ;;
  *)
    echo "usage: $0 {build|flash|all} [port] [seconds]"
    exit 1
    ;;
esac
