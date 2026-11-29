"""Build "B220 Интернет.exe" (tools/b220_internet.py) as one windowed file.

    .\\.venv\\Scripts\\python.exe -m tools.build_b220_internet

Needs PyInstaller in the project .venv (pip install pyinstaller). The result
is analysis\\pc\\B220 Интернет.exe; it runs on any Windows PC without Python.
"""
import shutil
import subprocess
import sys

from emulator.board import ROOT

NAME = 'B220 Интернет'
OUTPUT = ROOT/'analysis/pc'


def main():
    work = OUTPUT/'build'
    command = [sys.executable, '-m', 'PyInstaller', '--noconfirm', '--onefile', '--windowed', '--name', NAME,
               '--distpath', str(OUTPUT), '--workpath', str(work), '--specpath', str(work),
               '--paths', str(ROOT), str(ROOT/'tools/b220_internet.py')]
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True)
    if result.returncode:
        raise SystemExit('PyInstaller failed:\n' + result.stderr[-3000:])
    shutil.rmtree(work, ignore_errors=True)
    exe = OUTPUT/f'{NAME}.exe'
    print(f'{exe}: {exe.stat().st_size // 1024} KB')


if __name__ == '__main__':
    main()
