"""지역 이름 카드(HD_StageNameNN.ftx 텍스처 0)를 한글로 다시 그린다.

카드 텍스처에는 같은 이름이 세 번 들어 있다.
  A (왼쪽 위): 양피지에 글자 모양으로 구멍(알파 0)이 뚫리고 둘레가 어둡게 번진 판
  C (왼쪽 아래): 투명 바탕에 파란 대리석 무늬 글자(알파) + 은은한 빛
  B (오른쪽): 90도 돌아간 양피지 판, 갈색 대리석 무늬 글자가 칠해져 있음
일본어 글자를 지우고(복원), 같은 줄 상자에 한글을 Noto Serif CJK KR로 그려 넣는다.
"""
import sys
from pathlib import Path

import numpy as np
import cv2
from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'prompts'))
import ftex  # noqa: E402
import patch_ftx  # noqa: E402

FONT = '/usr/share/fonts/google-noto-serif-cjk-vf-fonts/NotoSerifCJK-VF.ttc'


# 글꼴: (경로, ttc 인덱스, 가변 굵기 이름 또는 None)
SPEC = [FONT, 1, b'Black']


def font(size, weight=None):
    path, index, var = SPEC
    f = ImageFont.truetype(path, size, index=index)
    if var:
        try:
            f.set_variation_by_name(var)
        except Exception:
            pass
    return f


def line_boxes(mask):
    """글자 마스크(bool)의 줄 상자들: 위에서 아래로."""
    rows = mask.any(1)
    out, y = [], 0
    while y < len(rows):
        if rows[y]:
            s = y
            while y < len(rows) and rows[y]:
                y += 1
            if y - s > 8:
                xs = np.nonzero(mask[s:y].any(0))[0]
                out.append([int(xs[0]), s, int(xs[-1]) + 1, y])
        y += 1
    # 글자 사이 작은 틈으로 갈라진 줄은 합친다
    merged = []
    for b in out:
        if merged and b[1] - merged[-1][3] < 6:
            m = merged[-1]
            merged[-1] = [min(m[0], b[0]), m[1], max(m[2], b[2]), b[3]]
        else:
            merged.append(b)
    return merged


def split_lines(mask, boxes, n):
    """상자가 줄 수보다 적으면 잉크가 가장 적은 가로줄에서 나눈다."""
    boxes = [list(b) for b in boxes]
    while len(boxes) < n:
        i = max(range(len(boxes)), key=lambda k: boxes[k][3] - boxes[k][1])
        x0, y0, x1, y1 = boxes[i]
        prof = mask[y0:y1, x0:x1].sum(1)
        lo, hi = int((y1 - y0) * 0.3), int((y1 - y0) * 0.7)
        cut = y0 + lo + int(np.argmin(prof[lo:hi]))
        top, bottom = mask[y0:cut, x0:x1], mask[cut:y1, x0:x1]
        def tight(m, oy):
            ys, xs = np.nonzero(m)
            return [x0 + int(xs.min()), oy + int(ys.min()), x0 + int(xs.max()) + 1, oy + int(ys.max()) + 1]
        boxes[i:i + 1] = [tight(top, y0), tight(bottom, cut)]
    return boxes


def text_mask(shape, lines, boxes, weight=None):
    """두 줄을 같은 크기로: 첫 줄은 일본어 첫 줄의 왼쪽에, 마지막 줄은 일본어 마지막 줄의 오른쪽에 맞춘다."""
    img = Image.new('L', (shape[1], shape[0]), 0)
    d = ImageDraw.Draw(img)
    pairs = [(t, b) for t, b in zip(lines, boxes) if t]
    if not pairs:
        return np.zeros(shape[:2], np.float32)
    margin = 8
    # 줄마다 들어가는 최대 크기(높이는 일본어 줄 높이, 폭은 판 안)를 구해 가장 작은 것을 모든 줄에 쓴다
    sizes = []
    for i, (text, (x0, y0, x1, y1)) in enumerate(pairs):
        h = y1 - y0
        room = (shape[1] - margin - x0) if i < len(pairs) - 1 or len(pairs) == 1 else (x1 - margin)
        size = int(h * 1.05)
        while size > 8:
            f = font(size, weight)
            l, t, r, bb = d.textbbox((0, 0), text, font=f)
            if (bb - t) <= h * 1.02 and (r - l) <= room:
                break
            size -= 2
        sizes.append(size)
    size = min(sizes)
    f = font(size, weight)
    for i, (text, (x0, y0, x1, y1)) in enumerate(pairs):
        l, t, r, bb = d.textbbox((0, 0), text, font=f)
        last = i == len(pairs) - 1 and len(pairs) > 1
        x = (x1 - (r - l)) if last else x0
        x = max(margin, min(x, shape[1] - margin - (r - l)))
        y = y0 + ((y1 - y0) - (bb - t)) // 2
        d.text((x - l, y - t), text, font=f, fill=255)
    return np.asarray(img).astype(np.float32) / 255


