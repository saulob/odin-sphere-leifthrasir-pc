// Makes the game's button prompts show what the player presses, in memory only: the layouts draw the controller button
// bound to each PlayStation button (osl_pad.h), so the PlayStation and the Xbox art both follow, and the text lines that
// name a fixed button draw the action's own glyph (prompt_text.h).
#pragma once

#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cpk_patch.h"
#include "osl_pad.h"

namespace osl {

// Whether the archive entry is a layout that holds button art.
bool IsPromptLayout(std::string_view path);

// Points the buttons of an FMBS layout at the art of the buttons that press them, in place: the size never changes.
// Sources without art (paddles, extra buttons) keep the PlayStation button's own and are added to `kept`. False with
// `error` set and the layout unchanged when it is not the layout expected.
bool RemapPromptLayout(std::vector<uint8_t>& layout, const OslPadMap& map, std::set<std::string>* kept, std::string* error);

struct ButtonPrompts {
    OslPadMap map{};
    size_t layouts = 0;                // layouts redrawn for the bindings
    size_t lines = 0;                  // text lines given the action's glyph
    std::set<std::string> kept;        // sources without art
    std::vector<std::string> problems; // entries left as they are, and why
};

// Adds the archive's changed prompt entries to the entries about to be served; one already replaced there is changed as
// replaced.
void AddButtonPrompts(const CpkArchive& archive, const std::string& name, ButtonPrompts& prompts, ChunkPool& pool,
                      std::vector<std::pair<std::string, ChunkedBytes>>& replaced);

} // namespace osl
