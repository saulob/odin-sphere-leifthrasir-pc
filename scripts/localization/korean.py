#!/usr/bin/env python3
"""Korean (official Korean release text) for the port's Menu & Subtitles.

The text comes from the player's own dump of the official Korean release of the PlayStation Vita version (PCSH00218),
whose Odin2_{BT,OR,RE}_KO.CPK archives hold the same resources as the Japanese release, record for record. Each Korean
record is written to localization/ko/sheets/<kind>.json under the Japanese record of the same index, bound to the
SHA-256 prefix of that record as the Japanese builds store it: a record whose installed Japanese differs keeps it.

Korean runs over the Japanese slot: the Japanese executable's fonts hold some 1,800 kanji, which Korean text never
needs, and its story files are Shift-JIS. Each syllable the sheets use is given a kanji of the fonts (the lowest codes
first, localization/ko/font/kanji.json per executable); the port draws the syllable into that kanji's atlas cell and
serves the Korean text with the kanji in its place, as UTF-8 or Shift-JIS like the record it replaces. The syllables are
in localization/ko/font/hangul.glyphs.z, rendered from Noto Sans CJK KR Bold (SIL Open Font License 1.1) as a white
fill and an outline mask on a fixed em box; launcher/latin_font.cpp scales them into the player's own atlases.

    korean.py sheets <folder with the decrypted Odin2_*_KO.CPK>
    korean.py font [--font NotoSansCJK.ttc]
    korean.py kanji                   localization/ko/font/kanji.json from the prepared Japanese games
    korean.py validate
"""
import argparse
import collections
import json
import re
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'prompts'))
import corpus as C  # noqa: E402
import odin_text as ot  # noqa: E402

KO_DIR = C.LOCALIZATION / 'ko'
GLYPHS = KO_DIR / 'font' / 'hangul.glyphs.z'
MAGIC = b'OSLKOR1\0'
CELL = 66            # source cell size
EM_TOP, EM_BOTTOM = 12, 54  # rows of the em box in the source cell; every syllable is drawn on it
FONT = '/usr/share/fonts/google-noto-sans-cjk-vf-fonts/NotoSansCJK-VF.ttc'
PLACEHOLDER = __import__('re').compile(r'new text|dummy|ダミー', __import__('re').I)


def parse_fms_vita(data):
    """The Vita's sheets keep 4-byte pointer tables."""
    header, count = struct.unpack_from('<I', data, 8)[0], struct.unpack_from('<I', data, 0x14)[0]
    trailer = struct.unpack_from('<I', data, 4)[0] + 0x20
    return [p.decode('utf-8') for p in data[header + count * 4:trailer].split(b'\0')[:count]]


def korean_slot(folder):
    build = dict(ot.build_profile('CUSA03873-1.00-Asia'), slot='KO')
    out = {}
    for resource, copies in ot.slot_resources(build, Path(folder)).items():
        data = ot.read_resource(copies)
        try:
            units, _ = ot.parse_resource(resource, data)
        except ValueError:
            if ot.kind_of(resource) != 'msgsheet':
                continue
            units = parse_fms_vita(data)
        out[resource] = list(units)
    return out


def korean_pages_of(folder):
    """{resource: Page} of the Korean release's archive pages."""
    build = dict(ot.build_profile('CUSA03873-1.00-Asia'), slot='KO')
    return {r: ot.parse_page(ot.read_resource(c)) for r, c in ot.slot_resources(build, Path(folder)).items()
            if ot.kind_of(r) == 'archive'}


def check(english, korean):
    korean = C.match_line_breaks(english, korean)
    se, sk = ot.signature(english), ot.signature(korean)
    problems = []
    if not korean.strip():
        problems.append('empty')
    if se != sk:
        problems.append('control tokens or conversions differ')
    if any(ord(c) < 0x20 and c not in '\n\r' for c in korean):
        problems.append('control character')
    return korean, problems


