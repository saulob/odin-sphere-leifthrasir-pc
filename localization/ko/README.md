# Korean

Korean (`text_language=korean`) is a Menu & Subtitles language of the Japanese build (CUSA01290). Its text is the
official Korean release's (PlayStation Vita, PCSH00218), matched record by record to the Japanese slot; the few records
that release lacks (the boot notice, some item descriptions, Archive pages, a few story lines and the staff roll's
character names) are translated for this port from the Japanese (`port.json`). The launcher stays in English.

The PS4 Asian release (CUSA03873) ships Korean archives of its own and offers Korean natively; this page is about the
Japanese build, which does not.

## How it is served

The game runs in the Japanese slot; when it reads its archives the port serves translated copies of that slot's text
(`launcher/game_translation.h`, `runtime_file_overlay` in `src/runtime_file.c`). The archives on disk are never
written. Each Korean record is bound to the SHA-256 (first 16 hex digits) of the Japanese record it replaces, as the
game stores it (UTF-8 for the message sheets, Shift-JIS for the story files): a record whose installed Japanese differs
keeps the game's text, and the run log counts why.

The Japanese fonts cannot be grown: the engine loads each `.ftx` into a buffer of its original size. Korean therefore
borrows kanji cells. `font/kanji.json` lists, per executable, the kanji that every text font descriptor holding kanji
shares at the same atlas cell, with their Shift-JIS codes. At start the launcher draws syllable *i* of
`font/hangul.glyphs.z` into the cell of kanji *i* of every atlas of those fonts (`HD_font_a`, `HD_font_b`), scaled to
the cells' own ink box and in the font's own style (white fill with an alpha outline, or alpha only), and serves the
Korean with each syllable written as that kanji (its code point in the message sheets, its Shift-JIS code in the story
files). Japanese records left as they are would show Hangul in place of those kanji, so every Japanese record the game
reads is translated. An atlas or executable whose fingerprint differs leaves Korean unavailable and is logged.

| Build | Records in Korean | Syllables |
| --- | --- | --- |
| CUSA01290 1.02 Japan | every Japanese record the game reads (the rest are names, symbols and controller marks) | 1,795 kanji cells available |
| CUSA01290 1.00 Japan | not offered: `font/kanji.json` knows 1.02 only | - |

## Contents

| Path | Contents |
| --- | --- |
| `sheets/msgsheet.json`, `story.json`, `archive.json`, `credits.json` | `{"at": "<resource>#<record>", "jp": [<SHA-256 prefixes of the Japanese record>], "ko": <Korean>}` |
| `port.json` | The port's own translations of the records the Korean release lacks, in the same form; merged into the sheets |
| `font/hangul.glyphs.z` | The syllables the sheets use, rendered from Noto Sans CJK KR Bold (SIL Open Font License 1.1): fill and outline masks per syllable |
| `font/kanji.json` | Per executable: the kanji cells Korean is drawn into |

## Regenerating

`scripts/localization/korean.py` needs the decrypted Vita Korean archives and a prepared Japanese game:

```
python scripts/localization/korean.py sheets <folder with the Vita's Odin2_*_KO.CPK>
python scripts/localization/korean.py font
python scripts/localization/korean.py kanji
python scripts/localization/korean.py validate
```

## Not translated

- Baked art: the title menu, stage cards, chapter titles and other painted text stay as the Japanese build ships them.
- The launcher and the port's own screens are in English.
