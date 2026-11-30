"""B220 Интернет: internet for the Explay B220 over Bluetooth (docs/apps/BT_NET_RU.md).

A small window. It finds the incoming Bluetooth COM port of this PC by
itself, waits for the phone ("Интернет через ПК" in the phone's Bluetooth
settings) and opens the real connections the phone asks for (the protocol is
tools/bt_proxy.Proxy). If the port is busy or gone it tries again by itself.
Built into one file by tools/build_b220_internet.py.
"""
import ctypes
import queue
import sys
import threading
import time
import tkinter as tk
from tkinter import ttk
import winreg

try:
    from tools.bt_proxy import Proxy
    from tools.bt_spp_echo import open_port, serve, kernel32
except ImportError:  # run from the tools folder
    from bt_proxy import Proxy
    from bt_spp_echo import open_port, serve, kernel32

TITLE = 'B220 Интернет'
SPP = '{00001101-0000-1000-8000-00805f9b34fb}'
RUN_KEY = r'Software\Microsoft\Windows\CurrentVersion\Run'
RUN_NAME = 'B220 Internet'


def incoming_ports():
    """COM ports of local SPP services: their instance ids carry address 0."""
    ports = []
    try:
        root = winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r'SYSTEM\CurrentControlSet\Enum\BTHENUM')
    except OSError:
        return ports
    i = 0
    while True:
        try:
            name = winreg.EnumKey(root, i)
        except OSError:
            break
        i += 1
        if not name.lower().startswith(SPP):
            continue
        service = winreg.OpenKey(root, name)
        j = 0
        while True:
            try:
                instance = winreg.EnumKey(service, j)
            except OSError:
                break
            j += 1
            address = instance.split('&')[-1].split('_')[0]
            if address.strip('0'):
                continue  # outgoing: the port belongs to a remote device
            try:
                parameters = winreg.OpenKey(service, instance + r'\Device Parameters')
                ports.append(winreg.QueryValueEx(parameters, 'PortName')[0])
            except OSError:
                pass
    return sorted(set(ports), key=lambda p: int(''.join(c for c in p if c.isdigit()) or 0))


class Port(threading.Thread):
    """Owns the COM port: every Windows call on it stays in this thread."""

    def __init__(self, name, incoming):
        super().__init__(daemon=True)
        self.name, self.incoming = name, incoming
        self.outgoing = queue.Queue()
        self.error = None
        self.stopped = False

    def run(self):
        try:
            handle = open_port(self.name)
        except SystemExit as exc:  # open_port reports failures this way
            self.error = str(exc)
            self.incoming.put(('error', self.error))
            return
        self.incoming.put(('open', self.name))
        try:
            serve(handle, self.outgoing, lambda data: self.incoming.put(('data', data)),
                  lambda text: self.incoming.put(('note', text)), lambda: self.stopped)
        except OSError as exc:
            self.incoming.put(('error', str(exc)))
        finally:
            kernel32.CloseHandle(handle)


def autostart_enabled():
    try:
        key = winreg.OpenKey(winreg.HKEY_CURRENT_USER, RUN_KEY)
        winreg.QueryValueEx(key, RUN_NAME)
        return True
    except OSError:
        return False


def set_autostart(on):
    key = winreg.OpenKey(winreg.HKEY_CURRENT_USER, RUN_KEY, 0, winreg.KEY_SET_VALUE)
    if on:
        command = f'"{sys.executable}"' if getattr(sys, 'frozen', False) else \
            f'"{sys.executable.replace("python.exe", "pythonw.exe")}" "{__file__}"'
        winreg.SetValueEx(key, RUN_NAME, 0, winreg.REG_SZ, command)
    else:
        try:
            winreg.DeleteValue(key, RUN_NAME)
        except OSError:
            pass


