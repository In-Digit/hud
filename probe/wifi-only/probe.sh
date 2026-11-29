#!/usr/bin/env bash
# Сборка/прошивка/лог зонда wifi-only.
#   ./probe.sh build
#   ./probe.sh flash /dev/ttyACM0
#   ./probe.sh log   /dev/ttyACM0 40
set -u

PROBE_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
HUD_DIR="$(cd "$PROBE_DIR/../.." && pwd)"
cd "$PROBE_DIR"

. /home/mrak/.espressif/v5.4/esp-idf/export.sh > "$HUD_DIR/.build-logs/export.log" 2>&1
export IDF_COMPONENT_CACHE_PATH="$HUD_DIR/.cache/component_manager"

CMD="${1:-build}"
PORT="${2:-/dev/ttyACM0}"
DUR="${3:-40}"

case "$CMD" in
  build)
    exec idf.py build
    ;;
  flash)
    exec idf.py -p "$PORT" flash
    ;;
  log)
    exec python "$HUD_DIR/bootlog.py" "$PORT" "$DUR"
    ;;
  all)
    idf.py -p "$PORT" flash || exit 1
    exec python "$HUD_DIR/bootlog.py" "$PORT" "$DUR"
    ;;
  *)
    echo "usage: $0 {build|flash|log|all} [port] [seconds]"
    exit 1
    ;;
esac
