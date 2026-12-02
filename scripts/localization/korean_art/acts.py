"""챕터·막 제목 글자(GUI/HD_StageNameNN.ftx 텍스처 1)를 한글로: 序→서, 章→장, 終→종, 第→제, 幕→막.

제목은 REHD_StageName.mbs의 L_* 애니메이션이 이 글자들을 한 칸씩 이어 붙여 만든다(序章, 終章, 第N章, N幕).
글자 칸 위치는 그대로 두고 칸 안의 그림만 같은 스타일(흰 채움 + 검은 테두리)의 한글로 바꾼다.
"""
import sys

import numpy as np
import cv2
from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, str(__import__('pathlib').Path(__file__).resolve().parents[2] / 'prompts'))
import ftex  # noqa: E402
import patch_ftx  # noqa: E402

FONT = '/usr/share/fonts/google-noto-serif-cjk-vf-fonts/NotoSerifCJK-VF.ttc'
# 텍스처 1(HD_StageName_arranged011.gnf)의 글자 칸: 한자 -> (한글, 칸)
CELLS = {
    '序': ('서', (2778, 1802, 2834, 1860)),
    '章': ('장', (1473, 834, 1529, 892)),
    '終': ('종', (1447, 512, 1505, 570)),
    '第': ('제', (1330, 1644, 1386, 1702)),
    '幕': ('막', (1326, 1912, 1384, 1970)),
}
# 클래식 모드: Interface.mbs의 L_* 애니메이션이 Interface.ftx 텍스처 1에서 같은 글자를 쓴다.
CLASSIC_CELLS = {
    '序': ('서', (1770, 798, 1824, 854)),
    '章': ('장', (1610, 956, 1664, 1012)),
    '終': ('종', (1611, 366, 1666, 422)),
    '第': ('제', (1668, 894, 1722, 950)),
    '幕': ('막', (1669, 304, 1724, 360)),
}


def ink_box(mask):
    ys, xs = np.nonzero(mask)
    return xs.min(), ys.min(), xs.max() + 1, ys.max() + 1


def glyph(char, cell, weight=b'Black'):
    """원래 칸(RGBA)과 같은 크기·위치·테두리로 그린 한글 칸."""
    h, w = cell.shape[:2]
    white = (cell[..., :3].mean(-1) > 128) & (cell[..., 3] > 128)
    inked = cell[..., 3] > 24
    fx0, fy0, fx1, fy1 = ink_box(white)
    ax0, ay0, ax1, ay1 = ink_box(inked)
    border = max(1, round(((ax1 - ax0) - (fx1 - fx0) + (ay1 - ay0) - (fy1 - fy0)) / 4))
    scale = 4
    big = Image.new('L', (w * scale, h * scale), 0)
    d = ImageDraw.Draw(big)
    size = (fy1 - fy0) * scale
    for _ in range(40):
        f = ImageFont.truetype(FONT, size, index=1)
        f.set_variation_by_name(weight)
        l, t, r, b = d.textbbox((0, 0), char, font=f)
        if (b - t) <= (fy1 - fy0) * scale * 1.02 and (r - l) <= (fx1 - fx0) * scale * 1.04:
            break
        size -= 2
    cx, cy = (fx0 + fx1) / 2 * scale, (fy0 + fy1) / 2 * scale
    d.text((cx - (l + r) / 2, cy - (t + b) / 2), char, font=f, fill=255)
    fill = np.asarray(big.resize((w, h), Image.LANCZOS)).astype(np.float32) / 255
    k = 2 * border + 1
    disk = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (k, k))
    outline = cv2.GaussianBlur(cv2.dilate(fill, disk), (0, 0), 0.6)
    out = np.zeros_like(cell)
    out[..., :3] = np.clip(fill * 255, 0, 255).astype(np.uint8)[..., None]
    out[..., 3] = np.clip(np.maximum(outline, fill) * 255, 0, 255).astype(np.uint8)
    return out


def patch_acts(blob, cells=CELLS, texture=1):
    """팩(ftx)의 텍스처에서 다섯 글자를 한글로 바꾼 팩."""
    textures = ftex.textures(blob)
    tex = textures[texture]
    rgba = np.array(ftex.decode(blob, tex))
    changed = np.zeros(rgba.shape[:2], bool)
    for kanji, (hangul, (x0, y0, x1, y1)) in cells.items():
        cell = rgba[y0:y1, x0:x1]
        rgba[y0:y1, x0:x1] = glyph(hangul, cell)
        changed[y0:y1, x0:x1] = True
    out, _ = patch_ftx.patch(blob, tex, rgba, changed)
    return out


