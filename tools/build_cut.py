"""Remove unused built-in content from a separate white-clock PS; run as python -m tools.build_cut.

Step 1, wallpapers: the four built-in pictures are replaced by the default black
one, the Display -> Wallpaper list keeps only "Default" and "Other wallpaper",
and the four resource slots become free ROM (0xFF after a copy of the black SJPG).
Image records keep their sizes, so every following resource stays in place.
Steps 2-3: Media library leaves Multimedia, Social networks leaves the main menu
(items and position icons move up), and its idle shortcut opens SD Apps.
The power-on GIF becomes a black screen with dots; World time leaves Tools
and its world map becomes a small black bitmap.
Freed regions are listed in the manifest for later code or data.
Fonts: grey-level copies of the four font sets go to freed ROM and the native
glyph loops blend their pixels (tools.font_alpha, docs/firmware/CUT_RU.md).
Last, icons/<module>/<index>.png (tools.icon_studio) replace firmware images;
one heavier than the original moves into freed ROM (docs/firmware/ICONS_RU.md).
"""
import argparse
import hashlib
import io
import json
from pathlib import Path
import struct

from PIL import Image, ImageDraw

from emulator.firmware import ROOT, load_firmware, protect_outputs
from .map_resources import WALLPAPERS, WALLPAPER_KEPT, sjpg_header

DIRECTORY = ROOT/'analysis/firmware-patches/cut'
DEFAULT_SOURCE = ROOT/'analysis/firmware-patches/white-clock/b220-white-clock.bin'
SLOTS_END = 0xa9a90
BLACK_SIZE = 785
# Image IDs used by the idle screen and preview: table[stored index - 1].
WALLPAPER_IDS = 0x6d05e0
BLACK_ID = 0x400002ac


def sha(data):
    return hashlib.sha256(data).hexdigest()


def thumb_b(at, target):
    offset = target-(at+4)
    if offset & 1 or not -2048 <= offset >> 1 < 1024:
        raise ValueError(f'Branch out of range at {at:#x}')
    return 0xe000 | ((offset >> 1) & 0x7ff)


# (address, original halfword, new halfword, reason); Thumb, big-endian.
WALLPAPER_CODE = (
    (0x1c9ade, 0x2106, 0x2102, 'list window: 2 items instead of 6'),
    (0x1c9b1c, 0x2805, 0x2801, 'OK on item 1 opens "Other wallpaper"'),
    (0x1c9b50, 0xab00, 0x2100, 'refocus: built-in wallpaper is always item 0'),
    (0x1c9b52, 0x8a98, thumb_b(0x1c9b52, 0x1c9b5e), 'refocus: skip stored index'),
    (0x1c9b5c, 0x2105, 0x2101, 'refocus: "Other wallpaper" is item 1'),
    (0x4b63a4, 0x00a0, thumb_b(0x4b63a4, 0x4b63ba), 'list fill: skip "Wallpaper 1..4"'),
    (0x4b63ee, 0xab00, 0x2400, 'list fill: built-in wallpaper is always item 0'),
    (0x4b63f0, 0x8a98, thumb_b(0x4b63f0, 0x4b63fc), 'list fill: skip stored index'),
    (0x4b63fa, 0x2405, 0x2401, 'list fill: "Other wallpaper" is item 1'),
)


def cut_wallpapers(image, output):
    changes, free = [], []
    for address, old, new, reason in WALLPAPER_CODE:
        if struct.unpack_from('>H', image, address)[0] != old:
            raise ValueError(f'Unexpected instruction at {address:#x}')
        struct.pack_into('>H', output, address, new)
        changes.append(dict(start=hex(address), size=2, kind=reason))
    ids = [struct.unpack_from('>I', image, WALLPAPER_IDS+i*4)[0] for i in range(5)]
    if ids != list(range(BLACK_ID, BLACK_ID+5)):
        raise ValueError('Unexpected wallpaper image table')
    for index in range(1, 5):
        struct.pack_into('>I', output, WALLPAPER_IDS+index*4, BLACK_ID)
    changes.append(dict(start=hex(WALLPAPER_IDS+4), size=16, kind='wallpaper image IDs 2..5 -> default black'))
    black = image[WALLPAPER_KEPT:WALLPAPER_KEPT+BLACK_SIZE]
    if sjpg_header(image, WALLPAPER_KEPT) != (176, 220) or image[WALLPAPER_KEPT+BLACK_SIZE:WALLPAPER_KEPT+BLACK_SIZE+3] != b'\xad\xad\xad':
        raise ValueError('Unexpected default black wallpaper')
    for start, end in zip(WALLPAPERS, WALLPAPERS[1:]+(SLOTS_END,)):
        if sjpg_header(image, start) != (176, 220):
            raise ValueError(f'No wallpaper at {start:#x}')
        # 4-byte aligned free tail after a decodable black copy.
        tail = (start+BLACK_SIZE+3) & ~3
        output[start:start+BLACK_SIZE] = black
        output[start+BLACK_SIZE:end] = b'\xff'*(end-start-BLACK_SIZE)
        changes.append(dict(start=hex(start), size=end-start, kind='wallpaper slot: black copy + free tail'))
        free.append(dict(start=hex(tail), end=hex(end), size=end-tail, origin=f'wallpaper {start:#x}'))
    return changes, free


# Menu group: u32 items, u32 style, u32 title, 3 softkeys, u16 count, u16 0.
# Menu item: 40 bytes; u32 menu id, ..., u32 text at +0x14, u32 icon at +0x18.
GROUP_COUNT, ITEM_SIZE = 0x18, 40
MULTIMEDIA = 0x6db280
MAIN_MENU = (0x6db0c0, 0x6db0dc)  # grid and list views share one item array
MEDIA_LIBRARY_TEXT, SOCIAL_TEXT = 0x400004d2, 0x400004cc
# Main menu grid icons follow item positions, not items: normal and focused.
MAIN_ICONS = (0x70d46c, 0x70d49c)


def group(image, address):
    items, style, title = struct.unpack_from('>3I', image, address)
    count, zero = struct.unpack_from('>HH', image, address+GROUP_COUNT)
    if zero or not 0 < count <= 30:
        raise ValueError(f'Unexpected menu group at {address:#x}')
    return items, count


def remove_item(image, output, groups, text, reason):
    """Drop one item: later items move up, the freed last slot is zeroed."""
    items, count = group(image, groups[0])
    if any(group(image, g) != (items, count) for g in groups):
        raise ValueError('Menu views disagree')
    texts = [struct.unpack_from('>I', image, items+i*ITEM_SIZE+0x14)[0] for i in range(count)]
    if texts.count(text) != 1:
        raise ValueError(f'Menu item {text:#x} not found once')
    index = texts.index(text)
    start, end = items+index*ITEM_SIZE, items+count*ITEM_SIZE
    output[start:end-ITEM_SIZE] = image[start+ITEM_SIZE:end]
    output[end-ITEM_SIZE:end] = bytes(ITEM_SIZE)
    changes = [dict(start=hex(start), size=end-start, kind=f'{reason}: items after {index} move up')]
    for address in groups:
        struct.pack_into('>H', output, address+GROUP_COUNT, count-1)
        changes.append(dict(start=hex(address+GROUP_COUNT), size=2, kind=f'{reason}: {count} -> {count-1} items'))
    return changes, index, count


def remove_icon(image, output, table, index, count, reason):
    """Shift position icons; the unused last position keeps its old icon."""
    icons = list(struct.unpack_from(f'>{count}I', image, table))
    if any(icon >> 16 != 0x4000 for icon in icons):
        raise ValueError(f'Unexpected icon table at {table:#x}')
    icons = icons[:index]+icons[index+1:]+icons[-1:]
    struct.pack_into(f'>{count}I', output, table, *icons)
    return dict(start=hex(table), size=count*4, kind=f'{reason}: icons after {index} move up')


# Idle shortcut bar: functions 0..18 dispatch through this pointer table
# (copied by 0x278a6c); the six chosen numbers live in NV item 0xd003e,
# default [0, 17, 1, 3, 4, 2]. Number 17 opened Social networks.
SHORTCUT_ACTIONS, SOCIAL_SHORTCUT = 0x6e24b4, 17
SOCIAL_ACTION = 0x278c77
SD_APPS_ENTRY = 0x60eee9  # Games entry, already redirected to the SD Apps list


def cut_shortcut(image, output):
    address = SHORTCUT_ACTIONS+SOCIAL_SHORTCUT*4
    if struct.unpack_from('>I', image, address)[0] != SOCIAL_ACTION:
        raise ValueError('Unexpected Social networks shortcut action')
    if image[SD_APPS_ENTRY-1:SD_APPS_ENTRY+3] != bytes.fromhex('4b004718'):
        raise ValueError('SD Apps entry is missing; build on the SD-app chain')
    struct.pack_into('>I', output, address, SD_APPS_ENTRY)
    return dict(start=hex(address), size=4, kind='idle shortcut 17: Social networks -> SD Apps (icon unchanged)')


# Power-on animation: SGIF record (12-byte header + GIF89a 176x220, 10 frames, 3.36 s).
BOOT_SLOT, BOOT_END = 0x86934, 0x972ee
BOOT_HEADER = bytes.fromhex('53474946 0001 00dc 00b0 0000')  # 'SGIF', 1, height, width, 0
DOTS_Y = 108  # three white 4x4 dots centred on a black screen
DOT_STATES = (0, 1, 2, 3, 0, 1, 2, 3)
DOT_DURATIONS = (360, 400, 400, 400, 400, 400, 400, 600)  # same 3.36 s as the original


def boot_gif(original):
    """Black screen, then three blinking dots; later frames update only the dots."""
    source = Image.open(io.BytesIO(original))
    if source.size != (176, 220) or source.n_frames != 10:
        raise ValueError('Unexpected power-on GIF')

    def frame(dots):
        picture = Image.new('P', (176, 220), 0)
        picture.putpalette([0, 0, 0, 255, 255, 255])
        draw = ImageDraw.Draw(picture)
        for i in range(dots):
            x = 78+i*8
            draw.rectangle((x, DOTS_Y, x+3, DOTS_Y+3), fill=1)
        return picture
    frames = [frame(n) for n in DOT_STATES]
    stream = io.BytesIO()
    frames[0].save(stream, 'GIF', save_all=True, append_images=frames[1:], duration=list(DOT_DURATIONS),
                   loop=0, disposal=1, optimize=False)
    data = stream.getvalue()
    check = Image.open(io.BytesIO(data))
    if check.size != (176, 220) or check.n_frames != len(DOT_STATES):
        raise ValueError('Generated GIF does not round-trip')
    for index in range(1, check.n_frames):
        check.seek(index)
        left, top, right, bottom = check.tile[0][1]
        if top < DOTS_Y or bottom > DOTS_Y+4:
            raise ValueError('Dot frame is not a partial update')
    return data


