// Portuguese letters drawn into the player's own font atlases (HD_font_*.ftx) for the port's Portuguese (Brazil) slot:
// a base letter of the atlas with a mark taken from the font's own accented letters or punctuation, written into a
// free cell. scripts/localization/glyphs.py records the cells per executable (localization/pt-BR/font/glyphs.json).
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace osl {

struct GlyphRecipe {
    uint32_t code = 0;
    int cell = 0;        // where the letter is drawn
    int base_cell = 0;   // the letter without its mark
    std::string mark;    // acute, grave, circumflex, tilde, diaeresis, cedilla
    int donor_cell = -1, donor_base_cell = -1; // a letter of the font with the same mark, and its base
    int punctuation_cell = -1;                 // otherwise the font's own mark glyph
    uint32_t base = 0; // the base letter's code
    bool capital = false, dotless = false;
};

struct AtlasGeometry {
    int textures = 1, cell = 0, cols = 0, rows = 0;
    // A grid of cell x cell_h cells starting at origin_x (the dialogue font's two faces sit side by side); cell_h 0 is
    // a square cell. With page_rows, every page_rows rows start a new page page_height pixels below the last.
    int cell_h = 0, origin_x = 0, page_rows = 0, page_height = 0;
    int height() const { return cell_h ? cell_h : cell; }
    int RowY(int row) const {
        return page_rows > 0 ? row / page_rows * page_height + row % page_rows * height() : row * height();
    }
};

// An RGBA cell, cell x cell pixels.
struct GlyphCell {
    int size = 0;
    std::vector<uint8_t> rgba;
    int Alpha(int x, int y) const { return x < 0 || y < 0 || x >= size || y >= size ? 0 : rgba[(size_t(y) * size + x) * 4 + 3]; }
};

// Draws every recipe into `pack`, an FTEX pack of BC3 Thin_1dThin textures laid out as `geometry`. Fails, leaving the
// pack unchanged, when a target cell holds ink or a block it touches belongs to another glyph, or a source is empty.
bool ComposeGlyphs(std::vector<uint8_t>& pack, const AtlasGeometry& geometry, const std::vector<GlyphRecipe>& recipes,
                   std::string* error);

std::optional<GlyphCell> ReadGlyphCell(const std::vector<uint8_t>& pack, const AtlasGeometry& geometry, int cell);
// Byte offsets in the pack of the 16-byte blocks a cell touches.
std::vector<size_t> GlyphCellBlocks(const std::vector<uint8_t>& pack, const AtlasGeometry& geometry, int cell);

// Korean: the syllables of localization/ko/font/hangul.glyphs.z (scripts/localization/korean.py), a white fill and an
// outline mask per syllable on a fixed em box of a `cell` x `cell` source.
struct HangulGlyphs {
    struct Glyph {
        uint32_t code = 0;
        int left = 0, width = 0; // the ink columns in the source cell
    };
    int cell = 0, em_top = 0, em_bottom = 0;
    std::vector<Glyph> glyphs;
    std::vector<uint8_t> fill, outline; // glyphs.size() * cell * cell each
};
std::optional<HangulGlyphs> ParseHangulGlyphs(std::span<const uint8_t> file, std::string* error = nullptr);

// Draws syllable i into atlas cell cells[i] in place of the kanji there, scaled and placed to the kanji's own median
// ink box and in their style: a white fill with a dark outline, or a white glyph in alpha alone. Fails, leaving the
// pack unchanged, when the pack is not a BC3 font of `geometry` or a cell is outside it.
bool ComposeHangul(std::vector<uint8_t>& pack, const AtlasGeometry& geometry, const std::vector<int>& cells,
                   const HangulGlyphs& glyphs, std::string* error);

} // namespace osl
