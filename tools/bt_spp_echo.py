"""Echo server on a Windows Bluetooth COM port, for BTSPP.GO1 (see docs/apps/BT_SPP_RU.md).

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
kernel32.EscapeCommFunction.argtypes = [wintypes.HANDLE, wintypes.DWORD]
kernel32.GetCommModemStatus.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
MS_CTS_ON, MS_DSR_ON, MS_RING_ON, MS_RLSD_ON = 0x10, 0x20, 0x40, 0x80
SETRTS, SETDTR = 3, 5


def open_port(name):
    handle = kernel32.CreateFileW('\\\\.\\' + name, GENERIC_READ | GENERIC_WRITE, 0, None, OPEN_EXISTING, 0, None)
    if handle in (None, INVALID_HANDLE):
        raise SystemExit(f'Cannot open {name}: Windows error {ctypes.get_last_error()}')
    # Return from ReadFile after 200 ms even when nothing came.
    timeouts = COMMTIMEOUTS(0xffffffff, 0xffffffff, 200, 0, 2000)
    kernel32.SetCommTimeouts(handle, ctypes.byref(timeouts))
    # "Ready to receive" for the phone: the B220 firmware does not transmit
    # while the peer's RFCOMM modem status says it is not ready
    # ("[BT]SPP_Tx_Int_Enable, ... peer device rx is not ready").
    for function in (SETRTS, SETDTR):
        kernel32.EscapeCommFunction(handle, function)
    return handle


def read(handle, size=512):
    buffer = ctypes.create_string_buffer(size)
    got = wintypes.DWORD(0)
    if not kernel32.ReadFile(handle, buffer, size, ctypes.byref(got), None):
        raise OSError(f'ReadFile failed: Windows error {ctypes.get_last_error()}')
    return buffer.raw[:got.value]


def modem_status(handle):
    """CTS/DSR/RLSD of the remote side (RFCOMM modem status), or None."""
    bits = wintypes.DWORD(0)
    return bits.value if kernel32.GetCommModemStatus(handle, ctypes.byref(bits)) else None


def write(handle, data):
    """May write less than asked when the write timeout passes."""
    done = wintypes.DWORD(0)
    if not kernel32.WriteFile(handle, data, len(data), ctypes.byref(done), None):
        raise OSError(f'WriteFile failed: Windows error {ctypes.get_last_error()}')
    return done.value


def serve(handle, outgoing, on_data, note, stopped=lambda: False):
    """The COM port loop of the proxy: sends everything queued in `outgoing`
    (nothing is dropped: a write that times out is continued, with reads in
    between so the phone's data keeps coming), passes received bytes to
    on_data, and notes slow writes and changes of the remote modem status."""
    # Reads return after 10 ms; a write gives up after 500 ms and is continued.
    kernel32.SetCommTimeouts(handle, ctypes.byref(COMMTIMEOUTS(0xffffffff, 0xffffffff, 10, 0, 500)))
    pending = b''
    stalled_since = None
    status = modem_status(handle)
    note(f'line: {describe_status(status)}')
    while not stopped():
        if not pending and not outgoing.empty():
            pending = outgoing.get()
        if pending:
            done = write(handle, pending)
            pending = pending[done:]
            if pending and not done:
                now = time.monotonic()
                if stalled_since is None:
                    stalled_since = now
                elif now - stalled_since > 2:
                    note(f'phone takes no data for {now - stalled_since:.0f} s ({len(pending)} bytes waiting)')
                    stalled_since = now
            else:
                stalled_since = None
        data = read(handle, 4096)
        if data:
            on_data(data)
        now_status = modem_status(handle)
        if now_status != status:
            status = now_status
            note(f'line: {describe_status(status)}')


def describe_status(bits):
    if bits is None:
        return 'unknown'
    names = [name for name, bit in (('CTS', MS_CTS_ON), ('DSR', MS_DSR_ON), ('RLSD', MS_RLSD_ON)) if bits & bit]
    return ' '.join(names) or 'all off'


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