def cut_boot_animation(image, output):
    if image[BOOT_SLOT:BOOT_SLOT+12] != BOOT_HEADER or image[BOOT_END-1] != 0x3b or image[BOOT_END:BOOT_END+2] != b'\xad\xad':
        raise ValueError('Unexpected power-on animation slot')
    data = boot_gif(image[BOOT_SLOT+12:BOOT_END])
    end = BOOT_SLOT+12+len(data)
    output[BOOT_SLOT+12:end] = data
    output[end:BOOT_END] = b'\xff'*(BOOT_END-end)
    tail = (end+3) & ~3
    return ([dict(start=hex(BOOT_SLOT+12), size=BOOT_END-BOOT_SLOT-12,
                  kind=f'power-on GIF: black screen + blinking dots ({len(data)} bytes) + free tail')],
            [dict(start=hex(tail), end=hex(BOOT_END), size=BOOT_END-tail, origin='power-on animation')])


# World time: Tools item (menu id 0x6d) and the same item in the "Others" group.
TOOLS, OTHERS = 0x6db168, 0x6db264
WORLD_TIME_TEXT = 0x400003bf
# World map, MB RLE 176x80 in the Tools resource module; used only by the
# world time window (image list at 0x3cae38).
WORLD_MAP, WORLD_MAP_SIZE = 0x15e70c, 22850


def solid_mb(header, width, height, color=0):
    """MB RLE bitmap of one color: per row one (repeat=width, literal=0) packet and 00 00."""
    if width > 255:
        raise ValueError('Row too wide for one RLE packet')
    rows = (bytes((width, 0))+struct.pack('>H', color)+b'\0\0')*height
    data = bytearray(header)+rows
    struct.pack_into('>I', data, 2, len(data))
    struct.pack_into('>I', data, 34, len(rows))
    return bytes(data)


def cut_world_time(image, output):
    changes = []
    for address in (TOOLS, OTHERS):
        more, _, _ = remove_item(image, output, (address,), WORLD_TIME_TEXT, f'menu {address:#x} without World time')
        changes += more
    header = image[WORLD_MAP:WORLD_MAP+66]
    if struct.unpack_from('>2sI', header) != (b'MB', WORLD_MAP_SIZE) or struct.unpack_from('>II', header, 18) != (176, 80):
        raise ValueError('Unexpected world map bitmap')
    small = solid_mb(header, 176, 80)
    end = WORLD_MAP+len(small)
    output[WORLD_MAP:end] = small
    output[end:WORLD_MAP+WORLD_MAP_SIZE] = b'\xff'*(WORLD_MAP+WORLD_MAP_SIZE-end)
    tail = (end+3) & ~3
    changes.append(dict(start=hex(WORLD_MAP), size=WORLD_MAP_SIZE, kind=f'world map: black {len(small)}-byte MB + free tail'))
    return changes, [dict(start=hex(tail), end=hex(WORLD_MAP+WORLD_MAP_SIZE),
                          size=WORLD_MAP+WORLD_MAP_SIZE-tail, origin='world map')]


def cut_links(image, output):
    changes, _, _ = remove_item(image, output, (MULTIMEDIA,), MEDIA_LIBRARY_TEXT, 'Multimedia without Media library')
    reason = 'Main menu without Social networks'
    more, index, count = remove_item(image, output, MAIN_MENU, SOCIAL_TEXT, reason)
    changes += more+[remove_icon(image, output, table, index, count, reason) for table in MAIN_ICONS]
    changes.append(cut_shortcut(image, output))
    return changes, []


# Texts of the main resource module: header +0x24 is the offset of a block that
# starts with two (table offset, u32) language entries; each table holds one u32
# offset per text, relative to the module. A text is u16 0x8000, u16 byte length,
# UTF-16BE characters, zero padding to 4 bytes. Language 0 is English, 1 Russian.
MAIN_MODULE = 0x2884
GAMES_TEXT = 0x40000027
# The menu dispatcher (0x25e7f8) sends menu id 0xc0002, compared with the
# literal at 0x25eab0, straight to the SD Apps entry (0x25ea00 -> 0x60eee9);
# Games' own id 0x37 would open the Games list first.
SD_APPS_MENU_ID, SD_APPS_ID_LITERAL = 0xc0002, 0x25eab0
SD_APPS_LABEL = ('Applications', 'Приложения')   # language 0 English, 1 Russian
# Social networks' grid icons (images main/342 and main/351) become SD Apps'.
SD_APPS_ICONS = (0x40000157, 0x40000160)


def text_slot(image, text, language):
    block, count = struct.unpack_from('>II', image, MAIN_MODULE+0x24)
    table = struct.unpack_from('>I', image, MAIN_MODULE+block+language*8)[0]
    number = (text & 0xffff)-1
    if text >> 16 != 0x4000 or not 0 <= number < count-1:
        raise ValueError(f'Text {text:#x} is not in the main module')
    start, end = struct.unpack_from('>II', image, MAIN_MODULE+table+number*4)
    if struct.unpack_from('>H', image, MAIN_MODULE+start)[0] != 0x8000:
        raise ValueError(f'Unexpected text record for {text:#x}')
    return MAIN_MODULE+start, end-start


def rewrite_text(image, output, text, values):
    """values: one string for both languages, or (English, Russian)."""
    changes = []
    for language in (0, 1):
        value = values[language] if isinstance(values, tuple) else values
        address, size = text_slot(image, text, language)
        data = struct.pack('>HH', 0x8000, len(value)*2)+value.encode('utf-16-be')
        if len(data) > size:
            raise ValueError(f'"{value}" does not fit text {text:#x}')
        output[address:address+size] = data+bytes(size-len(data))
        changes.append(dict(start=hex(address), size=size, kind=f'text {text:#x} language {language}: "{value}"'))
    return changes


# Settings -> Quick access lists idle shortcut functions 0..17 (handler near
# 0x278800): its list position is the function number. Games (7) only opens a
# window with SD Apps, which is shortcut 17, so it leaves the list: positions
# after it are one function higher.
SHORTCUT_LIST_LOOP, SHORTCUT_LIST_END = 0x278884, 0x27889a   # append items 0..17
SHORTCUT_LIST_GET = 0x278852    # BL: list position of the chosen item
SHORTCUT_LIST_SET = 0x2788f0    # movs r2,#1; adds r1,r4,#0 before "highlight r4"
LIST_APPEND, LIST_POSITION = 0x1c682c, 0x395e24
GAMES_SHORTCUT, SHORTCUT_LIST_SIZE = 7, 18
SHORTCUT_LIST_BYTES = {SHORTCUT_LIST_LOOP: '00a0492b1c3b580849251c32f74dffcc34012c12d3f4',
                       SHORTCUT_LIST_GET: 'f11dfae7', SHORTCUT_LIST_SET: '22011c21'}


LABEL_WRAPPER_CODE = bytes.fromhex('b4104c0542a3d1024b05240894014c0346a4bc10476046c0')


def time_title_back(image, output, free):
    """The early label demo (tools.build_ui_label) makes the date/time screen's
    title "B220 MOD": its call site goes to a wrapper that swaps the "Время"
    string. The call site gets the original BL to the stock text drawing again,
    and the wrapper (code, literals) and its "B220 MOD" string become free ROM."""
    from .build_ui_label import HOOK, NATIVE_DRAW, ORIGINAL_TEXT, TEXT
    from .thumb_asm import bl_bytes
    original = bl_bytes(HOOK, NATIVE_DRAW)
    if image[HOOK:HOOK+4] == original:
        return []
    hi, lo = struct.unpack_from('>HH', image, HOOK)
    if hi & 0xf800 != 0xf000 or lo & 0xf800 != 0xf800:
        raise ValueError('Unexpected time title call site')
    offset = (hi & 0x7ff) << 12 | (lo & 0x7ff) << 1
    wrapper = HOOK+4+(offset-(1 << 23) if offset & (1 << 22) else offset)
    size = len(LABEL_WRAPPER_CODE)+12
    text_at = struct.unpack_from('>I', image, wrapper+size-4)[0]
    string = TEXT.encode('utf-16-be')+b'\0\0'
    if (image[wrapper:wrapper+len(LABEL_WRAPPER_CODE)] != LABEL_WRAPPER_CODE
            or struct.unpack_from('>II', image, wrapper+len(LABEL_WRAPPER_CODE)) != (ORIGINAL_TEXT, NATIVE_DRAW | 1)
            or image[text_at:text_at+len(string)] != string):
        raise ValueError('Unexpected label wrapper')
    output[HOOK:HOOK+4] = original
    output[wrapper:wrapper+size] = b'\xff'*size
    output[text_at:text_at+len(string)] = b'\xff'*len(string)
    for start, end, origin in ((wrapper, wrapper+size, 'label wrapper'), (text_at, text_at+len(string), '"B220 MOD" string')):
        aligned = (start+3) & ~3
        if end-aligned >= 8:
            free.append(dict(start=hex(aligned), end=hex(end), size=end-aligned, origin=origin))
    return [dict(start=hex(HOOK), size=4, kind='date/time title: stock drawing ("Время" instead of "B220 MOD")'),
            dict(start=hex(wrapper), size=size, kind='label wrapper removed'),
            dict(start=hex(text_at), size=len(string), kind='"B220 MOD" string removed')]


# The native 1bpp glyph drawing (0x4cc9c4) has two equal pixel loops (r6 pixel index,
# r4 colour, r5 layer buffer): a bit test, then x/y, clipping and one STRH of the colour.
# (bit test start, its skip target, pixel store start); bit test 18 bytes, store 20 bytes.
GLYPH_LOOPS = ((0x4ccb66, 0x4ccbc8, 0x4ccbb4), (0x4ccbd6, 0x4ccc20, 0x4ccc0c))
GLYPH_BIT_TEST = '992508f05c0807720f52218040d14008d0'   # ...; ANDS; BEQ skip
GLYPH_STORE = 'ab0020205e189918434821245e5918400040522c'
GLYPH_ALPHA_SLOT = 0x1c    # caller stack word unused on this path: the pixel's alpha 0..15
BL_LOW = 0x4ccb66-0x3ff000


