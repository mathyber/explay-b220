"""Put the Java machine and J2ME games on the emulator's SD card image.

Run as python -m tools.install_java [--jar game.jar ...] [--card IMG] [--log].
The machine lives in its own repository (https://github.com/mathyber/klavisch-java),
next to this one: its build/JAVA.GO1 and build/JAVALIB.JAR (python -m tools.build_java
there) go to the card root, JARs to E:\\JAVA\\ under their own names. --log takes
build/JAVALOG.GO1 too (python -m tools.build_java --log). Without --card the files go
to the card of the current CUT firmware. Close the emulator first: it locks the image.
For a real phone's card see tools.build_phone_card.
"""
import argparse
import hashlib
from pathlib import Path

from emulator.board import ROOT
from emulator.card_image import CardImage
from .install_sd_app import update_catalog
from .sd_image import Fat16, create_image

JAVA = ROOT.parent/'klavisch-java/build'
FIRMWARE = ROOT/'analysis/firmware-patches/cut/b220-cut.bin'


def default_card():
    digest = hashlib.sha256(FIRMWARE.read_bytes()).hexdigest()
    return ROOT/'analysis/emulator/experiments'/digest/'sd-card.img'


def install(card, files):
    card.parent.mkdir(parents=True, exist_ok=True)
    if not card.exists():
        volume = Fat16(create_image())
        for name, data in files.items():
            volume.add_file(name, data)
        update_catalog(volume)
        card.write_bytes(volume.image)
        return
    with CardImage(card) as image:
        volume = Fat16(image.data)
        for name, data in files.items():
            volume.replace_file(name, data)
        update_catalog(volume)
        image.replace_contents(volume.image)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--jar', type=Path, action='append', default=[], help='J2ME game for E:\\JAVA\\ (repeatable)')
    parser.add_argument('--card', type=Path)
    parser.add_argument('--log', action='store_true', help='also JAVALOG.GO1')
    args = parser.parse_args()
    try:
        names = ['JAVA.GO1', 'JAVALIB.JAR', *(['JAVALOG.GO1'] if args.log else [])]
        missing = [n for n in names if not (JAVA/n).exists()]
        if missing:
            raise ValueError(f'No {", ".join(str(JAVA/n) for n in missing)}: build them in klavisch-java '
                             '(python -m tools.build_java)')
        files = {name: (JAVA/name).read_bytes() for name in names}
        files.update({f'JAVA/{jar.name}': jar.read_bytes() for jar in args.jar})
        card = args.card or default_card()
        install(card, files)
    except (OSError, ValueError) as exc:
        parser.error(f'{exc}. Close the emulator before changing its SD image.')
    print(', '.join(f'{name} {len(data)} bytes' for name, data in files.items()), '->', card)


if __name__ == '__main__':
    main()