def reconcile(jp, ko):
    """The Korean record with the control codes the PS4 Japanese record has and the Vita's lacks, or None.

    The Vita drops the number emphasis (@Z ... @/Z) around conversions and a story pause (@M(n)) the PS4 does not have;
    the Archive pages lay their lines out with @y(n) offsets of their own. Anything else keeps the port's translation."""
    import re
    # @Z ... @/Z around the conversions, in order.
    wrapped = re.findall(r'@Z(%[^@]*?)@/Z', jp)
    if wrapped and '@Z' not in ko:
        convs = ot.conversions(ko)
        if len(convs) >= len(wrapped):
            out, at = '', 0
            for m in ot.CONVERSION.finditer(ko):
                out += ko[at:m.start()]
                tail = ''
                # the Japanese wraps the conversion and the % sign after it when it does
                for w in list(wrapped):
                    if w.startswith(m.group()):
                        wrapped.remove(w)
                        tail = w[len(m.group()):]
                        if ko[m.end():m.end() + len(tail)] == tail:
                            out += '@Z' + m.group() + tail + '@/Z'
                            at = m.end() + len(tail)
                        else:
                            out += '@Z' + m.group() + '@/Z'
                            at = m.end()
                        break
                else:
                    out += m.group()
                    at = m.end()
            ko = out + ko[at:]
    # A pause only the Vita has.
    if not re.search(r'@M\(\d+\)', jp):
        ko = re.sub(r'@M\(\d+\)', '', ko)
    # Archive line offsets: the Japanese ones, when both have as many.
    ys_jp, ys_ko = re.findall(r'@y\([^)]*\)', jp), re.findall(r'@y\([^)]*\)', ko)
    if ys_jp != ys_ko and len(ys_jp) == len(ys_ko):
        it = iter(ys_jp)
        ko = re.sub(r'@y\([^)]*\)', lambda m: next(it), ko)
    return ko if ot.signature(jp)[:2] == ot.signature(ko)[:2] else None


MIN_SQUEEZE = 0.7
SQUEEZE_MARGIN = 0.5
_SCALE = re.compile(r'@s\(\s*([\d.]+)\s*(?:,\s*([\d.]+)\s*)?\)|@/s|@[A-Za-z]+\([^)]*\)|@/?[A-Za-z]|##\([^)]*\)|\$\$\([^)]*\)')
_PAGE_SETTING = re.compile(r'@(FONT_[A-Z_]+|ANNOTATION|PAGE_BEGIN|ALIGN)(?:\(\s*([^)]*?)\s*\))?')
_TITLE = re.compile(r'@TITLE\(\s*([^)\r\n]*?)\s*\)')


def line_width(line):
    """A line's width in full-width cells: ASCII (spaces too) takes half a cell."""
    return sum(0.5 if ord(ch) < 0x80 else 1 for ch in ot.visible(line) if ch != '\r')


def line_widths(text, scaled=False):
    """Each line's drawn width in full-width cells (ASCII half a cell), under the text's own @s(x, y) scales (which
    carry over line ends until @/s); blanks at the end of a line are not counted. With scaled, (width, whether the line
    draws anything under a scale other than 1) per line."""
    sx, out = 1.0, []
    for line in text.replace('\r', '').split('\n'):
        w = last = 0.0
        big = False
        at = 0
        for m in list(_SCALE.finditer(line)) + [None]:
            for ch in line[at:m.start() if m else len(line)]:
                w += (0.5 if ord(ch) < 0x80 else 1) * sx
                if ch not in ' \u3000':
                    last = w
                    big |= sx != 1.0
            if m is None:
                break
            if m.group(0).startswith('@s('):
                sx = float(m.group(1))
            elif m.group(0) == '@/s':
                sx = 1.0
            at = m.end()
        out.append((last, big) if scaled else last)
    return out


def _lead(line):
    """(where the line's text starts after its leading tags, its indent in cells, whether it shows anything)."""
    m = re.match(r'(?:@/?[A-Za-z]+(?:\([^)]*\))?|\r)*', line)
    at = m.end()
    rest = line[at:]
    blanks = len(rest) - len(rest.lstrip(' \u3000'))
    indent = sum(0.5 if c == ' ' else 1 for c in rest[:blanks])
    shown = bool(_SCALE.sub('', rest).strip(' \u3000\r'))
    return at, indent, shown


def page_settings(page):
    """Per text unit of an archive page, the @FONT_* settings in force where it is drawn (a frame may change them, as
    the annotation notes do) and whether it is on an annotation note."""
    cur, out = {}, []
    for i in range(len(page.kinds)):
        for m in _PAGE_SETTING.finditer(ot._strip_comments(page.parts[2 * i])):
            if m.group(1) == 'ANNOTATION':
                cur['ANNOTATION'] = True
            elif m.group(1) == 'PAGE_BEGIN':
                cur.pop('ANNOTATION', None)
            elif m.group(1) == 'ALIGN':
                cur['ALIGN'] = (m.group(2) or '').strip().upper()
            else:
                try:
                    cur[m.group(1)] = float(m.group(2))
                except (TypeError, ValueError):
                    pass
        out.append(dict(cur))
    return out