def fill_texture(rgb, known, region):
    """known 픽셀의 무늬로 region 전체를 채운다(가까운 무늬를 끌어와 복원). 반짝이는 하이라이트는 눌러 둔다."""
    rgb = np.ascontiguousarray(rgb).copy()
    if known.any():
        lum = rgb.astype(np.float32).mean(-1)
        hi = np.percentile(lum[known], 85)
        known = known & (lum <= hi)
    holes = (region & ~known).astype(np.uint8) * 255
    out = cv2.inpaint(rgb, holes, 9, cv2.INPAINT_TELEA)
    if known.any():
        lo_c = np.percentile(rgb[known], 3, axis=0)
        hi_c = np.percentile(rgb[known], 97, axis=0)
        out = np.clip(out, lo_c, hi_c).astype(np.uint8)
    return out


def redo_A(a, lines):
    """양피지에 뚫린 글자: 구멍을 메우고 한글 모양으로 다시 뚫는다."""
    al = a[..., 3].astype(np.float32)
    core = al < 128
    boxes = split_lines(core, line_boxes(core), len(lines))
    rgb = a[..., :3].copy()
    dark = (rgb.astype(int).sum(-1) < 300) | (al < 250)
    rgb = cv2.inpaint(np.ascontiguousarray(rgb), cv2.dilate(dark.astype(np.uint8) * 255, np.ones((5, 5))), 7, cv2.INPAINT_TELEA)
    m = text_mask(a.shape, lines, boxes)
    halo = cv2.GaussianBlur(m, (0, 0), 5) * 0.55
    alpha = 255 * (1 - np.clip(np.maximum(m, halo), 0, 1))
    out = a.copy()
    out[..., :3] = rgb
    out[..., 3] = np.clip(alpha, 0, 255).astype(np.uint8)
    return out, boxes


def redo_C(a, lines):
    """투명 바탕의 파란 무늬 글자."""
    al = a[..., 3]
    core = al > 200
    boxes = split_lines(core, line_boxes(core), len(lines))
    region = np.ones(al.shape, bool)
    tex = fill_texture(a[..., :3], core, region)
    m = text_mask(a.shape, lines, boxes)
    glow = cv2.GaussianBlur(m, (0, 0), 4) * 0.45
    out = np.zeros_like(a)
    out[..., :3] = tex
    out[..., 3] = np.clip(255 * np.maximum(m, glow), 0, 255).astype(np.uint8)
    return out, boxes


def redo_B(a, mask_A):
    """돌아간 양피지 판의 갈색 무늬 글자: A판의 한글 배치를 그대로 돌려서 칠한다."""
    rgb = np.ascontiguousarray(a[..., :3])
    lum = rgb.astype(np.float32).mean(-1)
    bg = cv2.medianBlur(rgb, 61).astype(np.float32).mean(-1)   # 글자 없는 양피지 밝기 추정
    edge = np.ones(lum.shape, bool)
    for ys in (slice(0, 56), slice(-56, None)):       # 네 모서리 금장식 제외
        for xs in (slice(0, 56), slice(-56, None)):
            edge[ys, xs] = False
    ink = ((bg - lum) > 22) & edge                    # 글자와 번진 가장자리
    core = ((bg - lum) > 70) & edge                   # 무늬를 가져올 글자 속
    brown = fill_texture(rgb, core, np.ones(ink.shape, bool))
    paper = cv2.inpaint(rgb, cv2.dilate(ink.astype(np.uint8) * 255, np.ones((7, 7))), 11, cv2.INPAINT_TELEA)
    m = np.rot90(mask_A, 1)                           # A판(가로)을 B판 방향(아래에서 위로)으로
    m = cv2.resize(np.ascontiguousarray(m), (a.shape[1], a.shape[0]), interpolation=cv2.INTER_AREA)[..., None]
    shade = cv2.GaussianBlur(m[..., 0], (0, 0), 3)[..., None] * 0.25
    out = a.copy()
    out[..., :3] = np.clip(paper * (1 - shade) * (1 - m) + brown * m, 0, 255).astype(np.uint8)
    return out


def parchment(tex, A):
    """A 자리가 양피지판이면 True, 검은 저작권 문구판이면 False."""
    x0, y0, x1, y1 = A
    a = tex[y0:y1, x0:x1]
    return a[..., :3].mean() > 120


def redo_card(tex, lines, A=(0, 0, 645, 375), C=(0, 375, 645, 750), B=(645, 0, 1024, 645)):
    out = tex.copy()
    x0, y0, x1, y1 = C
    part, _ = redo_C(np.ascontiguousarray(tex[y0:y1, x0:x1]), lines)
    out[y0:y1, x0:x1] = part
    if not parchment(tex, A):
        return out                                    # 파란 글자만 있는 카드(A·B 자리는 저작권 문구)
    x0, y0, x1, y1 = A
    part, boxes = redo_A(np.ascontiguousarray(tex[y0:y1, x0:x1]), lines)
    out[y0:y1, x0:x1] = part
    mask_A = text_mask((y1 - y0, x1 - x0), lines, boxes)
    x0, y0, x1, y1 = B
    out[y0:y1, x0:x1] = redo_B(np.ascontiguousarray(tex[y0:y1, x0:x1]), mask_A)
    return out


def redo_pack(blob, lines):
    """A card pack (ftx) with its first texture's title redrawn in Korean."""
    tex = ftex.textures(blob)[0]
    rgba = np.array(ftex.decode(blob, tex))
    new = redo_card(rgba, lines)
    changed = (new != rgba).any(-1)
    if not changed.any():
        return blob
    out, _ = patch_ftx.patch(blob, tex, new, changed)
    return out
