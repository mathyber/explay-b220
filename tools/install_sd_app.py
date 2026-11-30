"""Install independent GO1V/GO1N programs into the root of the emulator card (the list builds itself)."""
import argparse
import hashlib
import re
from pathlib import Path

from emulator.board import ROOT
from emulator.card_image import CardImage
from .go1asm import assemble
from .sd_image import Fat16,create_image


def default_card():
    """The card of the main firmware (CUT); the SD APP variant has no launcher of its own."""
    digest=hashlib.sha256((ROOT/'analysis/firmware-patches/cut/b220-cut.bin').read_bytes()).hexdigest()
    return ROOT/'analysis/emulator/experiments'/digest/'sd-card.img'


def application_name(source,name=None):
    if name is None:
        stem=source.stem
        if stem.startswith('card_'):stem=stem[5:]
        name=stem.upper()+'.GO1'
    name=name.upper()
    if not re.fullmatch(r'[A-Z0-9_]{1,8}\.GO1',name):
        raise ValueError('Use --name NAME.GO1 with an ASCII 8.3 name')
    return name


def update_catalog(volume):
    """The firmware lists every *.GO1 by itself (E:\APPS\ and the root): no list file."""
    # Programs of the former .B22 format (magics B22N/B22V) no longer load: drop them.
    for old in [e['name'] for e in volume.entries() if not e['directory'] and e['name'].endswith('.B22')]:
        volume.remove_file(old)
    if any(e['name']=='APPS.LST' and not e['directory'] for e in volume.entries()):
        volume.remove_file('APPS.LST')  # the former list, no longer read
    names=[e['name'] for e in volume.entries() if not e['directory'] and e['name'].endswith('.GO1')]
    if len(names)>32:raise ValueError('The selector shows at most 32 applications')


def program_bytes(source):
    """GO1V assembly, GO1N C source or an already built .GO1 file."""
    suffix=source.suffix.lower()
    if suffix=='.c':
        from .build_native_app import compile_native
        return compile_native(source)
    if suffix=='.go1':return source.read_bytes()
    return assemble(source.read_text(encoding='utf-8-sig'))


def install(source,card,ensure=False,name=None):
    name=application_name(source,name)
    program=program_bytes(source)
    card.parent.mkdir(parents=True,exist_ok=True)
    if not card.exists():
        volume=Fat16(create_image());volume.add_file(name,program);update_catalog(volume)
        with card.open('xb') as stream:stream.write(volume.image)
        return 'created'
    with CardImage(card) as image:
        volume=Fat16(image.data)
        kept=ensure and any(e['name']==name and not e['directory'] for e in volume.entries())
        if not kept:volume.replace_file(name,program)
        update_catalog(volume)
        image.replace_contents(volume.image)
    return 'kept' if kept else 'installed'


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source',type=Path,nargs='?',default=ROOT/'apps/card_demo.go1asm')
    parser.add_argument('--card',type=Path)
    parser.add_argument('--ensure',action='store_true',help='Keep an existing application file unchanged')
    parser.add_argument('--name',help='Override the installed ASCII 8.3 name')
    parser.add_argument('--examples',action='store_true',help='Install both example programs, keeping existing copies')
    args=parser.parse_args()
    try:
        card=args.card or default_card()
        if args.examples:
            for source in (ROOT/'apps/card_demo.go1asm',ROOT/'apps/card_second.go1asm',ROOT/'apps/card_native.c',ROOT/'apps/card_screen.c'):
                install(source,card,ensure=True)
            result='examples ready'
        else:result=install(args.source,card,args.ensure,args.name)
    except (ValueError,OSError) as exc:parser.error(f'{exc}. Close the emulator before changing its SD image.')
    print(f'{result}: {card}')


if __name__=='__main__':main()
