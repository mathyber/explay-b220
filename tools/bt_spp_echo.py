"""Echo server on a Windows Bluetooth COM port, for BTSPP.GO1 (see BT_SPP_RU.md).

Windows: Bluetooth settings -> "More Bluetooth settings" -> COM Ports -> Add ->
Incoming. That registers an SPP service the phone can connect to and gives
it a COM port number. Run:

    .\\.venv\\Scripts\\python.exe -m tools.bt_spp_echo COM5

Every received line is printed and sent back as "ECHO <line>". Ctrl+C stops it.
No third-party packages: plain Win32 calls through ctypes.
"""
import argparse
import ctypes
from ctypes import wintypes
import sys
import time

GENERIC_READ, GENERIC_WRITE, OPEN_EXISTING = 0x80000000, 0x40000000, 3
INVALID_HANDLE = ctypes.c_void_p(-1).value


class COMMTIMEOUTS(ctypes.Structure):
    _fields_ = [(name, wintypes.DWORD) for name in (
        'ReadIntervalTimeout', 'ReadTotalTimeoutMultiplier', 'ReadTotalTimeoutConstant',
        'WriteTotalTimeoutMultiplier', 'WriteTotalTimeoutConstant')]


kernel32 = ctypes.WinDLL('kernel32', use_last_error=True)
kernel32.CreateFileW.restype = wintypes.HANDLE
kernel32.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID,
                                 wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
kernel32.ReadFile.argtypes = [wintypes.HANDLE, wintypes.LPVOID, wintypes.DWORD,
                              ctypes.POINTER(wintypes.DWORD), wintypes.LPVOID]
kernel32.WriteFile.argtypes = [wintypes.HANDLE, wintypes.LPCVOID, wintypes.DWORD,
                               ctypes.POINTER(wintypes.DWORD), wintypes.LPVOID]
kernel32.SetCommTimeouts.argtypes = [wintypes.HANDLE, ctypes.POINTER(COMMTIMEOUTS)]
kernel32.CloseHandle.argtypes = [wintypes.HANDLE]


def open_port(name):
    handle = kernel32.CreateFileW('\\\\.\\' + name, GENERIC_READ | GENERIC_WRITE, 0, None, OPEN_EXISTING, 0, None)
    if handle in (None, INVALID_HANDLE):
        raise SystemExit(f'Cannot open {name}: Windows error {ctypes.get_last_error()}')
    # Return from ReadFile after 200 ms even when nothing came.
    timeouts = COMMTIMEOUTS(0xffffffff, 0xffffffff, 200, 0, 2000)
    kernel32.SetCommTimeouts(handle, ctypes.byref(timeouts))
    return handle


def read(handle, size=512):
    buffer = ctypes.create_string_buffer(size)
    got = wintypes.DWORD(0)
    if not kernel32.ReadFile(handle, buffer, size, ctypes.byref(got), None):
        raise OSError(f'ReadFile failed: Windows error {ctypes.get_last_error()}')
    return buffer.raw[:got.value]


def write(handle, data):
    done = wintypes.DWORD(0)
    if not kernel32.WriteFile(handle, data, len(data), ctypes.byref(done), None):
        raise OSError(f'WriteFile failed: Windows error {ctypes.get_last_error()}')
    return done.value


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('port', help='Incoming Bluetooth COM port, e.g. COM5')
    args = parser.parse_args()
    handle = open_port(args.port)
    print(f'{args.port} open, waiting for the phone (Ctrl+C stops)')
    pending = b''
    try:
        while True:
            data = read(handle)
            if not data:
                continue
            stamp = time.strftime('%H:%M:%S')
            print(f'{stamp} <- {len(data)} bytes: {data!r}')
            pending += data
            while b'\n' in pending:
                line, pending = pending.split(b'\n', 1)
                reply = b'ECHO ' + line.rstrip(b'\r') + b'\r\n'
                write(handle, reply)
                print(f'{stamp} -> {reply!r}')
    except KeyboardInterrupt:
        pass
    finally:
        kernel32.CloseHandle(handle)


if __name__ == '__main__':
    if sys.platform != 'win32':
        raise SystemExit('Windows only')
    main()
