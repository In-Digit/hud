#!/usr/bin/env bash
# Сборка/прошивка/лог зонда wifi-only на IDF 5.5.
#
# Почему 5.5: все проекты, которые у Алексея реально запускались
# (soul_of_fiona 5.5.2, esp_brookesia_phone 5.5.2, Fiona-HUD 5.5.0),
# собраны на 5.5. dashboard на 5.4 — не работал.
#
#   ./probe55.sh build
#   ./probe55.sh all /dev/ttyACM0 40
set -u

PROBE_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
HUD_DIR="$(cd "$PROBE_DIR/../.." && pwd)"
IDF55="$HUD_DIR/.toolchain/esp-idf-5.5"
TOOLS55="$HUD_DIR/.toolchain/esp-tools"
cd "$PROBE_DIR"

if [ ! -f "$IDF55/export.sh" ]; then
    echo "!!! Нет IDF 5.5 в $IDF55"
    exit 1
fi

export IDF_TOOLS_PATH="$TOOLS55"
. "$IDF55/export.sh" > "$HUD_DIR/.build-logs/export55.log" 2>&1 || {
    echo "!!! Не удалось активировать IDF 5.5 (см. .build-logs/export55.log)"
    tail -20 "$HUD_DIR/.build-logs/export55.log"
    exit 1
}
export IDF_COMPONENT_CACHE_PATH="$HUD_DIR/.cache/component_manager"

BUILD_DIR="build55"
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
  log)
    exec python "$HUD_DIR/bootlog.py" "$PORT" "$DUR"
    ;;
  *)
    echo "usage: $0 {build|flash|all|log} [port] [seconds]"
    exit 1
    ;;
esac