def squeezed(text, cells, japanese, centred=False):
    """The archive text fitted to its frame of @FONT_NUM_X cells. The Japanese indents every line of some pages by a
    full-width blank that keeps the text off the frame's border; the Korean lines get it too. A line wider than the
    frame (or than the widest line of the Japanese, which some pages let run a little over) on a poem page first gives up
    the blanks it is indented with beyond the other lines', then the whole text is drawn narrower under @s(k, 1) ... @/s, its own scales
    multiplied by k. Centred lines (@ALIGN( CENTER )) run over both edges and keep a cell clear of each. Lines drawn larger (the prophecy poems, italic) keep two and a half cells clear of the frame's edge."""
    lines = text.split('\n')
    base = min((ind for _, ind, shown in map(_lead, japanese.split('\n')) if shown), default=0)
    for n, line in enumerate(lines):
        at, ind, shown = _lead(line)
        if shown and ind < base:
            pad = base - ind
            lines[n] = line[:at] + '\u3000' * int(pad) + ' ' * int((pad % 1) * 2) + line[at:]
    # Only the indent beyond the one every line has is given up: the text keeps its left edge.
    keep = min((ind for _, ind, shown in map(_lead, lines) if shown), default=0)
    # A Japanese line that runs over the frame mostly ends in punctuation drawn in the left half of its cell.
    japanese = re.sub(r'[、。，．」』）](?=[ \u3000]*\r?$)', '.', japanese, flags=re.M)
    jp = line_widths(japanese, scaled=True)
    margin = 2 if centred else SQUEEZE_MARGIN
    room = max(cells, max((w for w, big in jp if not big), default=0)) - margin
    room_big = min(room, max(cells - 2.5, max((w for w, big in jp if big), default=0)))
    def over(n):
        w, big = line_widths('\n'.join(lines), scaled=True)[n]
        return w > (room_big if big else room)
    # Only the poems drawn larger give up indent; elsewhere a deep indent keeps the text clear of a picture.
    poem = any(big for _, big in jp)
    for n in range(len(lines) if poem else 0):
        while over(n):
            at, ind, _ = _lead(lines[n])
            if ind - (0.5 if lines[n][at] == ' ' else 1) < max(base, keep):
                break
            lines[n] = lines[n][:at] + lines[n][at + 1:]
    text = '\n'.join(lines)
    k = min([1.0] + [(room_big if big else room) / w for w, big in line_widths(text, scaled=True) if w])
    if k >= 1.0:
        return text
    k = max(MIN_SQUEEZE, k)
    def scale(m):
        if m.group(0) == '@/s':
            return f'@s( {k:.3f}, 1 )'
        x, y = float(m.group(1)), m.group(2) or m.group(1)
        return f'@s( {x * k:.3f}, {y} )'
    inner = re.sub(r'@s\(\s*([\d.]+)\s*(?:,\s*([\d.]+)\s*)?\)|@/s', scale, text)
    return f'@s( {k:.3f}, 1 )' + inner + '@/s'


def page_title(page):
    """The text of the page's @TITLE( ... ) (not a quoted one), or None."""
    m = _TITLE.search(ot._strip_comments(page.parts[0]))
    title = m.group(1).strip() if m else ''
    return title if title and not title.startswith('"') else None


