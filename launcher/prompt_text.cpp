#include "prompt_text.h"

#include <algorithm>
#include <array>

#include "game_text.h"

namespace osl {
namespace {

constexpr std::string_view kRefined = "msgsheet/SystemMsg.fms", kClassic = "story/sysmsg";

constexpr std::string_view kSquare = "\xe2\x96\xa1", kCross = "\xc3\x97", kOpenWide = "\xef\xbc\x88", kCloseWide = "\xef\xbc\x89";
// The action glyphs of Refined's Button Config.
constexpr std::string_view kAttack = "@#(106)", kJump = "@#(107)", kGuard = "@#(108)", kSkill = "@#(109)", kEvade = "@#(112)";

// The tutorial spells the buttons of its moves inside parentheses. A bare "(square)" is the attack, and a square in a
// later group of that line is the guard.
std::string FixMoveLine(std::string_view line) {
    std::string out;
    size_t depth = 0, group = 0;
    bool attack_named = false;
    for (size_t i = 0; i < line.size();) {
        const std::string_view rest = line.substr(i);
        const size_t open = rest.starts_with("(") ? 1 : rest.starts_with(kOpenWide) ? kOpenWide.size() : 0;
        const size_t close = rest.starts_with(")") ? 1 : rest.starts_with(kCloseWide) ? kCloseWide.size() : 0;
        if (open) {
            out += rest.substr(0, open);
            ++depth;
            group = out.size();
            i += open;
            continue;
        }
        if (close && depth) {
            --depth;
            attack_named = attack_named || std::string_view(out).substr(group) == kAttack;
        } else if (depth && rest.starts_with(kSquare)) {
            out += attack_named ? kGuard : kAttack;
            i += kSquare.size();
            continue;
        } else if (depth && rest.starts_with(kCross)) {
            out += kJump;
            i += kCross.size();
            continue;
        } else if (depth && out.size() == group && rest.starts_with("R1") &&
                   (rest.substr(2).starts_with(")") || rest.substr(2).starts_with(kCloseWide))) {
            out += kEvade;
            i += 2;
            continue;
        }
        out += line[i++];
    }
    return out;
}

size_t FixMoveLines(std::vector<std::string>& units) {
    size_t changed = 0;
    for (std::string& unit : units) {
        if (unit.find('%') != std::string::npos) continue;
        std::string fixed = FixMoveLine(unit);
        if (fixed != unit) {
            unit = std::move(fixed);
            ++changed;
        }
    }
    return changed;
}

// The skill slots' command labels draw a fixed Circle; the game's other command labels draw the Skill button.
size_t FixSkillCommands(std::vector<std::string>& units) {
    constexpr std::array<std::string_view, 4> kCommands = {"@#(0)", "@#(13)@#(0)", "@#(8)@#(0)", "@#(9)@#(0)"};
    const auto first = std::search(units.begin(), units.end(), kCommands.begin(), kCommands.end());
    if (first == units.end()) return 0;
    for (auto unit = first; unit != first + kCommands.size(); ++unit) {
        unit->replace(unit->size() - kCommands[0].size(), kCommands[0].size(), kSkill);
    }
    return kCommands.size();
}

// Outside Japanese, the tutorial shows the Guard glyph (142) for attacking and a fixed Square for guarding.
size_t FixClassicTutorial(std::vector<std::string>& units) {
    constexpr size_t kAttackLine = 1001, kGuardLine = 1006;
    if (units.size() <= kGuardLine) return 0;
    std::string &attack = units[kAttackLine], &guard = units[kGuardLine];
    const size_t wrong = attack.find("@#(142)");
    if (wrong == std::string::npos || attack.find("@#(41)") == std::string::npos ||
        ControlTokens(guard) != std::vector<std::string>{"@#(2)"}) {
        return 0;
    }
    attack.replace(wrong, 7, "@#(140)");
    guard.replace(guard.find("@#(2)"), 5, "@#(142)");
    return 2;
}

} // namespace

bool HasPromptText(std::string_view resource) { return resource == kRefined || resource == kClassic; }

size_t FixPromptText(std::string_view resource, std::vector<std::string>& units) {
    if (resource == kRefined) return FixMoveLines(units) + FixSkillCommands(units);
    return resource == kClassic ? FixClassicTutorial(units) : 0;
}

} // namespace osl