def glyph_helpers(base, table):
    """alpha: r6 pixel index of the glyph at [sp+0x94] -> r0 = alpha 0..15 (also in the
    alpha slot): its nibble in the alpha copy of the set, the 1bpp bit for other glyphs.
    store: blends r4 (RGB565) into the pixel at the loop's x/y with that alpha."""
    from .thumb_asm import Thumb
    code = Thumb(base)
    code.label('alpha')
    code.push(4, 'lr')                       # caller sp = sp+8
    code.ldr_sp(1, 0x94+8)
    code.ldr_lit(4, table)
    code.label('set')
    code.ldr_imm(2, 4, 0)
    code.cmp(2, 0)
    code.b('mono', 'eq')
    code.alu('cmp', 1, 2)
    code.b('next', 'lo')
    code.ldr_imm(3, 4, 4)
    code.alu('cmp', 1, 3)
    code.b('next', 'hs')
    code.sub3(1, 1, 2)                       # alpha glyph = alpha base + 4*(glyph - 1bpp base)
    code.lsls(1, 1, 2)
    code.ldr_imm(2, 4, 8)
    code.add3(1, 1, 2)
    code.lsrs(2, 6, 1)
    code.ldrb_reg(0, 1, 2)
    code.lsls(3, 6, 31)
    code.b('high', 'eq')
    code.lsls(0, 0, 28)
    code.lsrs(0, 0, 28)
    code.b('found')
    code.label('high')
    code.lsrs(0, 0, 4)
    code.label('found')
    code.str_sp(0, GLYPH_ALPHA_SLOT+8)
    code.pop(4, 'pc')
    code.label('next')
    code.adds(4, 12)
    code.b('set')
    code.label('mono')                       # the original bit test, 1 -> 15
    code.lsrs(2, 6, 3)
    code.ldrb_reg(0, 1, 2)
    code.lsls(2, 6, 29)
    code.lsrs(2, 2, 29)
    code.alu('lsls', 0, 2)
    code.lsls(0, 0, 24)
    code.lsrs(0, 0, 31)
    code.lsls(3, 0, 4)
    code.sub3(0, 3, 0)
    code.b('found')

    code.label('store')
    code.push(4, 5, 6, 7, 'lr')              # caller sp = sp+20
    code.add_sp(3, 20)
    code.movs(0, 0x20)
    code.ldrsh_reg(0, 3, 0)                  # y
    code.ldr_imm(1, 3, 0x60)                 # layer width
    code.alu('muls', 0, 1)
    code.movs(1, 0x24)
    code.ldrsh_reg(1, 3, 1)                  # x
    code.add3(0, 0, 1)
    code.lsls(0, 0, 1)
    code.add3(5, 5, 0)
    code.lsls(4, 4, 16)
    code.lsrs(4, 4, 16)
    code.ldr_imm(2, 3, GLYPH_ALPHA_SLOT)
    code.cmp(2, 15)
    code.b('solid', 'hs')
    code.ldrh_imm(1, 5, 0)
    code.ldr_lit(7, 0x07e0f81f)              # RGB565 spread: G in the high half, R and B low
    code.lsls(0, 4, 16)
    code.alu('orrs', 0, 4)
    code.alu('ands', 0, 7)
    code.lsls(6, 1, 16)
    code.alu('orrs', 1, 6)
    code.alu('ands', 1, 7)
    code.lsls(6, 2, 1)                       # alpha 0..15 -> 0..31
    code.lsrs(2, 2, 3)
    code.add3(2, 6, 2)
    code.movs(6, 32)
    code.sub3(6, 6, 2)
    code.alu('muls', 0, 2)
    code.alu('muls', 1, 6)
    code.add3(0, 0, 1)
    code.lsrs(0, 0, 5)
    code.alu('ands', 0, 7)
    code.lsrs(1, 0, 16)
    code.alu('orrs', 0, 1)
    code.strh_imm(0, 5, 0)
    code.pop(4, 5, 6, 7, 'pc')
    code.label('solid')
    code.strh_imm(4, 5, 0)
    code.pop(4, 5, 6, 7, 'pc')
    return code