def cmd_sheets(args):
    """localization/ko/sheets/<kind>.json: per record of the Japanese slot, the Korean record of the same index, bound to
    the SHA-256 prefix of the Japanese record as each prepared Japanese build stores it."""
    korean = korean_slot(args.folder)
    if not korean:
        print('error: no Korean archives in', args.folder)
        return 1
    stats = collections.Counter()
    entries = {}  # (resource, index) -> {'jp': [hashes], 'ko': text}
    builds = [b for b in ot.builds() if b['title'] == 'CUSA01290' and (C.PREPARED / b['folder']).is_dir()]
    if not builds:
        print('error: no prepared Japanese game in', C.PREPARED)
        return 1
    for build in builds:
        slot, _ = ot.load_slot(build, C.PREPARED / build['folder'])
        for resource, (units, container, _) in slot.items():
            ko = korean.get(resource)
            if ko is None or len(ko) != len(units):
                stats['Japanese records of a resource the Korean slot lacks or lays out differently'] += sum(1 for u in units if u.strip())
                continue
            for i, jp in enumerate(units):
                if not jp.strip():
                    continue
                text = ko[i]
                if not text.strip():
                    stats['blank in the Korean release'] += 1
                    continue
                if text == jp:
                    stats['same as the Japanese'] += 1
                    continue
                if PLACEHOLDER.search(text) or any('\u3040' <= c <= '\u30ff' or '\u4e00' <= c <= '\u9fff' for c in text):
                    # Records the Korean release never uses keep development text ("new text(2016/01/20)") or Japanese.
                    stats['placeholder or Japanese in the Korean record'] += 1
                    continue
                if '\r\n' in jp:
                    text = text.replace('\r\n', '\n').replace('\n', '\r\n')
                if ot.signature(jp)[:2] != ot.signature(text)[:2]:
                    text = reconcile(jp, text)
                    if text is None:
                        stats['control tokens or conversions differ'] += 1
                        continue
                    stats['control tokens matched to the Japanese'] += 1
                key = (resource, i)
                h = C.short(ot.stored_sha256(jp, container))
                e = entries.setdefault(key, {'jp': [], 'ko': text})
                if h not in e['jp']:
                    e['jp'].append(h)
                stats['served'] += 1
    # The port's own translations of the records the Korean release lacks (localization/ko/port.json), bound to the
    # Japanese record they were made from; the release's own record wins where both exist.
    port = KO_DIR / 'port.json'
    if port.is_file():
        for e in C.read_json(port)['entries']:
            resource, i = e['at'].rsplit('#', 1)
            key = (resource, int(i))
            if key in entries and e['jp'][0] in entries[key]['jp']:
                continue
            entries[key] = {'jp': list(e['jp']), 'ko': e['ko']}
            stats['served from port.json'] += 1
    # The game also reads the older copies of a resource (the base archive's beside the update's): their records are
    # matched to the current copy's by their Japanese text, in order, and get the same Korean at their own index.
    extra = {}  # (resource, index) -> [{'jp': [hash], 'ko': text}]
    for build in builds:
        folder = C.PREPARED / build['folder']
        for resource, copies in ot.slot_resources(build, folder).items():
            if len(copies) < 2:
                continue
            current, container = ot.parse_resource(resource, ot.read_resource(copies[-1:]))
            where = collections.defaultdict(list)
            for i, jp in enumerate(current):
                where[jp].append(i)
            for copy in copies[:-1]:
                try:
                    units, old_container = ot.parse_resource(resource, ot.read_resource([copy]))
                except (ValueError, UnicodeDecodeError):
                    continue
                seen = collections.Counter()
                for j, jp in enumerate(units):
                    if not jp.strip() or jp not in where:
                        continue
                    k = where[jp][min(seen[jp], len(where[jp]) - 1)]
                    seen[jp] += 1
                    e = entries.get((resource, k))
                    if e is None:
                        continue
                    h = C.short(ot.stored_sha256(jp, old_container))
                    own = entries.get((resource, j))
                    if own and h in own['jp']:
                        continue
                    alts = extra.setdefault((resource, j), [])
                    if not any(h in a['jp'] for a in alts):
                        alts.append({'jp': [h], 'ko': e['ko'], 'from': k})
                        stats['older copies of a resource'] += 1
    # Archive pages lay text out in a fixed number of full-width cells per line (@FONT_NUM_X, which a frame such as an
    # annotation note may change); the Vita's Korean lines are written for its narrower Hangul. A text with a line too
    # wide is drawn narrower with the page's own horizontal text scale (@s(x, y), as the official pages use it).
    layout = {}  # (resource, index) -> (cells, Japanese text), from the copy the game reads
    titles = {}  # Japanese @TITLE -> Korean, from the Korean release's own pages
    korean_pages = korean_pages_of(args.folder)
    for build in reversed(builds):  # the latest build's pages first
        for resource, copies in ot.slot_resources(build, C.PREPARED / build['folder']).items():
            if ot.kind_of(resource) != 'archive':
                continue
            page = ot.parse_page(ot.read_resource(copies[-1:]))
            for i, st in enumerate(page_settings(page)):
                if page.kinds[i] == 'text' and st.get('FONT_NUM_X'):
                    layout.setdefault((resource, i), (st['FONT_NUM_X'], page.texts[i], st.get('ALIGN') == 'CENTER'))
            jp, ko = page_title(page), korean_pages.get(resource) and page_title(korean_pages[resource])
            if jp and ko and ko != jp and not any('\u3040' <= c <= '\u30ff' for c in ko):
                # The viewer draws the title without ASCII blanks; a full-width one keeps the words apart.
                titles.setdefault(jp, ko.replace(' ', '\u3000'))
    def squeeze(key, text):
        if key not in layout:
            return text
        out = squeezed(text, *layout[key])
        if out != text:
            stats['archive texts narrower' if out.endswith('@/s') else 'archive texts with less indent'] += 1
        return out
    for key, e in entries.items():
        e['ko'] = squeeze(key, e['ko'])
    for (resource, j), alts in extra.items():
        for e in alts:
            e['ko'] = squeeze((resource, e.pop('from')), e['ko'])
    stats['archive titles'] = len(titles)
    sheets = {kind: [] for kind in ot.KINDS}
    for key in sorted(set(entries) | set(extra)):
        resource, i = key
        rows = ([entries[key]] if key in entries else []) + extra.get(key, [])
        for e in rows:
            sheets[ot.kind_of(resource)].append({'at': f'{resource}#{i}', 'jp': e['jp'], 'ko': e['ko']})
    for kind, rows in sheets.items():
        sheet = {'kind': kind, 'language': 'ko', 'slot': 'JP', 'entries': rows}
        if kind == 'archive':
            # The page titles (@TITLE( 「...」 ) of the script, not a text unit), by the Japanese title.
            sheet['titles'] = [{'jp': jp, 'ko': ko} for jp, ko in sorted(titles.items())]
        C.write_json(KO_DIR / 'sheets' / f'{kind}.json', sheet)
    for k, v in sorted(stats.items()):
        print(f'{v:6} {k}')
    return 0


