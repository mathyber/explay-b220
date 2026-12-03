"""Files for the memory card of a real B220 with the CUT firmware.

python -m tools.build_phone_card [--out analysis/phone-card] [--jar game.jar ...] [--debug]
Builds the programs into APPS\\ of one folder (the firmware lists every *.GO1 of
E:\\APPS\\ by itself, no list file); copy the folder's contents to the root of
the card. JARs go into JAVA\\ (already there are kept): the Java list
shows every .jar in E:\\JAVA\\. --debug adds JAVALOG.GO1 (writes E:\\JAVA.LOG),
MEMTEST.GO1 and FILES.GO1. Nothing is written to the emulator's card image.
"""
import argparse
import shutil
from pathlib import Path

from emulator.firmware import ROOT
from .build_native_app import compile_native

DEFAULT_OUT = ROOT/'analysis/phone-card'
# The browser lives in its own repository (https://github.com/mathyber/klavisch-browser),
# next to this one: its build/BROWSER.GO1 is copied when it exists.
BROWSER = ROOT.parent/'klavisch-browser/build/BROWSER.GO1'
# So does the Java machine (https://github.com/mathyber/klavisch-java):
# python -m tools.build_java [--log] there makes these.
JAVA = ROOT.parent/'klavisch-java/build'


def build(out, jars=(), debug=False):
    from .build_editor import build as build_editor
    from .build_s40_home import build as build_s40_home
    out.mkdir(parents=True, exist_ok=True)
    files = {
        'BENCH.GO1': compile_native(ROOT/'apps/card_bench.c'),
        'SNAKE.GO1': compile_native(ROOT/'apps/card_snake.c'),
        'EDITOR.GO1': build_editor(),
        'S40HOME.GO1': build_s40_home(),
    }
    if BROWSER.exists():
        files['BROWSER.GO1'] = BROWSER.read_bytes()
    else:
        print(f'No {BROWSER}: build it in klavisch-browser (python -m tools.build_browser)')
    java = ['JAVA.GO1', 'JAVALIB.JAR', *(['JAVALOG.GO1'] if debug else [])]
    for name in java:
        if (JAVA/name).exists():
            files[name] = (JAVA/name).read_bytes()
        else:
            print(f'No {JAVA/name}: build it in klavisch-java (python -m tools.build_java{" --log" if name == "JAVALOG.GO1" else ""})')
    if debug:
        files['MEMTEST.GO1'] = compile_native(ROOT/'apps/card_memtest.c')
        files['FILES.GO1'] = compile_native(ROOT/'apps/card_files.c')
    # Programs go to APPS\ (the firmware lists every *.GO1 there and in the root by
    # itself); their data (JAVALIB.JAR, JAVA\, *.TXT) stays in the root. Leftovers of
    # the former layout are removed: a root copy of a program would be listed twice.
    (out/'APPS').mkdir(exist_ok=True)
    for old in ['APPS.LST', *(p.name for p in out.glob('*.GO1'))]:
        (out/old).unlink(missing_ok=True)
    for name, data in files.items():
        (out/'APPS'/name if name.endswith('.GO1') else out/name).write_bytes(data)
    (out/'JAVA').mkdir(exist_ok=True)
    for jar in jars:
        shutil.copyfile(jar, out/'JAVA'/jar.name)
    return files


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--out', type=Path, default=DEFAULT_OUT)
    parser.add_argument('--jar', type=Path, action='append', default=[], help='J2ME game or application for E:\\JAVA\\ (repeatable)')
    parser.add_argument('--debug', action='store_true', help='also JAVALOG.GO1 and MEMTEST.GO1')
    args = parser.parse_args()
    try:
        files = build(args.out, args.jar, args.debug)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    print(f'{args.out}:')
    for name, data in files.items():
        print(f'  {name:12s} {len(data):>8}')
    print('  programs in APPS\\, data and JAVA\\ in the root (copy everything to the root of the card)')


if __name__ == '__main__':
    main()
