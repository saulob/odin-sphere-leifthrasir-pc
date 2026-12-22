// The game's text lines that spell a button, or draw a fixed one, where the action's own glyph belongs: the glyph shows
// whatever Button Config gives the action.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace osl {

// Whether the text resource has such lines: Refined's system messages or Classic's.
bool HasPromptText(std::string_view resource);

// Rewrites them in the resource's units, in any language; returns how many units changed.
size_t FixPromptText(std::string_view resource, std::vector<std::string>& units);

} // namespace osl
