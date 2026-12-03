"""Build S40HOME.GO1: a demo of a Series 40 style home screen for the B220.

python -m tools.build_s40_home [--out analysis/phone-card/APPS/S40HOME.GO1]
Antialiased Nokia Standard Multiscript fonts (AF v1, as EDITOR.GO1 uses) are
generated into analysis/s40home/s40_font.c: 12 and 14 px regular, 16 px bold,
and a large 44 px set with only the clock's digits and colon.
"""
import argparse
from pathlib import Path

from emulator.firmware import ROOT
from .build_editor import BOLD, FONT, rasterise
from .build_native_app import compile_native

OUTPUT = ROOT/'analysis/s40home'
DEFAULT_OUT = ROOT/'analysis/phone-card/APPS/S40HOME.GO1'
SOURCE = ROOT/'apps/s40home/s40home.c'
CLOCK = [ord(c) for c in '0123456789:']
FONTS = (('font_12', 12, FONT, None), ('font_14', 14, FONT, None), ('font_bold_16', 16, BOLD, None),
         ('font_clock', 44, FONT, CLOCK))


def font_data():
    OUTPUT.mkdir(parents=True, exist_ok=True)
    target = OUTPUT/'s40_font.c'
    parts = []
    for name, pixels, path, characters in FONTS:
        data = rasterise(pixels, path) if characters is None else rasterise(pixels, path, characters)
        parts.append(f'const unsigned char {name}[] = {{\n' +
                     ',\n'.join(','.join(str(b) for b in data[i:i+24]) for i in range(0, len(data), 24)) +
                     '\n};\n')
    target.write_text('/* Generated antialiased Nokia fonts, AF v1 (tools/build_s40_home.py). */\n' +
                      '\n'.join(parts), encoding='ascii')
    return target


def build():
    return compile_native(SOURCE, sources=[font_data()])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, default=DEFAULT_OUT)
    args = parser.parse_args()
    try:
        program = build()
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_bytes(program)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    print(f'{args.out}: {len(program)} bytes')


if __name__ == '__main__':
    main()