def syllables():
    out = set()
    for kind in ot.KINDS:
        path = KO_DIR / 'sheets' / f'{kind}.json'
        if path.is_file():
            for e in C.read_json(path)['entries']:
                out |= {c for c in e['ko'] if '가' <= c <= '힣'}
            for e in C.read_json(path).get('titles', []):
                out |= {c for c in e['ko'] if '가' <= c <= '힣'}
    return sorted(out)


def cmd_font(args):
    import numpy as np
    from PIL import Image, ImageDraw, ImageFilter, ImageFont
    font = None
    for index in range(16):
        try:
            f = ImageFont.truetype(args.font, 4 * 64, index=index)
        except OSError:
            break
        if 'KR' in ' '.join(f.getname()):
            font = f
            break
    if font is None:
        print('error: no Noto Sans CJK KR face in', args.font)
        return 1
    try:
        font.set_variation_by_name('Bold')
    except (OSError, ValueError):
        pass
    letters = syllables()
    big = 8 * CELL

    def draw(ch):
        im = Image.new('L', (big, big))
        ImageDraw.Draw(im).text((4 * 8, 4 * 8), ch, font=font, fill=255)
        return np.array(im)

    ref = [np.where(draw(c) > 8) for c in '가힣를뷁']
    top, bottom = min(r[0].min() for r in ref), max(r[0].max() for r in ref)
    scale = (EM_BOTTOM - EM_TOP) / (bottom - top + 1) * 4
    out = bytearray(MAGIC + struct.pack('<HHBB', len(letters), CELL, EM_TOP, EM_BOTTOM) + bytes(2))
    for ch in letters:
        a = draw(ch)[top:bottom + 1]
        xs = np.where(a.max(0) > 8)[0]
        a = a[:, xs.min():xs.max() + 1]
        w = max(1, round(a.shape[1] * scale / 4))
        g = np.array(Image.fromarray(a).resize((w, EM_BOTTOM - EM_TOP), Image.LANCZOS), np.float32)
        fill = np.zeros((CELL, CELL), np.float32)
        left = (CELL - w) // 2
        fill[EM_TOP:EM_BOTTOM, left:left + w] = g
        grown = Image.fromarray(fill.astype(np.uint8)).filter(ImageFilter.MaxFilter(5)).filter(ImageFilter.GaussianBlur(0.8))
        alpha = np.maximum(np.array(grown, np.float32) * 1.15, fill).clip(0, 255)
        out += struct.pack('<HBB', ord(ch), left, w)
        out += fill.astype(np.uint8).tobytes() + alpha.astype(np.uint8).tobytes()
    GLYPHS.parent.mkdir(parents=True, exist_ok=True)
    GLYPHS.write_bytes(struct.pack('<I', len(out)) + zlib.compress(bytes(out), 9))
    print(f'{len(letters)} syllables, {GLYPHS.stat().st_size} bytes')
    return 0


