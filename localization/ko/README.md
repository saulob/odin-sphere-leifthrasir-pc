# Korean

Korean (`text_language=korean`) is a Menu & Subtitles language of the Japanese build (CUSA01290 1.02). Its text is the
official Korean release's (PlayStation Vita, PCSH00218), matched record by record to the Japanese slot; the records that
release lacks or leaves blank (some item descriptions, Archive pages, a few story and system lines, the staff roll's
character names) are translated for this port from the Japanese (`port.json`). The launcher stays in English.

The PS4 Asian release (CUSA03873) ships Korean archives of its own and offers Korean natively; this page is about the
Japanese build, which does not.

## Text

The game runs in the Japanese slot; when it reads its archives the port serves translated copies of that slot's text
(`launcher/game_translation.h`, `runtime_file_overlay` in `src/runtime_file.c`). The archives on disk are never
written. Each Korean record is bound to the SHA-256 (first 16 hex digits) of the Japanese record it replaces, as the
game stores it (UTF-8 for the message sheets, Shift-JIS for the story files): a record whose installed Japanese differs
keeps the game's text, and the run log counts why. Where the Vita and the PS4 differ only in control codes (the number
emphasis `@Z ... @/Z`, a story pause, Archive line offsets) the Vita's wording is kept with the PS4's codes.

## Fonts

The Japanese fonts cannot be grown: the engine loads each `.ftx` into a buffer of its original size. Korean therefore
borrows kanji cells. `font/kanji.json` lists, per executable, the kanji that every text font descriptor holding kanji
and the dialogue font share, with their atlas cells and Shift-JIS codes. At start the launcher draws syllable *i* of
`font/hangul.glyphs.z` (Noto Sans CJK KR Bold, SIL Open Font License 1.1) into the cell of kanji *i*:

- `HD_font_a`, `HD_font_b` (BOOT): menus and system text, scaled to the cells' own ink box and in the font's own style
  (white fill with an alpha outline, or alpha only);
- `OnMemory/HD_Font.ftx` (Refined) and `Font.ftx` (Classic), the dialogue balloon font: one 4096 x 4096 texture with two
  faces side by side, each 51 x 78 cells of 40 x 52 pixels on two pages of 39 rows, in Shift-JIS order.

The served text writes each syllable as that kanji (its code point in the message sheets, its Shift-JIS code in the
story files). Japanese records left as they are would show Hangul in place of those kanji, so every Japanese record
the game reads is translated. An atlas or executable whose fingerprint differs leaves Korean unavailable and is logged.

## Art

`visual/*.oslv` are visual deltas (`scripts/localization/oslv.py`), each laid on whole or not at all within an
archive, and only with Korean text:

| Delta | What |
| --- | --- |
| `prologues-ko.oslv` | The chapter prologue pages (`GUI/REHD_Installation.mbs` + `GUI/HD_Installation.ftx`, Classic `Installation.mbs` + `Installation.ftx`): every poem line of the Japanese layout shows the official Korean line art of the Vita, upscaled with Real-ESRGAN (anime model) and packed into the Japanese atlas; position, timing, glow copies and wipes are the Japanese layout's. Book titles stay in English, as in every release |
| `stage-cards-ko.oslv` | The 61 stage and location cards (`GUI/HD_StageNameNN.ftx`, Classic `StageNameNN.ftx`) with the official card names (`visual/cards.tsv`, from the Korean release's own list) redrawn in Noto Serif CJK KR Black in their blue, parchment and rotated renderings; and the chapter and act glyphs 序章終第幕 of the card packs and of Classic `Interface.ftx` as 서장, 종장, 제N장, N막 |
| `interface-ko.oslv` | The same chapter and act glyphs in the Refined interface atlas (`GUI/HD_Interface.ftx`) |
| `title-ko.oslv` | The title menu rows (새 게임, 불러오기, 클래식 모드, 리파인 모드, 게임 종료, 아무 버튼이나 누르세요) over the art the Exit Game layer leaves |

Art every release shows in English (the HUD and menu words, Bookshelf, Skill screen, kitchen, ending) stays as it is.

## Contents

| Path | Contents |
| --- | --- |
| `sheets/msgsheet.json`, `story.json`, `archive.json`, `credits.json` | `{"at": "<resource>#<record>", "jp": [<SHA-256 prefixes of the Japanese record>], "ko": <Korean>}` |
| `port.json` | The port's own translations, in the same form; merged into the sheets |
| `font/hangul.glyphs.z` | The syllables the sheets use: fill and outline masks per syllable |
| `font/kanji.json` | Per executable: the kanji cells Korean is drawn into, and the dialogue font's grid and files |
| `visual/*.oslv`, `visual/cards.tsv` | The art above, and the card names |

## Regenerating

`scripts/localization/korean.py` needs the decrypted Vita Korean archives (`Odin2_*_KO.CPK`) and a prepared Japanese
1.02 game; `art` also needs Real-ESRGAN (`realesrgan-ncnn-vulkan`), OpenCV and the Noto Serif CJK KR font, and its
title rows need title files that carry the Exit Game layer:

```
python scripts/localization/korean.py sheets <folder with the Vita's Odin2_*_KO.CPK>
python scripts/localization/korean.py font
python scripts/localization/korean.py kanji
python scripts/localization/korean.py validate
python scripts/localization/korean.py art <folder> --game <prepared CUSA01290-1.02> --upscaler <realesrgan-ncnn-vulkan>
```

## Not translated

- The manual pages (`Other/HD_Mxx.ftx`), as for every port language.
- Japan 1.00: `font/kanji.json` knows 1.02 only.
