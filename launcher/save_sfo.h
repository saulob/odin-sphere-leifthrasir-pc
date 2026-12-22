// A bounds-checked reader of PARAM.SFO, enough to name the title a PlayStation save belongs to.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>

namespace osl {

struct SfoInfo {
    std::map<std::string, std::string> text; // string entries by key
};

std::optional<SfoInfo> ParseParamSfo(std::span<const uint8_t> bytes);

// The Title ID an SFO names: SAVEDATA_DIRECTORY on PS3 ("BLUS00000-SAVE"), PARENT_DIRECTORY on Vita ("/PCSE00899"),
// TITLE_ID on PS4.
std::string TitleIdOfSfo(const SfoInfo& sfo);

} // namespace osl
