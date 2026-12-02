"""타이틀 메뉴 글자(HD_title.ftx / Classic title.ftx 텍스처 2)를 한글로.

메뉴 줄은 텍스처 2의 단어 그림 하나씩이다(흰 글자, 색은 레이아웃이 입힌다). 칸 위치는 그대로 두고, 칸 안의 영어
글자만 지우고 같은 높이의 한글을 가운데 맞춰 그린다. PRESS ANY / BUTTON 칸의 장식은 남긴다.
원본은 PC 포트의 EXIT GAME 패치가 들어간 파일(INSTALL 자리에 EXIT GAME)이다.
"""
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, str(__import__('pathlib').Path(__file__).resolve().parents[2] / 'prompts'))
import ftex  # noqa: E402
import patch_ftx  # noqa: E402

FONT = '/usr/share/fonts/google-noto-serif-cjk-vf-fonts/NotoSerifCJK-VF.ttc'
# (칸, 글자 부분의 x 범위(칸 기준), 한글)
WORDS = [
    ((696, 982, 924, 1020), None, '새 게임'),
    ((962, 150, 1078, 188), None, '불러오기'),
    ((962, 112, 1276, 150), (0, 314), '클래식 모드'),
    ((940, 500, 1256, 540), None, '리파인 모드'),
    ((1244, 416, 1474, 454), None, '게임 종료'),
    ((1244, 906, 1544, 940), (36, 300), '아무 버튼이나'),
    ((940, 540, 1164, 574), (0, 160), '누르세요'),
]
WEIGHT = b'Black'


def font(size):
    f = ImageFont.truetype(FONT, size, index=1)
    f.set_variation_by_name(WEIGHT)
    return f


def word(cell, span, text):
    """칸(RGBA) 안 영어 글자 부분을 지우고 한글을 그린 칸."""
    h, w = cell.shape[:2]
    x0, x1 = span or (0, w)
    al = cell[..., 3]
    ink = al[:, x0:x1] > 60
    ys = np.nonzero(ink.any(1))[0]
    xs = np.nonzero(ink.any(0))[0]
    top, bottom = ys.min(), ys.max() + 1            # 영어 대문자 높이
    left, right = x0 + xs.min(), x0 + xs.max() + 1
    out = cell.copy()
    out[:, x0:x1] = 0
    scale = 4
    cap = (bottom - top) * scale
    img = Image.new('L', (w * scale, h * scale), 0)
    d = ImageDraw.Draw(img)
    f = font(int(cap * 1.15))
    l, t, r, b = d.textbbox((0, 0), text, font=f)
    # 한글 높이를 대문자 높이의 1.1배로 맞추고, 폭이 넘치면 가로로 줄인다
    k = cap * 1.22 / (b - t)
    f = font(max(8, int(cap * 1.15 * k)))
    l, t, r, b = d.textbbox((0, 0), text, font=f)
    glyph = Image.new('L', (r - l + 8, b - t + 8), 0)
    ImageDraw.Draw(glyph).text((4 - l, 4 - t), text, font=f, fill=255)
    room = (x1 - x0) * scale - 4 * scale
    gw = glyph.width if glyph.width <= room else room
    glyph = glyph.resize((gw, glyph.height), Image.LANCZOS)
    cx = (left + right) / 2 * scale if span is None else (x0 + x1) / 2 * scale
    cy = (top + bottom) / 2 * scale
    img.paste(glyph, (int(cx - glyph.width / 2), int(cy - glyph.height / 2)))
    m = np.asarray(img.resize((w, h), Image.LANCZOS))
    region = np.zeros((h, w), bool)
    region[:, x0:x1] = True
    out[..., 3] = np.where(region, m, out[..., 3])
    out[..., :3] = np.where(region[..., None], 255, out[..., :3])
    return out


def patch_title(blob):
    tex = ftex.textures(blob)[2]
    rgba = np.array(ftex.decode(blob, tex))
    changed = np.zeros(rgba.shape[:2], bool)
    for (x0, y0, x1, y1), span, text in WORDS:
        rgba[y0:y1, x0:x1] = word(rgba[y0:y1, x0:x1], span, text)
        changed[y0:y1, x0:x1] = True
    out, _ = patch_ftx.patch(blob, tex, rgba, changed)
    return out


