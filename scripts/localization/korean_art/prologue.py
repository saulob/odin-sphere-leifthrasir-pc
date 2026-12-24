"""챕터 프롤로그(시 페이지): Vita 한글판의 한 줄 그림을 PS4 일본판 레이아웃의 시 줄에 넣는다.

Vita 한글판 프롤로그 레이아웃(mbs)을 PS4 형식으로 변환한다.

Vita mbs는 조각(위치+그림좌표+색)을 120바이트 레코드 하나로 묶어 0x118 오프셋 뒤에 두고, PS4는 parts(그림좌표)와
geoms(위치)를 따로 둔다. 나머지 섹션(layers, transforms, segments, keys, anims, channels)은 같은 형식이다.
"""
import struct
import sys

sys.path.insert(0, str(__import__('pathlib').Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(__import__('pathlib').Path(__file__).resolve().parents[2] / 'prompts'))
import mbs as M  # noqa: E402
from types import SimpleNamespace  # noqa: E402
import numpy as np  # noqa: E402
from PIL import Image  # noqa: E402
import ftex  # noqa: E402
import installation_poems as P  # noqa: E402
import patch_ftx  # noqa: E402

SPRITE = 120


def convert(vita, ps4, uv_scale=2.0):
    V = M.Mbs(vita)
    J = M.Mbs(ps4)
    sprites_at = struct.unpack_from('<I', vita, 0x118)[0]
    count = struct.unpack_from('<H', vita, 0x6e)[0]
    parts, geoms = [], []
    for i in range(count):
        o = sprites_at + SPRITE * i
        vs = [struct.unpack_from('<ffIff', vita, o + 20 * k) for k in range(6)]
        parts.append(struct.pack('<12f', *[c * uv_scale for v in vs for c in (v[3], v[4])]))
        geoms.append(struct.pack('<12f', *[c for v in vs for c in (v[0], v[1])]))
    keys = []
    for i in range(V.count(M.KEYS)):
        raw = bytearray(V.record(M.KEYS, i))
        g = struct.unpack_from('<H', raw, 14)[0]
        assert g < count, (i, g)
        raw[7] = 0                                # Vita 전용 그리기 플래그
        struct.pack_into('<H', raw, 10, g)        # part = 조각 번호
        keys.append(bytes(raw))
    colours = [bytes(J.record(M.COLOURS, i)) for i in range(J.count(M.COLOURS))]

    def section(s):
        return [bytes(V.record(s, i)) for i in range(V.count(s))]
    order = [(M.COLOURS, colours), (M.PARTS, parts), (M.GEOMS, geoms), (M.LAYERS, section(M.LAYERS)),
             (M.TRANSFORMS, section(M.TRANSFORMS)), (M.SEGMENTS, section(M.SEGMENTS)), (M.KEYS, keys),
             (M.ANIMS, section(M.ANIMS)), (M.CHANNELS, section(M.CHANNELS))]
    header = bytearray(ps4[:0x120])
    for s in range(11):
        struct.pack_into('<Q', header, 0xb0 + 8 * s, 0)
    body = bytearray()
    at = 0x120
    for s, records in order:
        fmt_at, fmt = M.COUNT[s]
        struct.pack_into(fmt, header, fmt_at, len(records))
        struct.pack_into('<Q', header, 0xb0 + 8 * s, at if records else 0)
        blob = b''.join(records)
        body += blob
        at += len(blob)
    for s in (M.EXTRA, M.LINKS):
        fmt_at, fmt = M.COUNT[s]
        struct.pack_into(fmt, header, fmt_at, 0)
    header[0x68:0x6a] = vita[0x68:0x6a]           # 한 애니메이션의 최대 채널 수
    struct.pack_into('<H', header, 0x6e, 0)
    struct.pack_into('<I', header, 0x118, 0)
    out = bytearray(bytes(header) + bytes(body))
    out += bytes(-len(out) % 16)                   # 16바이트 정렬
    out += ps4[-16:]                               # FEOC 꼬리
    struct.pack_into('<I', out, 4, len(out) - M.SIZE_BIAS)
    out = bytes(out)
    M.Mbs(out)  # 형식 검사
    return out




PAGES = ['VALKYRIE', 'POOKA', 'FAIRY', 'BLACK', 'FATE', 'ENDING']
GAP = 8


def korean_lines(K, pages=PAGES):
    """페이지별 Vita 한글 줄 키(한 줄 = 한 조각)."""
    out = {}
    for anim in pages:
        rows = []
        for ch in P.anim_channels(K, anim):
            for layer in P.channel_layers(K, ch):
                ks = K.layer_keys(layer)
                if len(ks) == 1 and P.is_letter(ks[0]) and ks[0]['part'] >= 3900:
                    rows.append(ks[0])
        out[anim] = rows
    return out


def place(occupied, w, h):
    """4픽셀 블록 격자에서 w x h(+여백)가 들어갈 첫 빈 자리."""
    bw, bh = -(-(w + GAP) // 4), -(-(h + GAP) // 4)
    grid = occupied
    H, W = grid.shape
    integ = np.zeros((H + 1, W + 1), np.int32)
    integ[1:, 1:] = grid.cumsum(0).cumsum(1)
    for by in range(0, H - bh + 1):
        row = integ[by + bh, bw:] - integ[by, bw:] - integ[by + bh, :W - bw + 1] + integ[by, :W - bw + 1]
        free = np.nonzero(row == 0)[0]
        if free.size:
            bx = int(free[0])
            grid[by:by + bh, bx:bx + bw] = True
            return bx * 4, by * 4
    return None


def build(ps4_mbs, ps4_ftx, vita_mbs, upscaled4, scale, pages=PAGES):
    """upscaled4: Vita 아틀라스 그림 두 장(텍스처 0, 1)을 4배 키운 알파 그림."""
    J = M.Mbs(ps4_mbs)
    V = M.Mbs(vita_mbs)
    K = M.Mbs(convert(vita_mbs, ps4_mbs, uv_scale=1.0))  # 그림 좌표는 Vita 픽셀 그대로
    ko = korean_lines(K, pages)
    tex = ftex.textures(ps4_ftx)[0]
    old = np.array(ftex.decode(ps4_ftx, tex))
    size = tex['width']
    # 시 줄 레이어 밖에서 쓰는 일본판 조각(제목·장식·마스크)은 제자리에 남긴다.
    lines = {anim: P.page_lines(J, anim) for anim in pages}
    poem_layers = {layer for anim in pages for ln in lines[anim][1:] for layer in ln.layers}
    kept = set()
    for layer in range(J.count(M.LAYERS)):
        for k in J.layer_keys(layer):
            if layer in poem_layers and P.is_letter(k):
                continue
            kept.add(k['part'])
    atlas = np.zeros_like(old)
    atlas[..., :3] = 255
    occupied = np.zeros((size // 4, size // 4), bool)
    for p in kept:
        x0, y0, x1, y1 = J.part_rect(p)
        x0, y0 = max(0, x0 - 2), max(0, y0 - 2)
        x1, y1 = min(size, x1 + 2), min(size, y1 + 2)
        atlas[y0:y1, x0:x1] = old[y0:y1, x0:x1]
        occupied[max(0, y0 // 4 - 1):y1 // 4 + 2, max(0, x0 // 4 - 1):x1 // 4 + 2] = True
    # 한글 줄 그림을 큰 것부터 배치
    srcs = [np.asarray(u) for u in upscaled4]
    sprites = []
    for anim in pages:
        for k in ko[anim]:
            r = K.part_rect(k['part'])
            sprites.append((anim, k, r))
    placed, same = {}, {}
    for anim, k, (x0, y0, x1, y1) in sorted(sprites, key=lambda s: -(s[2][3] - s[2][1]) * (s[2][2] - s[2][0])):
        texture = V.key(k['index'])['raw'][7]       # Vita 키의 텍스처 번호
        if (texture, x0, y0, x1, y1) in same:       # 같은 그림은 한 번만 싣는다(클래식의 _1 쌍)
            placed[k['index']] = same[(texture, x0, y0, x1, y1)]
            continue
        src = srcs[texture]
        crop = Image.fromarray(src[y0 * 4:y1 * 4, x0 * 4:x1 * 4])
        w, h = max(1, round((x1 - x0) * scale)), max(1, round((y1 - y0) * scale))
        at = place(occupied, w, h)
        if at is None:
            raise RuntimeError(f'아틀라스 공간 부족 (배율 {scale})')
        img = np.asarray(crop.resize((w, h), Image.LANCZOS))
        atlas[at[1]:at[1] + h, at[0]:at[0] + w, 3] = img
        placed[k['index']] = same[(texture, x0, y0, x1, y1)] = (at, (x0, y0), (w / (x1 - x0), h / (y1 - y0)))
    # 레이아웃: 시 줄마다 한글 줄 하나
    writer = P.Writer(J, poem_layers)
    sprite_of = {}
    written = set()
    for anim in pages:
        poem = lines[anim][1:]
        if len(poem) != len(ko[anim]):
            raise RuntimeError(f'{anim}: 일본판 {len(poem)}줄, 한글 {len(ko[anim])}줄')
        for line, k in zip(poem, ko[anim]):
            if line.layers in written:
                continue
            written.add(line.layers)
            (px, py), (ox, oy), (sx, sy) = placed[k['index']]
            f = list(struct.unpack_from('<12f', K.record(M.PARTS, k['part'])))
            for i in range(0, 12, 2):
                f[i] = px + (f[i] - ox) * sx
                f[i + 1] = py + (f[i + 1] - oy) * sy
            part = struct.pack('<12f', *f)
            gx0, gy0, gx1, gy1 = P.box(K, k)
            glyphs, _ = P.glyph_runs(J, line.layers[1])
            boxes = [b for _, b, _ in glyphs]
            cx = (min(b[0] for b in boxes) + max(b[2] for b in boxes)) / 2
            cy = float(np.median([(b[1] + b[3]) / 2 for b in boxes]))
            w, h = gx1 - gx0, gy1 - gy0
            box = (cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2)
            g = SimpleNamespace(kind='ko', char=str(k['index']), part=part, pattern=P.orientation(K, k))
            sprite_of[('ko', g.char)] = k['sprite']
            P.write_line(writer, J, P.Plan(line, '', [(g, box)], 1.0), sprite_of)
    writer.finish()
    P.grow_anim_boxes(J, set(pages))
    changed = np.ones(atlas.shape[:2], bool)
    ftx, _ = patch_ftx.patch(ps4_ftx, tex, atlas, changed)
    return J.bytes(), ftx, atlas


CLASSIC = [p for page in PAGES for p in (page, page + '_1')]


