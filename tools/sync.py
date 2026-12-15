#!/usr/bin/env python3
"""
Fiona HUD — забор и заливка файлов по FTP.

Простой сценарий:
  1. На приборке нажать иконку «сервер» (правый нижний угол).
     На экране появится «FTP 192.168.x.x».
  2. Вписать этот IP здесь, нажать «Подключиться».
  3. «СКАЧАТЬ ВСЁ с SD» — заберёт /sdcard целиком в выбранную папку.
     «ЗАЛИТЬ ПАПКУ на SD» — отправит локальную папку на карту.

Запуск:
    python3 tools/sync.py

Зависимости: только стандартная библиотека Python 3 (tkinter + ftplib).
"""

import ftplib
import json
import os
import tkinter as tk
from tkinter import filedialog, messagebox, ttk

# Корень FTP на HUD. Сервер стартует в /sdcard (см. components/ftp_server).
REMOTE_ROOT = "/sdcard"

# Прошивка HUD: путь ЖЁСТКО привязан к дереву проекта.
# build/fiona_hud.bin лежит рядом с tools/ — поднимаемся на уровень выше.
FIRMWARE_LOCAL = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                              "build", "fiona_hud.bin")

# Имя на карте: 8.3-совместимое (см. components/ota_update).
FIRMWARE_REMOTE = REMOTE_ROOT + "/FW.BIN"

# Конфиг рядом со скриптом — чтобы IP и папка запоминались.
CONFIG_FILE = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                           "fiona_ftp_config.json")


