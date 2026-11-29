#!/usr/bin/env python3
"""
Захват лога загрузки Fiona-HUD напрямую с последовательного порта.

Зачем свой скрипт вместо `idf.py monitor`:
  * monitor буферизует stdout при перенаправлении в файл — при убийстве
    по таймауту буфер теряется, и в лог попадает только баннер;
  * monitor игнорирует SIGTERM и висит.

Этот скрипт пишет каждый байт сразу с flush и завершается гарантированно.

  ./bootlog.py                    # /dev/ttyACM0, 30 сек
  ./bootlog.py /dev/ttyACM1 60
"""

import os
import sys
import time
import signal

try:
    import serial
except ImportError:
    sys.exit("нет pyserial: pip install pyserial (или используй python из IDF)")

HUD_DIR = os.path.dirname(os.path.abspath(__file__))
LOG = os.path.join(HUD_DIR, "boot.log")


def main() -> int:
    port = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyACM0"
    duration = int(sys.argv[2]) if len(sys.argv) > 2 else 30

    try:
        ser = serial.Serial(port, 115200, timeout=0.2)
    except Exception as e:
        print(f"!!! Не открыть {port}: {e}")
        print("    Проверь: ls /dev/ttyACM*")
        return 1

    # Аппаратный сброс: DTR/RTS в комбинации, которую понимает USB-Serial-JTAG.
    # RTS -> EN (reset), DTR -> GPIO0 (boot mode). Оба в false = обычная загрузка.
    ser.setDTR(False)
    ser.setRTS(True)
    time.sleep(0.15)
    ser.setRTS(False)
    time.sleep(0.05)

    print(f"=== Слушаю {port} @115200, {duration} сек -> {LOG}")
    print("=== Сброс выполнен, ждём загрузку...")

    deadline = time.time() + duration
    total = 0

    with open(LOG, "wb") as f:
        while time.time() < deadline:
            try:
                data = ser.read(4096)
            except Exception as e:
                print(f"!!! Ошибка чтения: {e}")
                break
            if data:
                f.write(data)
                f.flush()
                total += len(data)
                sys.stdout.write(data.decode("utf-8", errors="replace"))
                sys.stdout.flush()

    ser.close()
    print(f"\n=== Готово: {total} байт в {LOG}")
    if total == 0:
        print("=== ПУСТО: устройство не выдало ни байта.")
        print("    Возможные причины: не тот порт, устройство не стартует,")
        print("    или лог идёт через другой интерфейс.")
    return 0


if __name__ == "__main__":
    # Гарантированный выход по таймауту, даже если порт подвис.
    signal.signal(signal.SIGALRM, lambda *_: sys.exit(130))
    signal.alarm(300)
    sys.exit(main())
