"""Build EDITOR.GO1 with antialiased Nokia Standard Multiscript fonts.

python -m tools.build_editor [--out analysis/phone-card/APPS/EDITOR.GO1]
No JDK, network access or third-party C libraries are needed.
"""
import argparse
import math
import struct
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

from emulator.firmware import ROOT
from .build_font import CHARACTERS
from .build_native_app import compile_native

OUTPUT = ROOT/'analysis/editor'
DEFAULT_OUT = ROOT/'analysis/phone-card/APPS/EDITOR.GO1'
FONT = ROOT/'analysis/donor-fonts/font/NokiaStandardMultiscript.ttf'
BOLD = ROOT/'analysis/donor-fonts/font/NokiaStandardMultiscript-Bold.ttf'


def rasterise(pixels, path=FONT, characters=CHARACTERS):
    """AF v1: BF-style glyph table, followed by packed 4-bit alpha masks.

    Crop excessive TTF line metrics to the actual character bounds. Each glyph
    starts on a byte boundary; its alpha pixels run across rows, high nibble first.
    Supersampling and stem gain follow the firmware's antialiased font approach.
    """
    if not path.exists():
        raise ValueError(f'Nokia font is missing: {path}')
    scale = 4
    font = ImageFont.truetype(str(path), pixels*scale)
    bounds = {c: font.getbbox(chr(c), anchor='ls') for c in characters}
    top = math.floor(min(b[1] for b in bounds.values())/scale)
    bottom = math.ceil(max(b[3] for b in bounds.values())/scale)
    height = bottom-top
    entries, masks = [], bytearray()
    for c in characters:
        left = min(0, math.floor(bounds[c][0]/scale))
        advance = max(1, round(font.getlength(chr(c))/scale))
        width = max(advance, math.ceil(bounds[c][2]/scale))-left
        image = Image.new('L', (width*scale, height*scale))
        ImageDraw.Draw(image).text((-left*scale, -top*scale), chr(c), font=font,
                                   fill=255, anchor='ls')
        image = image.resize((width, height), Image.Resampling.BOX)
        data = bytearray((width*height+1)//2)
        for i, value in enumerate(image.getdata()):
            alpha = (min(255, round(value*1.35))*15+127)//255
            data[i//2] |= alpha << 4 if i % 2 == 0 else alpha
        entries.append((c, advance, width, len(masks)))
        masks += data
    header = b'AF'+bytes([1, height, -top, 0])+struct.pack('>H', len(entries))
    return header+b''.join(struct.pack('>HBBI', *e) for e in entries)+masks


def font_data():
    OUTPUT.mkdir(parents=True, exist_ok=True)
    target = OUTPUT/'editor_font.c'
    fonts = []
    for pixels in (10, 12, 14):
        data = rasterise(pixels)
        fonts.append(f'const unsigned char editor_font_{pixels}[] = {{\n' +
                      ',\n'.join(','.join(str(b) for b in data[i:i+24]) for i in range(0, len(data), 24)) +
                      '\n};\n')
    target.write_text('/* Generated antialiased Nokia fonts, AF v1. */\n' + '\n'.join(fonts), encoding='ascii')
    return target


def build():
    return compile_native(ROOT/'apps/editor/editor.c', sources=[font_data()])


def build_host():
    """Compile the same editor and a deterministic card/input harness for tests."""
    import os
    import subprocess
    from .setup_arm_toolchain import EXECUTABLE
    data = font_data()
    environment = os.environ.copy()
    environment['ZIG_GLOBAL_CACHE_DIR'] = str(ROOT/'analysis/toolchains/cache')
    environment['ZIG_LOCAL_CACHE_DIR'] = str(ROOT/'analysis/toolchains/local-cache')
    target = OUTPUT/'editor_host.exe'
    command = [str(EXECUTABLE), 'cc', '-target', 'x86_64-windows-gnu', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-Ipatches', str(ROOT/'apps/editor/host_test.c'),
               str(data), '-o', str(target)]
    result = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True, text=True)
    if result.returncode:
        raise ValueError('Editor host build failed:\n'+result.stderr)
    return target


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, default=DEFAULT_OUT)
    args = parser.parse_args()
    data = build()
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(data)
    print(f'{args.out}: {len(data)} bytes')


if __name__ == '__main__':
    main()