def antialias_fonts(image, output, free):
    """Grey-level copies of the four font sets (tools.font_alpha) go to freed ROM;
    the native glyph loops take each pixel's alpha from them and blend."""
    from .font_alpha import alpha_sets, heights
    from .thumb_asm import bl_bytes
    for test, skip, store in GLYPH_LOOPS:
        if (image[test:test+17].hex() != GLYPH_BIT_TEST or image[test+16:test+18] != b'\xd0'+bytes([(skip-(test+20)) >> 1 & 0xff])
                or image[store:store+20].hex() != GLYPH_STORE):
            raise ValueError(f'Unexpected glyph drawing loop at {test:#x}')
    changes, table, moved = [], b'', []
    stock = heights(image) == {16: 16, 14: 14}     # stock bitmap font: no outline, Scale2x edges
    for fontset, data, grey, wider in alpha_sets(image, smooth_bitmaps=stock):
        at = take_free(free, len(data), 0)
        output[at:at+len(data)] = data
        table += struct.pack('>III', fontset.bitmap, fontset.end, at)
        changes.append(dict(start=hex(at), size=len(data), kind=f'font {fontset.name}: 4bpp alpha ({grey} grey glyphs)'))
        moved += [(fontset, *glyph) for glyph in wider]
    if moved:
        # Glyphs squeezed into their slots get their own width: 1bpp data in freed ROM
        # (offset = new place - set base, the firmware adds it modulo 2^32), alpha 4x after it.
        bits_size = sum(len(g[3]) for g in moved)
        bits_at = take_free(free, bits_size, 0)
        alpha_at = take_free(free, 4*bits_size, 0)
        place = bits_at
        for fontset, index, width, bits, alpha in moved:
            output[place:place+len(bits)] = bits
            output[alpha_at+4*(place-bits_at):alpha_at+4*(place-bits_at)+len(alpha)] = alpha
            output[fontset.widths+index] = width
            struct.pack_into('>I', output, fontset.offsets+4*index, (place-fontset.bitmap) & 0xffffffff)
            changes += [dict(start=hex(fontset.widths+index), size=1, kind=f'font {fontset.name}: glyph {index} own width'),
                        dict(start=hex(fontset.offsets+4*index), size=4, kind=f'font {fontset.name}: glyph {index} moved')]
            place += len(bits)
        table += struct.pack('>III', bits_at, bits_at+bits_size, alpha_at)
        changes += [dict(start=hex(bits_at), size=bits_size, kind=f'font: {len(moved)} glyphs at their own width (1bpp)'),
                    dict(start=hex(alpha_at), size=4*bits_size, kind='font: their 4bpp alpha')]
    table += bytes(4)
    at = take_free(free, len(table), 0)
    output[at:at+len(table)] = table
    changes.append(dict(start=hex(at), size=len(table), kind='font alpha sets: 1bpp range -> alpha copy'))
    size = len(glyph_helpers(0, 0).assemble())
    base = take_free(free, size, BL_LOW)
    code = glyph_helpers(base, at)
    data = code.assemble()
    output[base:base+size] = data
    changes.append(dict(start=hex(base), size=size, kind='font antialiasing: alpha and blend helpers'))
    nop = b'\x46\xc0'
    for test, skip, store in GLYPH_LOOPS:
        patch = bl_bytes(test, code.addresses['alpha'])+bytes.fromhex('2800')
        patch += struct.pack('>H', 0xd000 | (skip-(test+10)) >> 1 & 0xff)
        output[test:test+18] = patch+nop*((18-len(patch))//2)
        output[store:store+20] = bl_bytes(store, code.addresses['store'])+nop*8
        changes += [dict(start=hex(test), size=18, kind='glyph loop: pixel alpha instead of the bit'),
                    dict(start=hex(store), size=20, kind='glyph loop: blended pixel')]
    return changes


# Resource animations of the main module: header +0x0c the table (records offset, data
# offsets offset), +0x10 their count; a record is width, height (16 bit), frames, size.
WAIT_ANIMATION = 2          # the 30x30 wheel of the "Ожидание" window (Bluetooth on, ...)
WAIT_DOTS = (5, 13, 21)     # three 4x4 dots, as on the power-on screen, in green
WAIT_DOTS_Y = 13
WAIT_GREEN = (3, 254, 0)    # the colour of the selection frames
# The animation blit skips pure black (0x0000): a near-black backdrop (RGB565 0x0020) erases
# the dots of the previous frame. The original wheel redraws every petal in each frame.
WAIT_BACK = (0, 4, 0)


def wait_dots(count):
    picture = Image.new('RGBA', (30, 30), WAIT_BACK+(255,))
    draw = ImageDraw.Draw(picture)
    for x in WAIT_DOTS[:count]:
        draw.rectangle((x, WAIT_DOTS_Y, x+3, WAIT_DOTS_Y+3), fill=WAIT_GREEN+(255,))
    return picture


def wait_animation(image, output, free):
    """The waiting wheel becomes three green dots that light up one by one (DOT_STATES)
    on a near-black backdrop (WAIT_BACK). Same place, its tail is freed."""
    from .image_codec import decode_mv, encode_mv
    table = MAIN_MODULE+struct.unpack_from('>I', image, MAIN_MODULE+0x0c)[0]
    count, = struct.unpack_from('>I', image, MAIN_MODULE+0x10)
    records, offsets = struct.unpack_from('>II', image, table)
    record = MAIN_MODULE+records+12*WAIT_ANIMATION
    width, height, frames, size = struct.unpack_from('>HHII', image, record)
    at = MAIN_MODULE+struct.unpack_from('>I', image, MAIN_MODULE+offsets+4*WAIT_ANIMATION)[0]
    if count != 3 or (width, height, frames) != (30, 30, 8) or len(decode_mv(image, at)) != 8:
        raise ValueError('Unexpected waiting animation')
    data = encode_mv([wait_dots(n) for n in DOT_STATES], image[at:at+0x42])
    check = decode_mv(data)
    first = (WAIT_DOTS[0]+1, WAIT_DOTS_Y+1)
    if len(data) > size or len(check) != len(DOT_STATES) or check[0].getpixel(first)[1] > 100 or check[1].getpixel(first)[1] < 200:
        raise ValueError('Waiting animation does not fit or round-trip')
    output[at:at+size] = data+b'\xff'*(size-len(data))
    struct.pack_into('>I', output, record+8, len(data))
    tail = (at+len(data)+3) & ~3
    if at+size-tail >= 16:
        free.append(dict(start=hex(tail), end=hex(at+size), size=at+size-tail, origin='waiting animation tail'))
    return [dict(start=hex(at), size=size, kind=f'waiting animation: {len(DOT_STATES)} frames of green dots ({len(data)} bytes)'),
            dict(start=hex(record+8), size=4, kind='waiting animation: size')]


# The "Опции" pop-up: its border colour is a literal of two drawing routines, its
# selected row frame main/692 an 8-bit palette MB (palette B, G, R, 0 at 0x36).
OPTIONS_BORDER_LITERALS = (0x557464, 0x5774d4)
OPTIONS_BORDER = (0xdd67, 0x37a6)      # gold (222, 174, 57) -> green (54, 245, 54)
OPTIONS_FRAME = 692


def green_hue(r, g, b):
    """The gold -> green shift of the recoloured frames (hue 1/3, a little brighter)."""
    import colorsys
    h, s, v = colorsys.rgb_to_hsv(r/255, g/255, b/255)
    if s > 0.25 and 0.02 < h < 0.2:
        r, g, b = (round(c*255) for c in colorsys.hsv_to_rgb(1/3, min(1, s*1.05), min(1, v*1.1)))
    return r, g, b


def green_options(image, output):
    from .extract_images import catalog
    changes = []
    old, new = OPTIONS_BORDER
    for address in OPTIONS_BORDER_LITERALS:
        if struct.unpack_from('>I', image, address)[0] != old:
            raise ValueError(f'Unexpected options border colour at {address:#x}')
        struct.pack_into('>I', output, address, new)
        changes.append(dict(start=hex(address), size=4, kind='options pop-up border: green'))
    entry = next(e for e in catalog(image) if e['module'] == 'main' and e['index'] == OPTIONS_FRAME)
    at = int(entry['address'], 16)
    bpp, = struct.unpack_from('>H', image, at+28)
    colours, = struct.unpack_from('>I', image, at+46)
    if image[at:at+2] != b'MB' or bpp != 8 or not 0 < colours <= 256:
        raise ValueError('Unexpected options row frame')
    palette = at+0x36
    for k in range(colours):
        b, g, r = image[palette+4*k:palette+4*k+3]
        output[palette+4*k:palette+4*k+3] = bytes(reversed(green_hue(r, g, b)))
    changes.append(dict(start=hex(palette), size=4*colours, kind=f'options row frame main/{OPTIONS_FRAME}: green palette'))
    return changes


# Status strip: titles and client areas move 18 px down; every title paint ends by
# clearing rows 0-17 and painting the idle window's status bar there.
STRIP = 18
TITLE_RECT = 0x3bbb64                    # theme: title (0, 0, 175, 21), 16-bit
TITLE_ICONS = ((0x3bbb6c, (3, 3, 22, 22)), (0x3bbb74, (153, 3, 172, 22)))
TITLE_PAGE = (137, 10, 174, 19)           # theme: page number at the right of the title
THEME_REGION = (0x3b6000, 0x3e0000)
TITLE_BACKGROUND_CALL = 0x5b7df4          # the title paint's only call of its background
TITLE_BACKGROUND = 0x5b8346
STRIP_VENEERS = (0x4220a4, 0x422880)      # the freed "B220 MOD" wrapper and its string, in BL reach
IDLE_WINDOW = 1
STATUS_BAR_OF = 0x5b64f0                  # window id -> its status bar control (0: none)
STATUS_BAR_PAINT = 0x5b6c40               # control -> painted on the main layer
MEMCLR = 0x6a17a4                         # (pointer, bytes)
MAIN_LAYER = 0x4280200                    # 176 x 220 RGB565 main LCD buffer
STORE_UPDATE_RECT = 0x1d081e              # MMITHEME_StoreUpdateRect(lcd, (left, top), (right, bottom))
UPDATE_RECT = 0x1d08c6                    # MMITHEME_UpdateRect(): stored rectangles to the display
STATUS_UPDATE_CHECK = 0x4cc788            # status items changed: bl "focused window has a status bar"
HAS_STATUS_BAR = 0x4d79b6
FOCUS_WINDOW = 0x4d7cf4
TITLE_OF = 0x5b7ee6                       # (window, control id) -> title control or 0
TITLE_CONTROL = 0xa8
STATUS_UPDATE = 0x4cc780                  # repaint the focused window's status bar
MINUTE_EMPTY_CALL = 0x4a38f6              # MAIN_HandleSysMsg, MISC_MSG_RTC_MIN: bl to an empty function
EMPTY_FUNCTION = 0x4a708c                 # bx lr
IS_FOCUS_WINDOW = 0x4d6ff8                # MMK_IsFocusWin(window id or handle)
WINDOW_HANDLE = 0x4d6952                  # window id or handle -> handle
MAIN_MENU_WINDOW = 2                      # grid or list main menu (its title is not control 0xa8)
ANIM_PAINT_CHECK = 0x5b680c               # status bar paint: restart the frame timer if focused
ANIM_TIMER_CHECK = 0x5b69c6               # status bar timer step (next frames drawn): the same
ANIM_TIMER_CALL = 0x5b6b66                # status bar HandleMsg, MSG_TIMER: bl the timer step
ANIM_TIMER_STEP = 0x5b6822                # (control, timer id): 0 if not its timer
ANIM_TIMER_STOP = 0x5b6526                # StopStatusBarTimer(control)
ANIM_TIMER_ID = 0x24                      # control: byte, its frame timer (0: none)
CONTROL_WINDOW = 0x4d734c                 # control handle (control +0xc) -> its window
GET_SYS_TIME = 0x17e88a                   # TM_GetSysTime(&(seconds, minutes, hours))
TEXT = 0x4cf432                           # (lcd, (x0, y0), (x1, y1), utf16, length, 0, colour, font, align, 0)
CLOCK_FONT = 3                            # small antialiased (0/1 tiny pixel, 4 a bit larger, 6 the list font)
CLOCK_ALIGN = 8                           # centred (1 right, 3 left)
CLOCK_LEFT, CLOCK_RIGHT = 0, 175          # the whole width: exactly centred, clear of the icons
CLOCK_TOP = 1                             # the text box rows 1-18 (one pixel lower than the strip)
MENU_TITLE_CALL = 0x5a6824                # the main menu paint: grid (0x5a6f3c), then this title call
MENU_TITLE = 0x5a663a
MENU_TITLE_TEXT = 0x70d4d0                # main menu: title text rectangle (after its title area)
GRID_TITLE = 0x70d3c4                     # main menu grid layout (0x70d3bc) +8: title (10, 6, 165, 32)
GRID_CELLS = 0x70d3dc                     # +0x20: nine icon cells, columns 7/65/123, rows 37/91/145
GRID_LEFT, GRID_TOP, GRID_STEP_X, GRID_STEP_Y = 14, 48, 52, 48


DRY = 0x7fff0000                          # placeholder address for dry runs (no literal clashes)


def place(output, at, data, size):
    """Writes data of exactly size bytes: a slice of another length would shift the image."""
    if len(data) != size:
        raise ValueError(f'Code at {at:#x}: {len(data)} bytes instead of {size}')
    output[at:at+size] = data


def shift_rect16(image, output, at, old, changes, kind):
    if struct.unpack_from('>4H', image, at) != old:
        raise ValueError(f'Unexpected rectangle at {at:#x}')
    x0, y0, x1, y1 = old
    struct.pack_into('>4H', output, at, x0, y0+STRIP, x1, y1+STRIP)
    changes.append(dict(start=hex(at), size=8, kind=kind))


def anim_gate(Thumb, base, main_lcd, clock, repaint):
    """Replaces MMK_IsFocusWin(r0 = the status bar's window) in the status bar's timer
    checks: also true for the idle bar shown in the strip (the focused window has no status
    bar of its own and has a title, or is the main menu). The timer step variant repaints and sends the strip
    (its paint restarts the timer) and returns 0, so the step does not restart it again."""
    code = Thumb(base)
    code.push(4, 'lr')
    code.mov(4, 0)
    code.ldr_lit(3, IS_FOCUS_WINDOW | 1)
    code.bl('via_r3')
    code.cmp(0, 0)
    code.b('out', 'ne')                   # its own window is focused: as before
    code.mov(0, 4)
    code.ldr_lit(3, WINDOW_HANDLE | 1)
    code.bl('via_r3')
    code.mov(4, 0)
    code.movs(0, IDLE_WINDOW)
    code.ldr_lit(3, WINDOW_HANDLE | 1)
    code.bl('via_r3')
    code.alu('cmp', 0, 4)
    code.b('no', 'ne')                    # not the idle bar
    code.ldr_lit(3, FOCUS_WINDOW | 1)
    code.bl('via_r3')
    code.mov(4, 0)
    code.ldr_lit(3, HAS_STATUS_BAR | 1)
    code.bl('via_r3')
    code.cmp(0, 0)
    code.b('no', 'ne')                    # the focused window shows its own bar
    code.mov(0, 4)
    code.movs(1, TITLE_CONTROL)
    code.ldr_lit(3, TITLE_OF | 1)
    code.bl('via_r3')
    code.cmp(0, 0)
    code.b('strip', 'ne')
    code.movs(0, MAIN_MENU_WINDOW)        # the main menu has the strip without a title control
    code.ldr_lit(3, IS_FOCUS_WINDOW | 1)
    code.bl('via_r3')
    code.cmp(0, 0)
    code.b('no', 'eq')                    # no title: no strip
    code.label('strip')
    if not repaint:
        code.movs(0, 1)
        code.b('out')
    else:
        code.ldr_lit(0, MAIN_LAYER)
        code.ldr_lit(1, 176*2*STRIP)
        code.ldr_lit(3, MEMCLR | 1)
        code.bl('via_r3')
        code.movs(0, IDLE_WINDOW)
        code.ldr_lit(3, STATUS_BAR_OF | 1)
        code.bl('via_r3')
        code.cmp(0, 0)
        code.b('clock', 'eq')
        code.ldr_lit(3, STATUS_BAR_PAINT | 1)
        code.bl('via_r3')
        code.label('clock')
        code.ldr_lit(3, clock | 1)
        code.bl('via_r3')
        code.ldr_lit(0, main_lcd)
        code.movs(1, 0)
        code.ldr_lit(2, 175 << 16 | STRIP-1)
        code.ldr_lit(3, STORE_UPDATE_RECT | 1)
        code.bl('via_r3')
        code.ldr_lit(3, UPDATE_RECT | 1)
        code.bl('via_r3')
    code.label('no')
    code.movs(0, 0)
    code.label('out')
    code.pop(4)
    code.pop(3)
    code.label('via_r3')
    code._fixed(0x4718)
    return code


def status_strip(image, output, free):
    from .thumb_asm import Thumb, bl_bytes
    changes = []
    shift_rect16(image, output, TITLE_RECT, (0, 0, 175, 21), changes, 'title 18 px lower')
    for at, rect in TITLE_ICONS:
        shift_rect16(image, output, at, rect, changes, 'title arrow 18 px lower')
    # Other title rectangles (0, 0, 175, 22): theme variants and the main menu's own title.
    packed = struct.pack('>4H', 0, 0, 175, 22)
    at = image.find(packed)
    while at != -1:
        if at % 2 == 0:
            shift_rect16(image, output, at, (0, 0, 175, 22), changes, 'title (variant) 18 px lower')
        at = image.find(packed, at+2)
    shift_rect16(image, output, MENU_TITLE_TEXT, (10, 2, 166, 21), changes, 'main menu (list view) title text 18 px lower')
    # The grid's title (its background and text) between the strip and the first icon row.
    if struct.unpack_from('>4H', image, GRID_TITLE) != (10, 6, 165, 32):
        raise ValueError('Unexpected main menu grid title')
    struct.pack_into('>4H', output, GRID_TITLE, 10, STRIP, 165, 36)
    changes.append(dict(start=hex(GRID_TITLE), size=8, kind='main menu grid title below the strip'))
    # The nine icon cells (44 x 39, 3 x 3) closer together, centred below the title.
    cells = [struct.unpack_from('>4H', image, GRID_CELLS+8*k) for k in range(9)]
    if cells != [(7+58*c, 37+54*r, 51+58*c, 76+54*r) for r in range(3) for c in range(3)]:
        raise ValueError('Unexpected main menu grid cells')
    for k in range(9):
        r, c = divmod(k, 3)
        x, y = GRID_LEFT+GRID_STEP_X*c, GRID_TOP+GRID_STEP_Y*r
        struct.pack_into('>4H', output, GRID_CELLS+8*k, x, y, x+44, y+39)
    changes.append(dict(start=hex(GRID_CELLS), size=72, kind='main menu grid icons closer together'))
    page = image.find(struct.pack('>4H', *TITLE_PAGE), *THEME_REGION)
    if page < 0:
        raise ValueError('Title page rectangle not found')
    shift_rect16(image, output, page, TITLE_PAGE, changes, 'title page number 18 px lower')
    # Theme client rectangles (16-bit) and window table rectangles (a creation token
    # 0xf0xx, then four 32-bit words) that start below a title move down; bottoms stay.
    theme = 0
    for old in ((0, 22, 175, 195), (0, 22, 175, 219)):
        packed = struct.pack('>4H', *old)
        at = image.find(packed)
        while at != -1:
            if at % 2 == 0:
                struct.pack_into('>4H', output, at, old[0], old[1]+STRIP, old[2], old[3])
                changes.append(dict(start=hex(at), size=8, kind='theme client area below the strip'))
                theme += 1
            at = image.find(packed, at+2)
    windows = 0
    for at in range(4, len(image)-16, 4):
        if not 0xf000 <= struct.unpack_from('>I', image, at-4)[0] <= 0xf0ff:
            continue
        x0, y0, x1, y1 = struct.unpack_from('>4I', image, at)
        if y0 == 22 and x0 < x1 <= 175 and y0 < y1 <= 219:
            struct.pack_into('>4I', output, at, x0, y0+STRIP, x1, y1 if y1 >= 190 else y1+STRIP)
            changes.append(dict(start=hex(at), size=16, kind='window area below the strip'))
            windows += 1

    def clock_routine(base, main_lcd):
        """Draws the system time "HH:MM" in the middle of the strip (r4-r7 kept)."""
        code = Thumb(base)
        code.push(4, 5, 6, 7, 'lr')
        code._fixed(0xb08a)                   # sub sp, #40
        code.add_sp(0, 24)
        code.ldr_lit(7, GET_SYS_TIME | 1)     # (seconds, minutes, hours) bytes at sp+24
        code.bl('via_r7')
        code.add_sp(6, 28)                    # the UTF-16 text at sp+28
        for value_at, out_at in ((26, 0), (25, 6)):
            code.add_sp(1, 24)
            code._fixed(0x7808 | (value_at-24) << 6)   # ldrb r0, [r1, #n]
            code.mov(4, 0)
            code.movs(1, 205)                 # tens = v*205 >> 11 (v < 180)
            code.alu('muls', 0, 1)
            code.lsrs(0, 0, 11)
            code.lsls(2, 0, 3)
            code.lsls(3, 0, 1)
            code.add3(2, 2, 3)
            code.sub3(1, 4, 2)                # ones = v - 10*tens
            code.adds(0, 48)
            code.strh_imm(0, 6, out_at)
            code.adds(1, 48)
            code.strh_imm(1, 6, out_at+2)
        code.movs(0, 58)                      # ':'
        code.strh_imm(0, 6, 4)
        code.movs(0, 0)
        code.strh_imm(0, 6, 10)
        code.movs(0, 5)
        code.str_sp(0, 0)                     # length
        code.movs(0, 0)
        code.str_sp(0, 4)
        code.ldr_lit(0, 0xffff)
        code.str_sp(0, 8)                     # white
        code.movs(0, CLOCK_FONT)
        code.str_sp(0, 12)
        code.movs(0, CLOCK_ALIGN)
        code.str_sp(0, 16)
        code.movs(0, 0)
        code.str_sp(0, 20)
        code.ldr_lit(0, main_lcd)
        code.ldr_lit(1, CLOCK_LEFT << 16 | CLOCK_TOP)
        code.ldr_lit(2, CLOCK_RIGHT << 16 | CLOCK_TOP+STRIP-1)
        code.mov(3, 6)
        code.ldr_lit(7, TEXT | 1)
        code.bl('via_r7')
        code._fixed(0xb00a)                   # add sp, #40
        code.pop(4, 5, 6, 7)
        code.pop(3)
        code._fixed(0x4718)                   # bx r3
        code.label('via_r7')
        code._fixed(0x4738)                   # bx r7
        return code

    # Sizes come from a dry run with distinct placeholder literals (equal literals share
    # one pool slot, so a dry run with zeros could be shorter than the real code).
    clock_body = len(clock_routine(DRY, DRY+4).assemble())
    clock = take_free(free, clock_body+8, 0)
    place(output, clock, clock_routine(clock, clock+clock_body).assemble()+bytes(8), clock_body+8)
    changes.append(dict(start=hex(clock), size=clock_body+8, kind='status strip: clock "HH:MM"'))

    def helper(base, main_lcd, rows, then):
        # Called instead of a title paint step (r0 = its control): rows 0..rows-1 black,
        # the idle status bar on top, those rows marked for the display (a window opened
        # over the main menu flushes only its own areas), then the replaced call.
        # Freed ROM is far from the firmware routines (beyond BL reach): calls go
        # through r3 (ldr r3, =routine|1; bl via_r3; via_r3: bx r3).
        code = Thumb(base)
        code.push(4, 'lr')
        code.mov(4, 0)
        code.ldr_lit(0, MAIN_LAYER)
        code.ldr_lit(1, 176*2*rows)
        code.ldr_lit(3, MEMCLR | 1)
        code.bl('via_r3')
        code.movs(0, IDLE_WINDOW)
        code.ldr_lit(3, STATUS_BAR_OF | 1)
        code.bl('via_r3')
        code.cmp(0, 0)
        code.b('flush', 'eq')
        code.ldr_lit(3, STATUS_BAR_PAINT | 1)
        code.bl('via_r3')
        code.label('flush')
        code.ldr_lit(3, clock | 1)
        code.bl('via_r3')
        code.ldr_lit(0, main_lcd)             # main LCD, block 0: two zero words
        code.movs(1, 0)                       # left 0, top 0
        code.ldr_lit(2, 175 << 16 | rows-1)   # right 175, bottom
        code.ldr_lit(3, STORE_UPDATE_RECT | 1)
        code.bl('via_r3')
        code.mov(0, 4)
        code.ldr_lit(3, then | 1)
        code.bl('via_r3')
        code.pop(4)
        code.pop(3)
        code.label('via_r3')
        code._fixed(0x4718)                   # bx r3: the return and the call stub
        return code

    # Veneers (ldr r3, =helper|1; bx r3: r3 is free at every hooked call) sit in freed
    # ROM in BL reach of the calls: the "B220 MOD" wrapper and its string. Helpers anywhere.
    slots = []
    for at in STRIP_VENEERS:
        region = next((r for r in free if int(r['start'], 16) <= at < int(r['end'], 16)), None)
        if region is None:
            raise ValueError(f'The status strip veneer slot {at:#x} is not free')
        end = int(region['end'], 16)
        slots += [s for s in range((at+3) & ~3, end-7, 8) if output[s:s+8] == b'\xff'*8]
        free.remove(region)

    def route(call, base):
        if not slots:
            raise ValueError('No room for another status strip veneer')
        at = slots.pop(0)
        veneer = Thumb(at)
        veneer.ldr_lit(3, base | 1)
        veneer._fixed(0x4718)
        place(output, at, veneer.assemble(), 8)
        output[call:call+4] = bl_bytes(call, at)
        return at

    hooks = ((TITLE_BACKGROUND_CALL, TITLE_BACKGROUND, STRIP+22, 'window title (rows 0-39 cleared)'),
             (MENU_TITLE_CALL, MENU_TITLE, STRIP, 'main menu title (rows 0-17 cleared)'))
    for call, target, rows, what in hooks:
        if image[call:call+4] != bl_bytes(call, target):
            raise ValueError(f'Unexpected call at {call:#x}')
        body = len(helper(DRY, DRY+4, rows, target).assemble())
        size = body+8                         # + the main LCD description (two zero words)
        base = take_free(free, size, 0)
        code = helper(base, base+body, rows, target)
        place(output, base, code.assemble()+bytes(8), size)
        veneer_at = route(call, base)
        changes += [dict(start=hex(base), size=size, kind=f'status strip: {what}'),
                    dict(start=hex(veneer_at), size=8, kind='status strip: veneer'),
                    dict(start=hex(call), size=4, kind=f'{what}: call through the status strip')]
    # A status item changed (signal, battery, ...): the firmware repaints the status bar
    # of the focused window if it has one. A window with a title (or the main menu,
    # whose title is not control 0xa8) has the strip instead:
    # it is repainted and sent to the display at once. Other windows (applications) stay.
    if image[STATUS_UPDATE_CHECK:STATUS_UPDATE_CHECK+4] != bl_bytes(STATUS_UPDATE_CHECK, HAS_STATUS_BAR):
        raise ValueError('Unexpected status update')

    def updater(base, main_lcd):
        code = Thumb(base)
        code.push(4, 'lr')
        code.ldr_lit(3, HAS_STATUS_BAR | 1)
        code.bl('via_r3')
        code.cmp(0, 0)
        code.b('out', 'ne')                   # the window's own status bar: as before
        code.ldr_lit(3, FOCUS_WINDOW | 1)
        code.bl('via_r3')
        code.movs(1, TITLE_CONTROL)
        code.ldr_lit(3, TITLE_OF | 1)
        code.bl('via_r3')
        code.cmp(0, 0)
        code.b('strip', 'ne')
        code.movs(0, MAIN_MENU_WINDOW)
        code.ldr_lit(3, IS_FOCUS_WINDOW | 1)
        code.bl('via_r3')
        code.cmp(0, 0)
        code.b('none', 'eq')
        code.label('strip')
        code.ldr_lit(0, MAIN_LAYER)
        code.ldr_lit(1, 176*2*STRIP)
        code.ldr_lit(3, MEMCLR | 1)
        code.bl('via_r3')
        code.movs(0, IDLE_WINDOW)
        code.ldr_lit(3, STATUS_BAR_OF | 1)
        code.bl('via_r3')
        code.cmp(0, 0)
        code.b('flush', 'eq')
        code.ldr_lit(3, STATUS_BAR_PAINT | 1)
        code.bl('via_r3')
        code.label('flush')
        code.ldr_lit(3, clock | 1)
        code.bl('via_r3')
        code.ldr_lit(0, main_lcd)
        code.movs(1, 0)
        code.ldr_lit(2, 175 << 16 | STRIP-1)
        code.ldr_lit(3, STORE_UPDATE_RECT | 1)
        code.bl('via_r3')
        code.ldr_lit(3, UPDATE_RECT | 1)      # to the display now (no window paint follows)
        code.bl('via_r3')
        code.label('none')
        code.movs(0, 0)                       # "no status bar": the caller paints nothing more
        code.label('out')
        code.pop(4)
        code.pop(3)
        code.label('via_r3')
        code._fixed(0x4718)
        return code
    body = len(updater(DRY, DRY+4).assemble())
    base = take_free(free, body+8, 0)
    code = updater(base, base+body)
    place(output, base, code.assemble()+bytes(8), body+8)
    veneer_at = route(STATUS_UPDATE_CHECK, base)
    changes += [dict(start=hex(base), size=body+8, kind='status strip: repaint on status changes in titled windows'),
                dict(start=hex(veneer_at), size=8, kind='status strip: veneer'),
                dict(start=hex(STATUS_UPDATE_CHECK), size=4, kind='status update: through the status strip')]
    # Animated items (the battery while charging): the status bar keeps its frame timer
    # only while its window has the focus (MMK_IsFocusWin at the end of the paint and of
    # the timer step). The idle bar painted in the strip of a titled window passes too;
    # after a timer step the strip is repainted (black, current frames, clock) and sent.
    for call, repaint, what in ((ANIM_PAINT_CHECK, False, 'paint'), (ANIM_TIMER_CHECK, True, 'timer step')):
        if image[call:call+4] != bl_bytes(call, IS_FOCUS_WINDOW):
            raise ValueError(f'Unexpected status bar focus check at {call:#x}')
        body = len(anim_gate(Thumb, DRY, DRY+4, clock, repaint).assemble())
        base = take_free(free, body+8, 0)
        code = anim_gate(Thumb, base, base+body, clock, repaint)
        place(output, base, code.assemble()+bytes(8), body+8)
        veneer_at = route(call, base)
        changes += [dict(start=hex(base), size=body+8, kind=f'status strip: animation timer kept ({what})'),
                    dict(start=hex(veneer_at), size=8, kind='status strip: veneer'),
                    dict(start=hex(call), size=4, kind=f'status bar {what}: focus check through the status strip')]
        if not repaint:
            paint_gate = base
    # The timer step draws the next frames (with their background) before that check.
    # The idle bar never gets MSG_LOSE_FOCUS when the strip goes away (a window without
    # a title, the recorder, opens over a titled one): its next step would draw the
    # battery over that window. So the step first asks the paint check; when the bar is
    # not on screen the timer stops and nothing is drawn.
    if image[ANIM_TIMER_CALL:ANIM_TIMER_CALL+4] != bl_bytes(ANIM_TIMER_CALL, ANIM_TIMER_STEP):
        raise ValueError('Unexpected status bar timer call')

    def timer_guard(base):
        code = Thumb(base)
        code.push(4, 5, 'lr')
        code.mov(4, 0)                        # the status bar control
        code.mov(5, 1)                        # the timer id
        code.movs(0, ANIM_TIMER_ID)
        code.ldrb_reg(0, 4, 0)
        code.alu('cmp', 0, 5)
        code.b('step', 'ne')                  # another timer: the step ignores it
        code.ldr_imm(0, 4, 0xc)
        code.ldr_lit(3, CONTROL_WINDOW | 1)
        code.bl('via_r3')
        code.ldr_lit(3, paint_gate | 1)
        code.bl('via_r3')
        code.cmp(0, 0)
        code.b('step', 'ne')
        code.mov(0, 4)
        code.ldr_lit(3, ANIM_TIMER_STOP | 1)
        code.bl('via_r3')
        code.movs(0, 1)                       # handled
        code.b('out')
        code.label('step')
        code.mov(0, 4)
        code.mov(1, 5)
        code.ldr_lit(3, ANIM_TIMER_STEP | 1)
        code.bl('via_r3')
        code.label('out')
        code.pop(4, 5)
        code.pop(3)
        code.label('via_r3')
        code._fixed(0x4718)
        return code
    body = len(timer_guard(DRY).assemble())
    base = take_free(free, body, 0)
    place(output, base, timer_guard(base).assemble(), body)
    veneer_at = route(ANIM_TIMER_CALL, base)
    changes += [dict(start=hex(base), size=body, kind='status strip: animation timer stopped while the strip is not shown'),
                dict(start=hex(veneer_at), size=8, kind='status strip: veneer'),
                dict(start=hex(ANIM_TIMER_CALL), size=4, kind='status bar timer: through the status strip guard')]
    # Every minute (MISC_MSG_RTC_MIN) the clock follows: the handler's call of an empty
    # function becomes a status update (the strip of a titled window, with the clock).
    if image[MINUTE_EMPTY_CALL:MINUTE_EMPTY_CALL+4] != bl_bytes(MINUTE_EMPTY_CALL, EMPTY_FUNCTION) \
            or image[EMPTY_FUNCTION:EMPTY_FUNCTION+2] != b'\x47\x70':
        raise ValueError('Unexpected minute handler')
    output[MINUTE_EMPTY_CALL:MINUTE_EMPTY_CALL+4] = bl_bytes(MINUTE_EMPTY_CALL, STATUS_UPDATE)
    changes.append(dict(start=hex(MINUTE_EMPTY_CALL), size=4, kind='every minute: status update (the strip clock)'))
    changes.append(dict(start=hex(STRIP_VENEERS[0]), size=0, kind=f'status strip: {theme} theme and {windows} window rectangles shifted'))
    return changes


# Calendar app (month view, drawn by 0x5478ce; not the guicalendar.c control): the
# month line "11 - 2026" is centred (font 3, align 8) in a rectangle made of the left
# and right month areas of the layout table 0x6db31c: x0 of +0x2c, x1 of +0x3c, their
# y 27..55 (the other mode: +0x34 and +0x44, y 27..49). Its glyphs fell on rows 37..45,
# and the title paint clears rows 0..39 under the status strip. The four areas move
# down; the weekdays (rows 54..73) and the dates below keep their places.
CALENDAR_LAYOUT = 0x6db31c
CALENDAR_MONTH_AREAS = ((0x2c, (27, 27, 77, 55)), (0x34, (29, 27, 76, 49)),
                        (0x3c, (122, 27, 150, 55)), (0x44, (124, 27, 149, 49)))
CALENDAR_MONTH_DOWN = 4                   # glyphs on rows 42..49: 9 free rows above and below


def calendar_month_line(image, output):
    changes = []
    for offset, (x0, y0, x1, y1) in CALENDAR_MONTH_AREAS:
        at = CALENDAR_LAYOUT+offset
        if struct.unpack_from('>4H', image, at) != (x0, y0, x1, y1):
            raise ValueError(f'Unexpected calendar month area at {at:#x}')
        struct.pack_into('>4H', output, at, x0, y0+CALENDAR_MONTH_DOWN, x1, y1+CALENDAR_MONTH_DOWN)
        changes.append(dict(start=hex(at), size=8, kind=f'calendar: month area {CALENDAR_MONTH_DOWN} px lower'))
    return changes


# Calculator: the window draws its face (tools/0, 176 x 174: input box rows 0..38, then
# C / joystick / Del) from row 22 and its texts at fixed rows; none of it moved with the
# status strip, so the title (rows 18..39) covered the input box and the numbers. The new
# face (icons/tools/000.png: no digit keys) leaves room below, so the whole calculator
# moves CALC_DOWN rows down: the face position, the white number area of the layout
# table 0x70b2a4 (four equal entries) and the top/bottom of every text rectangle.
CALC_DOWN = 18
CALC_AREAS = tuple(0x70b2a8+8*k for k in range(4))
CALC_AREA = (7, 25, 168, 60)
CALC_ROWS = ((0x60c394, 0, 22, 'face top'),                     # movs r0, #22 -> strh y of the face
             (0x60afc8, 1, 25, 'number top'), (0x60afd6, 0, 25, 'number top'),
             (0x60afd0, 1, 50, 'number bottom'),
             (0x60b07a, 1, 37, 'operation sign top'), (0x60b084, 7, 49, 'operation sign bottom'),
             (0x60b118, 1, 37, 'previous number top'),
             (0x60b120, 7, 49, 'previous number bottom, second line top'),
             (0x60b1d2, 1, 61, 'second line sign bottom'), (0x60b25e, 1, 61, 'second line number bottom'),
             (0x60b5ac, 1, 44, 'memory mark top'))


# Tabbed windows (message boxes): their title stays on rows 0..21, without the strip,
# but the page number "0/0" is drawn (0x1d0a9c, over the black picture 0x400002ab) in
# the theme page rectangle, which the strip moved to rows 28..37; for tabbed windows
# the code lifts it 7 rows (0x1d0a18, 0x1d0a1e: subs r0, #7), so it covered the tabs.
# Lifting it 7 + STRIP rows puts it back at rows 3..12. Other windows do not call it.
TAB_PAGE_LIFT = (0x1d0a18, 0x1d0a1e)


def tab_page_number(image, output):
    changes = []
    for at in TAB_PAGE_LIFT:
        if struct.unpack_from('>H', image, at)[0] != 0x3807:       # subs r0, #7
            raise ValueError(f'Unexpected page number code at {at:#x}')
        struct.pack_into('>H', output, at, 0x3800 | 7+STRIP)
        changes.append(dict(start=hex(at), size=2, kind='tabbed windows: page number back in their title'))
    return changes


# Voice recorder: the time "00:00:00" is eight 10 x 18 pictures (module 0x13, digits and
# colon) placed by the point table 0x6e1498: x 53 + 16 k, y 75. The last one ends on
# column 174, against the screen edge. A step of 14 from x 60 ends on column 167, under
# the "Ready" text; the time area (53, 75)-(175, 100) that is cleared still covers it.
RECORDER_DIGITS = 0x6e1498
RECORDER_DIGITS_OLD = [(53+16*k, 75) for k in range(8)]
RECORDER_DIGITS_NEW = [(60+14*k, 75) for k in range(8)]


# Its heading "Диктофон" is the first label (0xf015) of the window description 0x6e13c4:
# (10, 0)-(100, 15), glyphs on rows 2..14, 3 rows above the volume "3" on the right.
RECORDER_HEADING = 0x6e13d0
RECORDER_HEADING_OLD, RECORDER_HEADING_DOWN = (10, 0, 100, 15), 3
# The volume (0x576c3c): its area (148, 0)-(175, 22) is cleared, the speaker drawn at
# (148, 3) and the number at x 148+15 = 163 up to the edge (175): 13 px. "10" in the main
# font (7 px digits) is 14 px wide, does not fit and is drawn as a dot. The left x is
# one instruction (movs r1, #148): 4 px further left the number has 17 px.
RECORDER_VOLUME_X = 0x576c58
RECORDER_VOLUME_OLD, RECORDER_VOLUME_LEFT = 148, 4
# The players draw their volume the same way, the speaker and the cleared area from
# their layout tables (x 150), the number at a fixed x 163 (movs r0, #163). The tables
# are read elsewhere too, so only the number moves: the speaker with its waves covers
# x 151..160, digits start with one blank column, "10" needs 14 px. From x 161: 15 px.
PLAYER_VOLUME_X = ((0x5ae30a, 'audio player'), (0x1bc528, 'video player'))
PLAYER_VOLUME_OLD, PLAYER_VOLUME_LEFT = 163, 2
# The symbol picker ("Выбрать символ", from the editor's *): its grid area is built in
# code (0x1e2580) as (2, 22)-(172, 195); painting, the selection and the keys all take it
# from there. The top row (cells 23..49) lay under the title (18..39). The top is one
# instruction (movs r2, #22): 18 px lower, the grid starts under the title and its four
# rows (32 px apart) end at 168.
SYMBOL_GRID_TOP = 0x1e25a8
SYMBOL_GRID_OLD, SYMBOL_GRID_DOWN = 22, 18
# Gallery -> Options -> "Настр. слайд-шоу" (window 0x1c0007, description 0x6e10a0): two
# labels (0xf015) and two drop-down lists (0xf018) with their own rectangles, the first
# label at 30..60. The strip shift took only areas starting at row 22, so the form's
# black background covered the lower half of the title (18..39). All four 12 px lower:
# the first label starts at 42, the last list ends at 167, above the soft keys.
SLIDESHOW_RECTS = ((0x6e10c0, (10, 30, 165, 60), 'label "Эффекты"'),
                   (0x6e10e0, (40, 65, 155, 90), 'effect list'),
                   (0x6e10fc, (10, 95, 165, 125), 'label "Время задержки"'),
                   (0x6e111c, (40, 130, 155, 155), 'delay list'))
SLIDESHOW_DOWN = 12


def recorder_time(image, output):
    if [struct.unpack_from('>2H', image, RECORDER_DIGITS+4*k) for k in range(8)] != RECORDER_DIGITS_OLD:
        raise ValueError('Unexpected recorder digit positions')
    for k, (x, y) in enumerate(RECORDER_DIGITS_NEW):
        struct.pack_into('>2H', output, RECORDER_DIGITS+4*k, x, y)
    if struct.unpack_from('>4I', image, RECORDER_HEADING) != RECORDER_HEADING_OLD:
        raise ValueError('Unexpected recorder heading')
    x0, y0, x1, y1 = RECORDER_HEADING_OLD
    struct.pack_into('>4I', output, RECORDER_HEADING, x0, y0+RECORDER_HEADING_DOWN, x1, y1+RECORDER_HEADING_DOWN)
    if struct.unpack_from('>H', image, RECORDER_VOLUME_X)[0] != 0x2100 | RECORDER_VOLUME_OLD:   # movs r1, #148
        raise ValueError('Unexpected recorder volume position')
    struct.pack_into('>H', output, RECORDER_VOLUME_X, 0x2100 | RECORDER_VOLUME_OLD-RECORDER_VOLUME_LEFT)
    return [dict(start=hex(RECORDER_DIGITS), size=32, kind='recorder: time digits closer, away from the edge'),
            dict(start=hex(RECORDER_HEADING), size=16, kind=f'recorder: heading {RECORDER_HEADING_DOWN} px lower'),
            dict(start=hex(RECORDER_VOLUME_X), size=2, kind=f'recorder: volume {RECORDER_VOLUME_LEFT} px left ("10" fits)')] + [
        player_volume(image, output, at, what) for at, what in PLAYER_VOLUME_X]


def player_volume(image, output, at, what):
    if struct.unpack_from('>H', image, at)[0] != 0x2000 | PLAYER_VOLUME_OLD:      # movs r0, #163
        raise ValueError(f'Unexpected {what} volume position')
    struct.pack_into('>H', output, at, 0x2000 | PLAYER_VOLUME_OLD-PLAYER_VOLUME_LEFT)
    return dict(start=hex(at), size=2, kind=f'{what}: volume number {PLAYER_VOLUME_LEFT} px left ("10" fits)')


def symbol_grid(image, output):
    if struct.unpack_from('>H', image, SYMBOL_GRID_TOP)[0] != 0x2200 | SYMBOL_GRID_OLD:      # movs r2, #22
        raise ValueError('Unexpected symbol grid top')
    struct.pack_into('>H', output, SYMBOL_GRID_TOP, 0x2200 | SYMBOL_GRID_OLD+SYMBOL_GRID_DOWN)
    return [dict(start=hex(SYMBOL_GRID_TOP), size=2, kind=f'symbol picker: grid {SYMBOL_GRID_DOWN} px lower')]


def slideshow_settings(image, output):
    changes = []
    for at, old, what in SLIDESHOW_RECTS:
        if struct.unpack_from('>4I', image, at) != old:
            raise ValueError(f'Unexpected slideshow settings rectangle at {at:#x}')
        x0, y0, x1, y1 = old
        struct.pack_into('>4I', output, at, x0, y0+SLIDESHOW_DOWN, x1, y1+SLIDESHOW_DOWN)
        changes.append(dict(start=hex(at), size=16, kind=f'slideshow settings: {what} {SLIDESHOW_DOWN} px lower'))
    return changes


def calculator_layout(image, output):
    changes = []
    x0, y0, x1, y1 = CALC_AREA
    for at in CALC_AREAS:
        if struct.unpack_from('>4H', image, at) != CALC_AREA:
            raise ValueError(f'Unexpected calculator area at {at:#x}')
        struct.pack_into('>4H', output, at, x0, y0+CALC_DOWN, x1, y1+CALC_DOWN)
        changes.append(dict(start=hex(at), size=8, kind=f'calculator: number area {CALC_DOWN} px lower'))
    for at, register, row, what in CALC_ROWS:
        if struct.unpack_from('>H', image, at)[0] != 0x2000 | register << 8 | row:   # movs rN, #row
            raise ValueError(f'Unexpected calculator code at {at:#x}')
        struct.pack_into('>H', output, at, 0x2000 | register << 8 | row+CALC_DOWN)
        changes.append(dict(start=hex(at), size=2, kind=f'calculator: {what} {CALC_DOWN} px lower'))
    return changes


def games_out_of_shortcut_list(image, output, free):
    from .thumb_asm import Thumb, bl_bytes
    for address, original in SHORTCUT_LIST_BYTES.items():
        if image[address:address+len(original)//2].hex() != original:
            raise ValueError(f'Unexpected Quick access code at {address:#x}')
    labels_table = struct.unpack_from('>I', image, 0x278934)[0]   # literals of the original loop
    item_style = struct.unpack_from('>I', image, 0x278924)[0]

    def helpers(base):
        code = Thumb(base)
        code.label('append')            # r6 list, r7 style argument: add every function but Games
        code.push(4, 'lr')
        code.movs(4, 0)
        code.label('loop')
        code.cmp(4, GAMES_SHORTCUT)
        code.b('next', 'eq')
        code.ldr_lit(1, labels_table)
        code.lsls(0, 4, 2)
        code.ldr(0, 1, 0)
        code.ldr_lit(1, item_style)
        code.mov(2, 6)
        code.mov(3, 7)
        code.bl(LIST_APPEND)
        code.label('next')
        code.adds(4, 1)
        code.cmp(4, SHORTCUT_LIST_SIZE)
        code.b('loop', 'lo')
        code.pop(4, 'pc')
        code.label('get')               # list position -> function
        code.push('lr')
        code.bl(LIST_POSITION)
        code.cmp(0, GAMES_SHORTCUT)
        code.b('got', 'lo')
        code.adds(0, 1)
        code.label('got')
        code.pop('pc')
        code.label('position')          # function in r4 -> list position, then the replaced instructions
        code.cmp(4, GAMES_SHORTCUT)
        code.b('keep', 'ls')
        code.subs(4, 1)
        code.label('keep')
        code.movs(2, 1)
        code.mov(1, 4)
        code.bx_lr()
        return code
    size = len(helpers(0).assemble())
    base = take_free(free, size, 0)
    code = helpers(base)
    data = code.assemble()
    output[base:base+size] = data
    at = code.addresses
    loop = bl_bytes(SHORTCUT_LIST_LOOP, at['append'])+struct.pack('>H', 0xe000 | (SHORTCUT_LIST_END-(SHORTCUT_LIST_LOOP+8)) >> 1)
    loop += b'\x46\xc0'*((SHORTCUT_LIST_END-SHORTCUT_LIST_LOOP-len(loop))//2)
    output[SHORTCUT_LIST_LOOP:SHORTCUT_LIST_END] = loop
    output[SHORTCUT_LIST_GET:SHORTCUT_LIST_GET+4] = bl_bytes(SHORTCUT_LIST_GET, at['get'])
    output[SHORTCUT_LIST_SET:SHORTCUT_LIST_SET+4] = bl_bytes(SHORTCUT_LIST_SET, at['position'])
    return [dict(start=hex(base), size=size, kind='Quick access without Games: list helpers'),
            dict(start=hex(SHORTCUT_LIST_LOOP), size=SHORTCUT_LIST_END-SHORTCUT_LIST_LOOP, kind='Quick access list: skip Games'),
            dict(start=hex(SHORTCUT_LIST_GET), size=4, kind='Quick access: list position -> function'),
            dict(start=hex(SHORTCUT_LIST_SET), size=4, kind='Quick access: function -> list position')]


def sd_apps_in_main_menu(output):
    """Games leaves Multimedia; SD Apps becomes the ninth main menu item: a menu
    id that opens the SD Apps list, the former Social networks text and grid icons."""
    current = bytes(output)
    if struct.unpack_from('>I', current, SD_APPS_ID_LITERAL)[0] != SD_APPS_MENU_ID:
        raise ValueError('Unexpected menu dispatcher')
    changes, _, _ = remove_item(current, output, (MULTIMEDIA,), GAMES_TEXT, 'Multimedia without Games')
    items, count = group(current, MAIN_MENU[0])
    if count != 8 or any(current[items+count*ITEM_SIZE:items+(count+1)*ITEM_SIZE]):
        raise ValueError('Main menu: expected 8 items and a free ninth slot')
    item = bytearray(current[items:items+ITEM_SIZE])
    struct.pack_into('>I', item, 0, SD_APPS_MENU_ID)
    struct.pack_into('>I', item, 0x14, SOCIAL_TEXT)
    slot = items+count*ITEM_SIZE
    output[slot:slot+ITEM_SIZE] = item
    changes.append(dict(start=hex(slot), size=ITEM_SIZE, kind=f'main menu item 9: SD Apps (menu id {SD_APPS_MENU_ID:#x})'))
    for address in MAIN_MENU:
        struct.pack_into('>H', output, address+GROUP_COUNT, count+1)
        changes.append(dict(start=hex(address+GROUP_COUNT), size=2, kind='main menu: 8 -> 9 items'))
    for table, icon in zip(MAIN_ICONS, SD_APPS_ICONS):
        struct.pack_into('>I', output, table+count*4, icon)
        changes.append(dict(start=hex(table+count*4), size=4, kind=f'main menu icon 9: {icon:#x}'))
    return changes+rewrite_text(current, output, SOCIAL_TEXT, SD_APPS_LABEL)


ICONS = ROOT/'icons'


def take_free(free, size, low):
    """4-aligned space from the freed regions at or above low (offsets in a module are unsigned)."""
    for region in sorted(free, key=lambda r: int(r['start'], 16)):
        start, end = (int(region['start'], 16)+3) & ~3, int(region['end'], 16)
        if start >= low and end-start >= size:
            rest = min(end, (start+size+3) & ~3)
            region['start'] = hex(rest)
            region['size'] = end-rest
            return start
    raise ValueError(f'No free ROM for {size} bytes')


SJPG_TYPE, MB_TYPE = '0x20a', '0x1'


def replace_icons(image, output, free, directory=ICONS):
    """icons/<module>/<index>.png (from tools.icon_studio) replace firmware images of the same size.
    An image that fits stays in its slot; a larger one moves to freed ROM and the module's offset
    table and record size are updated."""
    from .extract_images import catalog
    from .image_codec import ENCODERS
    if not directory.exists():
        return [], []
    entries = {(e['module'], e['index']): e for e in catalog(image)}
    modules = {}
    for start in range(0, len(image)-0x80, 4):
        if struct.unpack_from('>I', image, start)[0] == 0x60 and struct.unpack_from('>I', image, start+0x60)[0] == 0x68:
            modules.setdefault(start, None)
    # Pictures to place: PNGs, and an empty picture for each image in removed.txt.
    wanted = {}
    for path in sorted(directory.glob('*/*.png')):
        wanted[(path.parent.name, int(path.stem))] = (path, Image.open(path).convert('RGBA'))
    removed = directory/'removed.txt'
    for line in (removed.read_text(encoding='utf-8').split() if removed.exists() else []):
        module_name, _, index = line.partition('/')
        key = (module_name, int(index))
        if key in entries:
            wanted[key] = (removed, Image.new('RGBA', (entries[key]['width'], entries[key]['height']), (0, 0, 0, 0)))
        else:
            raise ValueError(f'{removed}: no image {line} in the firmware')
    jobs = []
    for key, (path, picture) in sorted(wanted.items()):
        entry = entries.get(key)
        if not entry or entry['type'] not in ENCODERS and entry['type'] != SJPG_TYPE:
            raise ValueError(f'{path}: no MB, ABMP or SJPG image {key[0]}/{key[1]} in the firmware')
        if picture.size != (entry['width'], entry['height']):
            raise ValueError(f'{path}: {picture.size[0]}x{picture.size[1]}, the slot is {entry["width"]}x{entry["height"]}')
        address = int(entry['address'], 16)
        # The module that holds this image: the closest module header below it.
        module = max(m for m in modules if m <= address)
        table = module+struct.unpack_from('>I', image, module+0x64)[0]
        if struct.unpack_from('>I', image, table+key[1]*4)[0] != address-module:
            raise ValueError(f'icon {key[0]}/{key[1]}: offset table does not point at the image')
        # An SJPG picture (no JPEG encoder here) becomes an MB one: the record type changes.
        encoder = ENCODERS[MB_TYPE if entry['type'] == SJPG_TYPE else entry['type']]
        jobs.append((key, entry, encoder(picture), module, table))
    changes, placed = [], []
    # First every image that fits its slot: the unused tail of the slot becomes
    # free ROM (the record size follows), then the heavier ones move into it.
    for key, entry, data, module, table in sorted(jobs, key=lambda j: len(j[2]) > j[1]['size']):
        address, size, index = int(entry['address'], 16), entry['size'], key[1]
        record = module+0x68+index*12
        name = f'icon {key[0]}/{key[1]}'
        if entry['type'] == SJPG_TYPE:
            struct.pack_into('>H', output, record+4, int(MB_TYPE, 16))
            changes.append(dict(start=hex(record+4), size=2, kind=f'{name}: record type SJPG -> MB'))
        if len(data) <= size:
            output[address:address+size] = data+b'\xff'*(size-len(data))
            changes.append(dict(start=hex(address), size=size, kind=f'{name}: {len(data)} bytes in place of {size}'))
            tail = (address+len(data)+3) & ~3
            if address+size-tail >= 16:
                free.append(dict(start=hex(tail), end=hex(address+size), size=address+size-tail, origin=f'{name} tail'))
                struct.pack_into('>I', output, record+8, len(data))
                changes.append(dict(start=hex(record+8), size=4, kind=f'{name}: record size'))
            placed.append(dict(icon=f'{key[0]}/{key[1]}', bytes=len(data), old_bytes=size, address=hex(address)))
            continue
        target = take_free(free, len(data), module)
        output[target:target+len(data)] = data
        struct.pack_into('>I', output, table+index*4, target-module)
        struct.pack_into('>I', output, record+8, len(data))
        changes += [dict(start=hex(target), size=len(data), kind=f'{name}: {len(data)} bytes moved from {address:#x}'),
                    dict(start=hex(table+index*4), size=4, kind=f'{name}: offset table entry'),
                    dict(start=hex(record+8), size=4, kind=f'{name}: record size')]
        placed.append(dict(icon=f'{key[0]}/{key[1]}', bytes=len(data), old_bytes=size, address=hex(target), moved_from=hex(address)))
    return changes, placed


def build(image, icons=ICONS):
    """icons: folder of replacement icons (None or a missing folder: none)."""
    output = bytearray(image)
    changes, free = cut_wallpapers(image, output)
    more, extra = cut_links(image, output)
    more += sd_apps_in_main_menu(output)
    changes += more; free += extra
    more, extra = cut_boot_animation(image, output)
    changes += more; free += extra
    more, extra = cut_world_time(image, output)
    changes += more; free += extra
    changes += games_out_of_shortcut_list(image, output, free)
    changes += time_title_back(image, output, free)
    changes += status_strip(image, output, free)
    changes += calendar_month_line(image, output)
    changes += calculator_layout(image, output)
    changes += recorder_time(image, output)
    changes += symbol_grid(image, output)
    changes += slideshow_settings(image, output)
    changes += tab_page_number(image, output)
    changes += wait_animation(image, output, free)
    changes += green_options(image, output)
    changes += antialias_fonts(image, output, free)
    more, placed = replace_icons(image, output, free, icons) if icons else ([], [])
    changes += more
    allowed = set()
    for change in changes:
        start = int(change['start'], 0)
        allowed.update(range(start, start+change['size']))
    if len(output) != len(image) or any(i not in allowed for i, (a, b) in enumerate(zip(image, output)) if a != b):
        raise ValueError('Changes outside declared regions')
    steps = ['wallpapers', 'media library', 'social networks', 'SD Apps in the main menu', 'power-on animation', 'world time', 'Quick access without Games', 'time title', 'status strip', 'calendar month line', 'calculator layout', 'recorder time', 'tab page number', 'waiting dots', 'green options', 'font antialiasing']+(['icons'] if placed else [])
    return bytes(output), dict(format='b220-cut', version=1, steps=steps, source_sha256=sha(image),
                               output_sha256=sha(output), size=len(output), changes=changes, icons=placed, free_rom=free,
                               free_rom_bytes=sum(f['size'] for f in free),
                               changed_bytes=sum(a != b for a, b in zip(image, output)))


def carry_card(card, previous):
    """A new firmware gets the previous build's SD card (files, games) instead of an
    empty one. Returns 0 when that card is in use: then no card is made yet."""
    if card.exists() or not previous:
        return 1
    old = ROOT/'analysis/emulator/experiments'/previous/'sd-card.img'
    if not old.exists():
        return 1
    try:
        data = old.read_bytes()
    except OSError:
        print(f'The previous SD card is in use: close the emulator and run this again to carry it over ({old})')
        return 0
    card.parent.mkdir(parents=True, exist_ok=True)
    card.write_bytes(data)
    print(f'SD card of the previous build copied: {old} -> {card}')
    return 1


def carry_settings(folder, previous, firmware):
    """The emulator's saved flash (window-nor-v2.bin: the PS image, then the settings)
    of the previous build, or the newest one of any build, with this firmware in front.
    A fresh flash starts at the date screen, where the emulator window never unlocks
    its keys (it waits for five full LCD frames)."""
    target = folder/'window-nor-v2.bin'
    if target.exists() and target.stat().st_size:
        return
    experiments = ROOT/'analysis/emulator/experiments'
    sources = [experiments/previous/target.name] if previous else []
    sources += sorted((p for p in experiments.glob(f'*/{target.name}') if p.parent != folder and p.stat().st_size),
                      key=lambda p: p.stat().st_mtime, reverse=True)
    for source in sources:
        if not source.exists():
            continue
        try:
            flash = bytearray(source.read_bytes())
        except OSError:
            continue
        if len(flash) <= len(firmware):
            continue
        flash[:len(firmware)] = firmware
        folder.mkdir(parents=True, exist_ok=True)
        target.write_bytes(flash)
        print(f'Settings (date, time, wallpaper) carried over from {source.parent.name[:12]}')
        return


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, default=DEFAULT_SOURCE)
    parser.add_argument('--directory', type=Path, default=DIRECTORY)
    parser.add_argument('--prepare-card', action='store_true')
    args = parser.parse_args()
    try:
        profile = json.loads((ROOT/'emulator/profiles/b220-l7a.json').read_text())
        image, identity = load_firmware(profile, args.source)
        paths = [args.directory/name for name in ('source-copy.bin', 'b220-cut.bin', 'manifest.json')]
        protect_outputs(profile, identity, paths)
        output, manifest = build(image)
        manifest['source'] = str(args.source.resolve())
        # Remember the build before this one: its SD card moves to the new firmware.
        old = json.loads(paths[2].read_text(encoding='utf-8')) if paths[2].exists() else {}
        previous = old.get('output_sha256')
        manifest['previous_output_sha256'] = (old.get('previous_output_sha256') if previous == manifest['output_sha256']
                                              else previous)
        args.directory.mkdir(parents=True, exist_ok=True)
        paths[0].write_bytes(image); paths[1].write_bytes(output)
        paths[2].write_text(json.dumps(manifest, indent=2)+'\n', encoding='utf-8')
        if args.source.read_bytes() != image:
            raise ValueError('Source firmware changed while building')
        if args.prepare_card:
            from .install_sd_app import install
            card = ROOT/'analysis/emulator/experiments'/sha(output)/'sd-card.img'
            carry_settings(card.parent, manifest.get('previous_output_sha256'), output)
            if carry_card(card, manifest.get('previous_output_sha256')):
                for name in ('card_demo.go1asm', 'card_second.go1asm', 'card_native.c', 'card_screen.c'):
                    install(ROOT/'apps'/name, card, ensure=True)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    print(json.dumps(dict(image=str(paths[1].resolve()), sha256=sha(output), steps=manifest['steps'],
                          changed_bytes=manifest['changed_bytes'], free_rom_bytes=manifest['free_rom_bytes']), indent=2))


if __name__ == '__main__':
    main()