# The dialogue font (OnMemory/HD_Font.ftx, and the same file as ORHD's Font.ftx for Classic mode): one 4096 x 4096
# texture holding two faces side by side, each a grid of 51 x 78 cells of 40 x 52 pixels on two pages of 2048 pixels
# (39 rows each, the last 20 pixels of a page blank). Its cells follow Shift-JIS
# order from 0x8140 (at cell 47), each lead byte from its first to its last defined code, undefined codes included.
DIALOGUE = {'cell_w': 40, 'cell_h': 52, 'cols': 51, 'rows': 78, 'page_rows': 39, 'page_height': 2048, 'faces': [0, 2048],
            'first': 47}
DIALOGUE_FILES = [('Odin2_RE.CPK', 'OnMemory/HD_Font.ftx'), ('Odin2_ORHD.CPK', 'Font.ftx')]


def dialogue_slots():
    def defined(lead, trail):
        try:
            bytes([lead, trail]).decode('cp932')
            return True
        except UnicodeDecodeError:
            return False
    out, i = {}, DIALOGUE['first']
    for lead in list(range(0x81, 0xA0)) + list(range(0xE0, 0xFD)):
        trails = [t for t in range(0x40, 0xFD) if defined(lead, t)]
        for t in range(trails[0], trails[-1] + 1) if trails else ():
            out[lead << 8 | t] = i
            i += 1
    return out


def dialogue_font(build, folder):
    """The dialogue font files of the build (fingerprints) and the alpha of the first one."""
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'prompts'))
    import numpy as np
    import ftex
    from cpk import Cpk
    files, alpha = [], None
    for archive, entry in DIALOGUE_FILES:
        cpk = Cpk(folder / archive)
        e = next(e for e in cpk.entries if e['path'] == entry)
        data = cpk.read(e)
        files.append({'archive': archive, 'entry': entry, 'size': len(data), 'crc32': f'{zlib.crc32(data):08x}'})
        if alpha is None:
            alpha = np.array(ftex.decode(data, ftex.textures(data)[0]))[..., 3]
    return dict(DIALOGUE, files=files), alpha


def dialogue_inked(alpha, slot):
    """Whether every face's cell holds a glyph that is not a filled box (the font's mark of an undefined code)."""
    w, h, cols = DIALOGUE['cell_w'], DIALOGUE['cell_h'], DIALOGUE['cols']
    r, c = divmod(slot, cols)
    for x in DIALOGUE['faces']:
        y = r // DIALOGUE['page_rows'] * DIALOGUE['page_height'] + r % DIALOGUE['page_rows'] * h
        ink = alpha[y:y + h, x + c * w:x + (c + 1) * w] > 128
        if not ink.any() or ink.mean() > 0.35:
            return False
    return True


def cmd_kanji(args):
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    import glyphs as G
    out = {'builds': []}
    for build in ot.builds():
        folder = C.PREPARED / build['folder']
        if build['title'] != 'CUSA01290' or not (folder / 'eboot.bin').is_file():
            continue
        image = G.Image(folder / 'eboot.bin')
        maps = [image.glyphs(d['va']) for d in image.descriptors()]
        maps = [m for m in maps if sum(1 for c in m if 0x4E00 <= c <= 0x9FFF) > 100]
        common = sorted(c for c in maps[0] if 0x4E00 <= c <= 0x9FFF and all(m.get(c) == maps[0][c] for m in maps))
        dialogue, alpha = dialogue_font(build, folder)
        slots = dialogue_slots()
        rows = []
        for c in common:
            try:
                sjis = chr(c).encode('cp932')
            except UnicodeEncodeError:
                continue
            if len(sjis) != 2:
                continue
            code = sjis[0] << 8 | sjis[1]
            # The dialogue font must draw the kanji too: a cell inside its grid that holds a glyph.
            slot = slots.get(code)
            if slot is None or slot >= DIALOGUE['cols'] * DIALOGUE['rows'] or not dialogue_inked(alpha, slot):
                continue
            rows.append([c, maps[0][c], code, slot])
        out['builds'].append({'eboot_sha256': __import__('hashlib').sha256((folder / 'eboot.bin').read_bytes()).hexdigest(),
                              'label': build['label'], 'dialogue': dialogue, 'kanji': rows})
        print(f"{build['label']}: {len(rows)} kanji in {len(maps)} font descriptors and the dialogue font")
    C.write_json(KO_DIR / 'font' / 'kanji.json', out)
    return 0