class App:
    def __init__(self, root):
        self.root = root
        root.title(TITLE)
        root.geometry('460x380')
        root.minsize(380, 300)
        self.incoming = queue.Queue()
        self.port = None
        self.port_name = None
        self.retry_at = 0
        self.last_phone = 0
        self.proxy = None
        self.sent = self.received = 0
        self.last_error = None

        frame = ttk.Frame(root, padding=10)
        frame.pack(fill='both', expand=True)
        self.status = tk.StringVar(value='Запуск…')
        self.phone = tk.StringVar(value='')
        self.traffic = tk.StringVar(value='')
        ttk.Label(frame, text=TITLE, font=('Segoe UI', 14, 'bold')).pack(anchor='w')
        ttk.Label(frame, textvariable=self.status, font=('Segoe UI', 10)).pack(anchor='w', pady=(6, 0))
        ttk.Label(frame, textvariable=self.phone, font=('Segoe UI', 10, 'bold')).pack(anchor='w')
        ttk.Label(frame, textvariable=self.traffic).pack(anchor='w', pady=(0, 6))
        self.settings = ttk.Button(frame, text='Открыть COM-порты Bluetooth', command=self.open_bluetooth_settings)
        self.log = tk.Listbox(frame, height=10, activestyle='none')
        self.log.pack(fill='both', expand=True)
        bottom = ttk.Frame(frame)
        bottom.pack(fill='x', pady=(6, 0))
        self.autostart = tk.BooleanVar(value=autostart_enabled())
        ttk.Checkbutton(bottom, text='Запускать вместе с Windows', variable=self.autostart,
                        command=lambda: set_autostart(self.autostart.get())).pack(side='left')
        self.help = ttk.Label(frame, wraplength=430, foreground='#555',
                              text='На телефоне: Настройки → Bluetooth → «Интернет через ПК» → Вкл. '
                                   'Телефон должен быть сопряжён с этим ПК.')
        self.help.pack(anchor='w', pady=(6, 0))
        root.after(100, self.tick)

    def note(self, text):
        self.log.insert('end', time.strftime('%H:%M:%S ') + text)
        if self.log.size() > 300:
            self.log.delete(0, self.log.size() - 300)
        self.log.see('end')

    def proxy_log(self, text):
        # Every proxy line: connections, DNS, closes with byte counts, errors.
        if 'hello' in text:
            self.note('Телефон подключился')
        elif ' connect ' in text:
            self.note('Соединение с ' + text.split(' connect ', 1)[1])
        else:
            self.note(text)

    def open_bluetooth_settings(self):
        import subprocess
        subprocess.Popen(['rundll32.exe', 'shell32.dll,Control_RunDLL', 'bthprops.cpl,,2'])

    def start_port(self):
        ports = incoming_ports()
        if not ports:
            self.status.set('Нет входящего Bluetooth COM-порта.')
            self.phone.set('Добавьте его: «COM-порты» → «Добавить» → «Входящий».')
            self.settings.pack(anchor='w', pady=(0, 6), before=self.log)
            self.retry_at = time.monotonic() + 3
            return
        self.settings.pack_forget()
        name = ports[0]
        self.port_name = name
        self.proxy = Proxy(self.send, self.proxy_log)
        self.port = Port(name, self.incoming)
        self.port.start()
        self.status.set(f'Порт {name}: открываю…')

    def send(self, data):
        self.sent += len(data)
        if self.port:
            self.port.outgoing.put(data)

    def tick(self):
        now = time.monotonic()
        if not self.port and now >= self.retry_at:
            self.start_port()
        try:
            while True:
                kind, value = self.incoming.get_nowait()
                if kind == 'open':
                    self.last_error = None
                    self.settings.pack_forget()
                    self.status.set(f'Порт {value} открыт. Ждём телефон.')
                    self.note(f'Слушаю {value}')
                elif kind == 'note':
                    self.note(value)
                elif kind == 'data':
                    self.received += len(value)
                    self.last_phone = now
                    self.proxy.feed(value)
                elif kind == 'error':
                    busy = 'error 5' in value
                    broken = 'error 2' in value or 'error 1168' in value
                    if busy:
                        self.status.set(f'Порт {self.port_name} занят другой программой.')
                        self.phone.set('Закройте её (например, другой «B220 Интернет»).')
                    elif broken:
                        # The port is in the registry but Windows has no live device behind it.
                        self.status.set(f'Windows не открывает порт {self.port_name}.')
                        self.phone.set('Удалите входящий COM-порт и добавьте заново.')
                        self.settings.pack(anchor='w', pady=(0, 6), before=self.log)
                    else:
                        self.status.set(f'Порт {self.port_name}: ошибка')
                    if self.last_error != value:
                        self.note(value)
                    self.last_error = value
                    self.port = None
                    if self.proxy:
                        self.proxy.close_all()
                    self.retry_at = now + 3
        except queue.Empty:
            pass
        if self.proxy and self.port:
            self.proxy.poll(0)
            active = len(self.proxy.connections)
            if self.proxy.ready and now - self.last_phone < 120:
                self.phone.set(f'Телефон на связи · соединений: {active}')
            elif self.proxy.ready:
                self.phone.set('Телефон давно молчит')
            else:
                self.phone.set('Телефон не подключён')
            self.traffic.set(f'Принято от телефона {self.received // 1024} КБ, отправлено {self.sent // 1024} КБ')
        self.root.after(15, self.tick)


def main():
    root = tk.Tk()
    App(root)
    root.mainloop()


if __name__ == '__main__':
    main()
