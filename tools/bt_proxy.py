"""Internet for the B220 over Bluetooth: the PC side of apps/btnet.c (docs/apps/BT_NET_RU.md).

The phone connects to an incoming Bluetooth COM port of this PC (Windows:
"More Bluetooth settings" -> COM Ports -> Add -> Incoming) and sends frames;
this program resolves names and opens the real TCP connections.

    .\\.venv\\Scripts\\python.exe -m tools.bt_proxy COM16

Frames: u8 type, u8 id, u16 length (big-endian), payload. The phone gives each
connection a window; DATA towards the phone never exceeds it, because the
firmware receive FIFO (5120 bytes) asserts when it overflows. Protocol 2: ACK
carries a u32, every byte of the connection the phone has read so far, and is
repeated while the phone waits, so a lost ACK no longer stops a download.
Protocol 1 phones send u16 increments.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import errno
import select
import socket
import struct
import sys
import time

VERSION = 2
MAX_DATA = 512
MAGIC = b'GO1BT'

HELLO, DNS, CONNECT, DATA, CLOSE, ACK = 1, 2, 3, 4, 5, 6
NAMES = {HELLO: 'HELLO', DNS: 'DNS', CONNECT: 'CONNECT', DATA: 'DATA', CLOSE: 'CLOSE', ACK: 'ACK'}


def frame(kind, ident, payload=b''):
    return struct.pack('>BBH', kind, ident, len(payload)) + payload


class Connection:
    def __init__(self, ident, sock, target):
        self.ident, self.sock, self.target = ident, sock, target
        self.connected = False
        self.credit = 0
        self.acked = 0          # protocol 2: bytes the phone has read
        self.outgoing = b''     # phone -> server, not yet accepted by the socket
        self.eof = False        # the server closed its side
        self.sent = self.received = 0


class Proxy:
    """Protocol state; send(bytes) goes to the phone. resolve(host) and
    redirect((ip, port)) can be replaced in tests."""

    def __init__(self, send, log=print, resolve=None, redirect=None):
        self.send, self.log = send, log
        self.resolve = resolve or (lambda host: socket.gethostbyname(host))
        self.redirect = redirect or (lambda target: target)
        self.buffer = b''
        self.ready = False
        self.window = 0
        self.version = VERSION
        self.connections = {}
        self.pending_dns = []
        self.executor = ThreadPoolExecutor(max_workers=4)

    # ---- from the phone ----
    def feed(self, data):
        self.buffer += data
        while True:
            if not self.ready:
                at = self.buffer.find(bytes([HELLO, 0]) + struct.pack('>H', 8) + MAGIC)
                if at < 0:
                    self.buffer = self.buffer[-11:]
                    return
                self.buffer = self.buffer[at:]
            if len(self.buffer) < 4:
                return
            kind, ident, length = struct.unpack_from('>BBH', self.buffer)
            if length > MAX_DATA + 64:
                self.log(f'bad frame length {length}, waiting for HELLO')
                self.ready = False
                self.buffer = self.buffer[1:]
                continue
            if len(self.buffer) < 4 + length:
                return
            payload = self.buffer[4:4+length]
            self.buffer = self.buffer[4+length:]
            self.handle(kind, ident, payload)

    def handle(self, kind, ident, payload):
        if kind == HELLO:
            if payload[:5] != MAGIC or len(payload) < 8:
                return
            self.close_all()
            self.window = struct.unpack_from('>H', payload, 6)[0]
            self.version = min(payload[5], VERSION)
            self.ready = True
            self.log(f'phone says hello: protocol {payload[5]}, window {self.window}')
            self.send(frame(0x81, 0, MAGIC + bytes([self.version])))
        elif not self.ready:
            return
        elif kind == DNS:
            host = payload.decode('ascii', 'replace')
            self.pending_dns.append((ident, host, self.executor.submit(self.resolve, host)))
        elif kind == CONNECT and len(payload) == 6:
            self.open(ident, socket.inet_ntoa(payload[:4]), struct.unpack('>H', payload[4:])[0])
        elif kind == DATA:
            c = self.connections.get(ident)
            if c:
                c.outgoing += payload
                c.sent += len(payload)
        elif kind == CLOSE:
            c = self.connections.pop(ident, None)
            if c:
                self.log(f'#{ident} closed by the phone ({c.sent} bytes up, {c.received} down)')
                c.sock.close()
        elif kind == ACK and len(payload) == 4:
            c = self.connections.get(ident)
            if c:
                taken = struct.unpack('>I', payload)[0]
                if c.received - self.window <= taken <= c.received and taken >= c.acked:
                    c.acked = taken
                    c.credit = self.window - (c.received - taken)
        elif kind == ACK and len(payload) == 2:
            c = self.connections.get(ident)
            if c:
                c.credit = min(self.window, c.credit + struct.unpack('>H', payload)[0])

    def open(self, ident, ip, port):
        old = self.connections.pop(ident, None)
        if old:
            old.sock.close()
        target = self.redirect((ip, port))
        sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        sock.setblocking(False)
        code = sock.connect_ex(target)
        c = Connection(ident, sock, (ip, port))
        c.credit = self.window
        self.connections[ident] = c
        self.log(f'#{ident} connect {ip}:{port}')
        if code not in (0, errno.EINPROGRESS, errno.EWOULDBLOCK, getattr(errno, 'WSAEWOULDBLOCK', 10035)):
            self.fail(c, f'connect error {code}')

    def fail(self, c, why):
        self.log(f'#{c.ident} {why}')
        self.send(frame(0x83 if not c.connected else 0x85, c.ident, b'\1'))
        self.connections.pop(c.ident, None)
        c.sock.close()

    def close_all(self):
        for c in self.connections.values():
            c.sock.close()
        self.connections.clear()
        self.pending_dns.clear()

    # ---- towards the phone ----
    def poll(self, timeout=0.0):
        for item in list(self.pending_dns):
            ident, host, future = item
            if not future.done():
                continue
            self.pending_dns.remove(item)
            try:
                ip = future.result()
                address = socket.inet_aton(ip)
            except (OSError, ValueError):
                ip, address = 'not found', b'\0\0\0\0'
            self.log(f'dns {host} -> {ip}')
            self.send(frame(0x82, ident, address))
        connecting = [c.sock for c in self.connections.values() if not c.connected]
        readable = [c.sock for c in self.connections.values() if c.connected and c.credit > 0 and not c.eof]
        writable = [c.sock for c in self.connections.values() if c.connected and c.outgoing]
        if not (connecting or readable or writable):
            if timeout:
                time.sleep(timeout)
            return
        r, w, x = select.select(readable, connecting + writable, connecting, timeout)
        for c in list(self.connections.values()):
            if not c.connected and (c.sock in w or c.sock in x):
                error = c.sock.getsockopt(socket.SOL_SOCKET, socket.SO_ERROR)
                if error:
                    self.fail(c, f'connect failed ({error})')
                    continue
                c.connected = True
                self.log(f'#{c.ident} connected')
                self.send(frame(0x83, c.ident, b'\0'))
            elif c.connected and c.sock in w and c.outgoing:
                try:
                    n = c.sock.send(c.outgoing)
                    c.outgoing = c.outgoing[n:]
                except BlockingIOError:
                    pass
                except OSError as exc:
                    self.fail(c, f'send failed: {exc}')
                    continue
            if c.connected and c.sock in r and c.ident in self.connections:
                try:
                    data = c.sock.recv(min(c.credit, MAX_DATA))
                except BlockingIOError:
                    continue
                except OSError as exc:
                    self.fail(c, f'receive failed: {exc}')
                    continue
                if not data:
                    c.eof = True
                    self.log(f'#{c.ident} server closed ({c.sent} bytes up, {c.received} down)')
                    self.send(frame(0x85, c.ident, b'\0'))
                    continue
                c.credit -= len(data)
                c.received += len(data)
                self.send(frame(0x84, c.ident, data))


def main():
    from .bt_spp_echo import open_port, serve
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('port', help='Incoming Bluetooth COM port, e.g. COM16')
    parser.add_argument('--quiet', action='store_true', help='Do not print each connection')
    args = parser.parse_args()
    handle = open_port(args.port)

    def log(text):
        if not args.quiet or 'hello' in text:
            print(time.strftime('%H:%M:%S'), text, flush=True)

    # All COM port calls run in one background thread: a ReadFile or WriteFile on
    # a Bluetooth port can block inside Windows, and Python handles Ctrl+C only
    # between its own steps, so the main thread must never wait in them.
    import os
    import queue
    import threading
    incoming, outgoing = queue.Queue(), queue.Queue()

    def port_thread():
        try:
            serve(handle, outgoing, incoming.put, lambda text: incoming.put(('note', text)))
        except OSError as exc:
            incoming.put(exc)

    threading.Thread(target=port_thread, daemon=True).start()
    proxy = Proxy(outgoing.put, log)
    print(f'{args.port} open, waiting for the phone (Ctrl+C stops)', flush=True)
    try:
        while True:
            try:
                data = incoming.get(timeout=0.01)
            except queue.Empty:
                data = None
            if isinstance(data, OSError):
                print(f'{args.port}: {data}', flush=True)
                break
            if isinstance(data, tuple):
                log(data[1])
            elif data:
                proxy.feed(data)
            proxy.poll(0.0)
            time.sleep(0.002)
    except KeyboardInterrupt:
        print('stopped', flush=True)
    # Exit at once: the port thread may be inside ReadFile, and Windows closes
    # the port and the sockets with the process.
    os._exit(0)


if __name__ == '__main__':
    if sys.platform != 'win32':
        raise SystemExit('Windows only')
    main()