def cmd_validate(args):
    errors = 0
    letters = set(syllables())
    raw = GLYPHS.read_bytes()
    data = zlib.decompress(raw[4:])
    count = struct.unpack_from('<H', data, 8)[0]
    have = {struct.unpack_from('<H', data, 16 + i * (4 + 2 * CELL * CELL))[0] for i in range(count)}
    missing = sorted(c for c in letters if ord(c) not in have)
    if missing:
        print('error: syllables without a glyph:', ''.join(missing))
        errors += 1
    kanji = C.read_json(KO_DIR / 'font' / 'kanji.json')['builds']
    for build in kanji:
        if len(build['kanji']) < count:
            print(f"error: {count} glyphs but {build['label']} has only {len(build['kanji'])} kanji cells to draw them in")
            errors += 1
    print(f'{len(letters)} syllables in the sheets, {count} glyphs; {errors} errors')
    return 1 if errors else 0


def cmd_art(args):
    """localization/ko/visual/*.oslv: the chapter prologues from the Vita's Korean line art (upscaled), the stage cards,
    chapter titles and title menu rows redrawn in Korean."""
    import csv
    import subprocess
    import tempfile
    import cpk
    import oslv
    from PIL import Image
    from korean_art import acts, card, gxt, prologue, title
    game = Path(args.game)
    vita = Path(args.folder)
    out = KO_DIR / 'visual'
    out.mkdir(exist_ok=True)

    def read(archive, entry, patched=False):
        pack = cpk.Cpk(game / archive, original=not patched)
        return pack.read(next(e for e in pack.entries if e['path'] == entry))

    def vita_read(archive, entry):
        pack = cpk.Cpk(vita / archive, original=True)
        return pack.read(next(e for e in pack.entries if e['path'] == entry))

    # Prologues: the Vita atlas holds two textures; each is upscaled four times by Real-ESRGAN (anime model).
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        (tmp / 'atlas.ftx').write_bytes(vita_read('Odin2_RE_KO.CPK', 'GUI/SD_Installation.ftx'))
        up = []
        for i in (0, 1):
            Image.fromarray(gxt.decode(str(tmp / 'atlas.ftx'), i)[..., 3]).convert('RGB').save(tmp / f'a{i}.png')
            subprocess.run([args.upscaler, '-i', str(tmp / f'a{i}.png'), '-o', str(tmp / f'u{i}.png'),
                            '-n', 'realesrgan-x4plus-anime', '-s', '4'], check=True, capture_output=True)
            up.append(Image.open(tmp / f'u{i}.png').convert('L'))
        hd_mbs, hd_ftx = read('Odin2_RE.CPK', 'GUI/REHD_Installation.mbs'), read('Odin2_RE.CPK', 'GUI/HD_Installation.ftx')
        or_mbs, or_ftx = read('Odin2_ORHD.CPK', 'Installation.mbs'), read('Odin2_ORHD.CPK', 'Installation.ftx')
        hm, hf, _ = prologue.build(hd_mbs, hd_ftx, vita_read('Odin2_RE_KO.CPK', 'GUI/RESD_Installation.mbs'), up, args.scale)
        cm, cf, _ = prologue.build(or_mbs, or_ftx, vita_read('Odin2_OR_KO.CPK', 'Installation.mbs'), up, args.scale,
                                   prologue.CLASSIC)
    (out / 'prologues-ko.oslv').write_bytes(oslv.encode([
        ('GUI/REHD_Installation.mbs', hd_mbs, hm, None), ('GUI/HD_Installation.ftx', hd_ftx, hf, []),
        ('Installation.mbs', or_mbs, cm, None), ('Installation.ftx', or_ftx, cf, [])]))
    print('prologues-ko.oslv')

    # Stage cards and the chapter title glyphs of their packs, Refined and Classic, and the Classic interface glyphs.
    with open(KO_DIR / 'visual' / 'cards.tsv', encoding='utf-8') as f:
        names = {r['card']: [r['line1'], r['line2']] for r in csv.DictReader(f, delimiter='\t')}
    groups = []
    for archive, pattern in (('Odin2_RE.CPK', 'GUI/HD_StageName{}.ftx'), ('Odin2_ORHD.CPK', 'StageName{}.ftx')):
        done = {}
        for c, lines in names.items():
            path = pattern.format(c)
            source = read(archive, path)
            key = zlib.crc32(source)
            if key not in done:
                done[key] = acts.patch_acts(card.redo_pack(source, lines))
            groups.append(oslv.encode([(path, source, done[key], [])])[12:])
            print(path, flush=True)
    (out / 'stage-cards-ko.oslv').write_bytes(oslv.MAGIC3 + struct.pack('<I', len(groups)) + b''.join(groups))
    # The interface atlas (Refined GUI/HD_Interface.ftx, Classic Interface.ftx: one file) also carries the chapter and
    # act glyphs; the Controller prompts setting repaints its button icons (launcher/prompts/xbox-prompts.dcpx), so the
    # glyphs are drawn over the original and over the Xbox copy.
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'prompts'))
    import make_dcpx
    xbox = make_dcpx.parse((Path(__file__).resolve().parents[2] / 'launcher' / 'prompts' / 'xbox-prompts.dcpx').read_bytes())
    targets = []
    for archive, entry in (('Odin2_RE.CPK', 'GUI/HD_Interface.ftx'), ('Odin2_ORHD.CPK', 'Interface.ftx')):
        source = read(archive, entry)
        copies = [source]
        for name, size, before, after, runs in xbox:
            if name.lower() == entry.lower() and size == len(source) and before == zlib.crc32(source):
                patched = bytearray(source)
                for offset, _, block in runs:
                    patched[offset:offset + 16] = block
                assert zlib.crc32(patched) == after
                copies.append(bytes(patched))
        if len(copies) < 2:
            print(f'warning: {entry}: no Xbox prompts copy; Korean glyphs over the original only')
        for copy in copies:
            targets.append((entry, copy, acts.patch_acts(copy, acts.CLASSIC_CELLS), []))
    (out / 'interface-ko.oslv').write_bytes(oslv.encode(targets))
    print('stage-cards-ko.oslv, interface-ko.oslv')

    # Title rows, over the Exit Game layer the launcher lays on the installed title files.
    source = read('Odin2_RE.CPK', 'GUI/HD_title.ftx', patched=True)
    if source == read('Odin2_RE.CPK', 'GUI/HD_title.ftx'):
        print('warning: the title files carry no Exit Game layer; title-ko.oslv left as it is')
    else:
        result = title.patch_title(source)
        (out / 'title-ko.oslv').write_bytes(oslv.encode([('GUI/HD_title.ftx', source, result, []),
                                                         ('title.ftx', source, result, [])]))
        print('title-ko.oslv')
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest='command', required=True)
    s = sub.add_parser('sheets')
    s.add_argument('folder')
    f = sub.add_parser('font')
    f.add_argument('--font', default=FONT)
    sub.add_parser('kanji')
    sub.add_parser('validate')
    a = sub.add_parser('art')
    a.add_argument('folder', help="the Vita's decrypted Odin2_*_KO.CPK")
    a.add_argument('--game', default=str(C.PREPARED / 'CUSA01290-1.02'),
                   help='prepared Japanese 1.02 game; its title files must carry the Exit Game layer')
    a.add_argument('--upscaler', default='realesrgan-ncnn-vulkan', help='Real-ESRGAN ncnn Vulkan executable')
    a.add_argument('--scale', type=float, default=1.65, help='prologue line art scale over the Vita atlas')
    args = parser.parse_args()
    return {'sheets': cmd_sheets, 'font': cmd_font, 'kanji': cmd_kanji, 'validate': cmd_validate,
            'art': cmd_art}[args.command](args)


if __name__ == '__main__':
    sys.exit(main())