class FionaSync:
    def __init__(self, root):
        self.root = root
        self.root.title("Fiona HUD — файлы по FTP")
        self.root.geometry("680x540")
        self.ftp = None
        self.cfg = self._load_cfg()

        # ---------- IP и подключение ----------
        top = tk.Frame(root)
        top.pack(fill="x", padx=12, pady=10)

        tk.Label(top, text="IP экрана:").pack(side="left")
        self.ip = tk.Entry(top, width=18)
        self.ip.insert(0, self.cfg.get("ip", "192.168.4.1"))
        self.ip.pack(side="left", padx=(6, 12))

        self.btn_conn = tk.Button(top, text="Подключиться", command=self.connect)
        self.btn_conn.pack(side="left")
        self.btn_disc = tk.Button(top, text="Отключиться",
                                  command=self.disconnect, state="disabled")
        self.btn_disc.pack(side="left", padx=6)

        self.status = tk.Label(top, text="не подключено", fg="#c0392b")
        self.status.pack(side="left", padx=12)

        # ---------- Локальная папка ----------
        mid = tk.Frame(root)
        mid.pack(fill="x", padx=12, pady=6)

        tk.Label(mid, text="Папка на ПК:").pack(side="left")
        self.folder = tk.Entry(mid, width=52)
        self.folder.insert(0, self.cfg.get("local_path", ""))
        self.folder.pack(side="left", padx=(6, 6))
        tk.Button(mid, text="Выбрать", command=self.pick_folder).pack(side="left")

        # ---------- Кнопки действий ----------
        acts = tk.Frame(root)
        acts.pack(fill="x", padx=12, pady=10)

        tk.Button(acts, text="⬇  СКАЧАТЬ ВСЁ с SD-карты", height=2,
                  bg="#8fd18f", command=self.download_all).pack(
            fill="x", pady=(0, 6))

        row2 = tk.Frame(acts)
        row2.pack(fill="x", pady=(0, 6))
        tk.Button(row2, text="⬇  Только логи (/logs)", bg="#9ec8e8",
                  command=self.download_logs).pack(side="left", expand=True, fill="x", padx=(0, 4))
        tk.Button(row2, text="⬇  Только поездки (/TRIPS)", bg="#9ec8e8",
                  command=self.download_trips).pack(side="left", expand=True, fill="x", padx=(4, 0))

        tk.Button(acts, text="⬆  ЗАЛИТЬ ПАПКУ на SD-карту", height=2,
                  bg="#e8a09e", command=self.upload_all).pack(fill="x")

        tk.Button(acts, text="⬆  ЗАЛИТЬ ПРОШИВКУ (FW.BIN)", height=2,
                  bg="#f0c674", command=self.upload_firmware).pack(
            fill="x", pady=(6, 0))

        # ---------- Прогресс ----------
        self.progress = ttk.Progressbar(root, mode="indeterminate")
        self.progress.pack(fill="x", padx=12, pady=8)

        # ---------- Лог ----------
        self.log_box = tk.Text(root, height=11, state="disabled", wrap="none")
        self.log_box.pack(fill="both", expand=True, padx=12, pady=(0, 12))

    # ---------------------------------------------------------------- config
    def _load_cfg(self):
        try:
            with open(CONFIG_FILE, "r", encoding="utf-8") as f:
                return json.load(f)
        except (FileNotFoundError, json.JSONDecodeError):
            return {}

    def _save_cfg(self):
        self.cfg["ip"] = self.ip.get().strip()
        self.cfg["local_path"] = self.folder.get().strip()
        try:
            with open(CONFIG_FILE, "w", encoding="utf-8") as f:
                json.dump(self.cfg, f, indent=2)
        except OSError:
            pass

    def log(self, msg):
        self.log_box.config(state="normal")
        self.log_box.insert("end", str(msg) + "\n")
        self.log_box.see("end")
        self.log_box.config(state="disabled")
        self.root.update_idletasks()

    def pick_folder(self):
        p = filedialog.askdirectory()
        if p:
            self.folder.delete(0, "end")
            self.folder.insert(0, p)

    # ------------------------------------------------------------ connection
    def _set_conn(self, ok):
        if ok:
            self.status.config(text="подключено", fg="#27ae60")
            self.btn_conn.config(state="disabled")
            self.btn_disc.config(state="normal")
        else:
            self.status.config(text="не подключено", fg="#c0392b")
            self.btn_conn.config(state="normal")
            self.btn_disc.config(state="disabled")

    def connect(self):
        ip = self.ip.get().strip()
        if not ip:
            messagebox.showerror("Ошибка", "Введите IP-адрес экрана")
            return
        self.disconnect(silent=True)
        try:
            self.ftp = ftplib.FTP()
            self.ftp.connect(ip, 21, timeout=10)
            self.ftp.login()             # пароля нет — анонимный вход
            self.ftp.set_pasv(True)      # сервер поддерживает только PASV
            self._set_conn(True)
            self._save_cfg()
            self.log(f"✓ Подключено к {ip}")
            self.log(f"  каталог: {self.ftp.pwd()}")
            self._show_root()
        except Exception as e:
            self.ftp = None
            self._set_conn(False)
            messagebox.showerror("Не удалось подключиться",
                                 f"{type(e).__name__}: {e}\n\n"
                                 "Проверьте: на приборке нажата иконка сервера? "
                                 "IP совпадает? Оба устройства в одной сети?")

    def disconnect(self, silent=False):
        if self.ftp:
            try:
                self.ftp.quit()
            except Exception:
                try:
                    self.ftp.close()
                except Exception:
                    pass
        self.ftp = None
        self._set_conn(False)
        if not silent:
            self.log("отключено")

    def _show_root(self):
        """Показать, что лежит в корне карты — сразу видно, что связь живая."""
        try:
            names = self._list(REMOTE_ROOT)
            self.log(f"  в корне: {', '.join(names) if names else '(пусто)'}")
        except Exception as e:
            self.log(f"  (листинг не удался: {e})")

    # ---------------------------------------------------------------- listing
    def _list(self, path):
        """Имена в каталоге. Пробуем MLSD (машиночитаемый), потом NLST."""
        old = self.ftp.pwd()
        self.ftp.cwd(path)
        try:
            try:
                entries = list(self.ftp.mlsd())          # [(name, facts), ...]
                return [name for name, _ in entries
                        if name not in (".", "..")]
            except Exception:
                return [n for n in self.ftp.nlst() if n not in (".", "..")]
        finally:
            try:
                self.ftp.cwd(old)
            except Exception:
                pass

    def _is_dir(self, name):
        """Каталог? SIZE у каталога не отвечает (550)."""
        try:
            self.ftp.size(name)
            return False
        except ftplib.error_perm:
            return True
        except Exception:
            return False

    def _list_dirs(self, path):
        """Пары (имя, is_dir) для каталога — через MLSD, если умеет."""
        old = self.ftp.pwd()
        self.ftp.cwd(path)
        try:
            try:
                out = []
                for name, facts in self.ftp.mlsd():
                    if name in (".", ".."):
                        continue
                    out.append((name, facts.get("type") == "dir"))
                return out
            except Exception:
                return [(n, self._is_dir(n)) for n in self.ftp.nlst()
                        if n not in (".", "..")]
        finally:
            try:
                self.ftp.cwd(old)
            except Exception:
                pass

    # -------------------------------------------------------------- download
    def _guard(self, fn):
        if not self.ftp:
            messagebox.showerror("Ошибка", "Сначала подключитесь к FTP")
            return
        local = self.folder.get().strip()
        if not local:
            messagebox.showerror("Ошибка", "Выберите папку на ПК")
            return
        try:
            self.progress.start()
            fn(local)
            self.progress.stop()
            messagebox.showinfo("Готово", "Операция завершена")
        except Exception as e:
            self.progress.stop()
            messagebox.showerror("Ошибка", f"{type(e).__name__}: {e}")

    def download_all(self):
        self._guard(self._download_root)

    def download_logs(self):
        self._guard(lambda local: self._download_tree(REMOTE_ROOT + "/logs", local))

    def download_trips(self):
        self._guard(lambda local: self._download_tree(REMOTE_ROOT + "/TRIPS", local))

    def _download_root(self, local):
        self.log("=== скачивание всей карты ===")
        os.makedirs(local, exist_ok=True)
        for name, is_dir in self._list_dirs(REMOTE_ROOT):
            remote = REMOTE_ROOT + "/" + name
            target = os.path.join(local, name)
            if is_dir:
                self._download_tree(remote, target)
            else:
                self._download_file(remote, target)

    def _download_tree(self, remote_dir, local_dir):
        os.makedirs(local_dir, exist_ok=True)
        self.log(f"каталог {remote_dir}")
        try:
            items = self._list_dirs(remote_dir)
        except Exception as e:
            self.log(f"  ОШИБКА листинга: {e}")
            return
        for name, is_dir in items:
            remote = remote_dir.rstrip("/") + "/" + name
            target = os.path.join(local_dir, name)
            if is_dir:
                self._download_tree(remote, target)
            else:
                self._download_file(remote, target)

    def _download_file(self, remote, local):
        try:
            with open(local, "wb") as f:
                self.ftp.retrbinary(f"RETR {remote}", f.write)
            self.log(f"  ✓ {remote}  ({os.path.getsize(local)} б)")
        except ftplib.error_perm as e:
            self.log(f"  ✗ {remote}: {e}")

    # ---------------------------------------------------------------- upload
    def upload_all(self):
        if not self.ftp:
            messagebox.showerror("Ошибка", "Сначала подключитесь к FTP")
            return
        local = self.folder.get().strip()
        if not local or not os.path.isdir(local):
            messagebox.showerror("Ошибка", "Выберите существующую папку на ПК")
            return
        try:
            self.progress.start()
            self.log(f"=== заливка {local} на карту ===")
            self._upload_tree(local, REMOTE_ROOT)
            self.progress.stop()
            messagebox.showinfo("Готово", "Заливка завершена")
        except Exception as e:
            self.progress.stop()
            messagebox.showerror("Ошибка заливки", f"{type(e).__name__}: {e}")

    # ---------------------------------------------------------------- прошивка
    def _check_firmware(self, path):
        """Проверки образа до отправки — те же, что делает HUD.

        Заголовок esp_app_desc_t лежит по смещению 0x20:
          [0x20] магия 0xABCD5432
          [+16]  версия (32 байта)
          [+48]  имя проекта (32 байта)
          [+80]  время сборки (16 байт)
          [+96]  дата сборки (16 байт)

        Возвращает (ok, описание) — описание идёт в лог.
        """
        import struct

        try:
            with open(path, "rb") as f:
                head = f.read(0x20 + 112)
                size = os.path.getsize(path)
        except OSError as e:
            return False, f"не открыть файл: {e}"

        if len(head) < 0x20 + 112:
            return False, "файл слишком мал — это не образ прошивки"

        magic = struct.unpack_from("<I", head, 0x20)[0]
        if magic != 0xABCD5432:
            return False, f"магия не та: 0x{magic:08X} (ждали 0xABCD5432)"

        def _str(off, ln):
            return head[off:off + ln].split(b"\x00", 1)[0].decode(
                "utf-8", errors="replace")

        project = _str(0x20 + 48, 32)
        version = _str(0x20 + 16, 32)
        date    = _str(0x20 + 96, 16)
        time    = _str(0x20 + 80, 16)

        if project != "fiona_hud":
            return False, f"чужой проект: '{project}' (ждали 'fiona_hud')"

        # Слот OTA — 0x7F0000 байт.
        if size > 0x7F0000:
            return False, f"образ {size} байт больше слота OTA (0x7F0000)"

        return True, (f"проект={project} версия={version} "
                      f"собран {date} {time} размер={size} байт")

    def upload_firmware(self):
        """Залить build/fiona_hud.bin на карту как FW.BIN.

        Дальше на HUD: Настройки -> ОБНОВИТЬ ПРОШИВКУ.
        Путь к прошивке жёсткий (FIRMWARE_LOCAL) — никаких полей выбора.
        """
        if not self.ftp:
            messagebox.showerror("Ошибка", "Сначала подключитесь к FTP")
            return

        path = FIRMWARE_LOCAL
        self.log("=== заливка прошивки ===")
        self.log(f"  файл: {path}")

        if not os.path.isfile(path):
            self.log("  ✗ файла нет — сначала собери прошивку (./idf55.sh build)")
            messagebox.showerror("Нет прошивки",
                                 f"Не найден файл:\n{path}\n\n"
                                 "Соберите прошивку: ./idf55.sh build")
            return

        ok, desc = self._check_firmware(path)
        self.log(f"  проверка: {'ОК' if ok else 'ОТКАЗ'} — {desc}")
        if not ok:
            messagebox.showerror("Образ не подходит", desc)
            return

        size = os.path.getsize(path)
        sent = 0

        try:
            self.progress.config(mode="determinate", maximum=size, value=0)
            self.progress.start(50)

            def _cb(block):
                nonlocal sent
                sent += len(block)
                self.progress.config(value=sent)
                self.root.update_idletasks()

            with open(path, "rb") as f:
                self.ftp.storbinary(f"STOR {FIRMWARE_REMOTE}", f, 1024, _cb)

            self.progress.stop()
            self.progress.config(mode="indeterminate")

            # Контроль размера: что легло на карту = что отправляли.
            remote_size = self.ftp.size(FIRMWARE_REMOTE)
            self.log(f"  отправлено {sent} байт, на карте {remote_size} байт")

            if remote_size != size:
                self.log("  ✗ размер на карте не совпал с локальным — повторите")
                messagebox.showwarning(
                    "Размер не совпал",
                    f"Локально {size} байт, на карте {remote_size}.\n"
                    "Повторите заливку.")
                return

            self.log("  ✓ прошивка на карте: " + FIRMWARE_REMOTE)
            self.log("  Дальше на HUD: Настройки -> ОБНОВИТЬ ПРОШИВКУ")
            messagebox.showinfo(
                "Готово",
                "Прошивка залита на карту как FW.BIN.\n\n"
                "На HUD: Настройки -> ОБНОВИТЬ ПРОШИВКУ.\n"
                "Машина должна стоять.")
        except Exception as e:
            self.progress.stop()
            self.progress.config(mode="indeterminate")
            self.log(f"  ✗ ошибка заливки: {type(e).__name__}: {e}")
            messagebox.showerror("Ошибка заливки", f"{type(e).__name__}: {e}")

    def _upload_tree(self, local_dir, remote_dir):
        for item in sorted(os.listdir(local_dir)):
            full = os.path.join(local_dir, item)
            remote = (remote_dir.rstrip("/") + "/" + item) if remote_dir else REMOTE_ROOT + "/" + item
            if os.path.isdir(full):
                try:
                    self.ftp.mkd(remote)
                except ftplib.error_perm:
                    pass   # уже существует — нормально
                self._upload_tree(full, remote)
            else:
                try:
                    with open(full, "rb") as f:
                        self.ftp.storbinary(f"STOR {remote}", f)
                    self.log(f"  ✓ {remote}")
                except ftplib.error_perm as e:
                    self.log(f"  ✗ {remote}: {e}")

    def on_close(self):
        self.disconnect(silent=True)
        self.root.destroy()


if __name__ == "__main__":
    root = tk.Tk()
    app = FionaSync(root)
    root.protocol("WM_DELETE_WINDOW", app.on_close)
    root.mainloop()
