#!/usr/bin/env bash
# Fiona-HUD: прошить и снять лог загрузки в boot.log.
#
# Зачем нужен: у агента нет доступа к /dev/ttyACM* из песочницы
# (узел устройства не виден, capabilities обнулены). Он читает boot.log.
#
#   ./bootlog.sh                    # /dev/ttyACM0, 30 сек лога
#   ./bootlog.sh /dev/ttyACM1       # другой порт
#   ./bootlog.sh /dev/ttyACM0 60    # 60 секунд
#   ./bootlog.sh --no-flash         # только снять лог, без прошивки
#   ./bootlog.sh /dev/ttyACM0 --no-flash 40   # --no-flash можно в любом месте
#
set -u

HUD_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$HUD_DIR"

FLASH=1
PORT=""
DURATION=""
for a in "$@"; do
    case "$a" in
        --no-flash) FLASH=0 ;;
        /dev/tty*)  PORT="$a" ;;
        [0-9]*)     DURATION="$a" ;;
    esac
done
PORT="${PORT:-/dev/ttyACM0}"
DURATION="${DURATION:-30}"

export IDF_TOOLS_PATH="$HUD_DIR/.toolchain/esp-tools"
. "$HUD_DIR/.toolchain/esp-idf-5.5/export.sh" > "$HUD_DIR/.build-logs/export.log" 2>&1
export IDF_COMPONENT_CACHE_PATH="$HUD_DIR/.cache/component_manager"

if [ "$FLASH" = "1" ]; then
    echo "=== 1/2: прошивка на $PORT ==="
    idf.py -p "$PORT" flash || {
        echo "!!! Прошивка не удалась. Проверь порт: ls /dev/ttyACM*"
        exit 1
    }
else
    echo "=== 1/2: прошивка пропущена (--no-flash) ==="
fi

echo "=== 2/2: снятие лога ($DURATION сек) ==="
exec python "$HUD_DIR/bootlog.py" "$PORT" "$DURATION"
