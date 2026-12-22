#include "prompt_layouts.h"

#include <SDL3/SDL_gamepad.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <optional>

#include "game_text.h"
#include "prompt_text.h"

namespace osl {
namespace {

constexpr std::array<std::string_view, 4> kLayouts = {"Interface.mbs", "GUI/REHD_Interface.mbs", "OnMemory.mbs",
                                                      "OnMemory/REHD_OnMemory.mbs"};

// FMBS sections, by index into the offset table at 0xb0.
struct Section {
    size_t index, record, count_at, count_size;
};
constexpr Section kKeys{4, 16, 0x50, 4}, kLayers{6, 28, 0x62, 2}, kSegments{8, 32, 0x60, 2}, kAnims{9, 48, 0x64, 2},
    kChannels{10, 24, 0x66, 2};
constexpr size_t kHeader = 0x120, kFooter = 16, kSizeBias = 304;
constexpr size_t kAnimName = 16, kAnimNameSize = 24, kAnimChannel = 40, kAnimChannelCount = 42;

template <class T>
T Load(const std::vector<uint8_t>& data, size_t at) {
    T value;
    std::memcpy(&value, data.data() + at, sizeof(value));
    return value;
}

template <class T>
void Store(std::vector<uint8_t>& data, size_t at, T value) {
    std::memcpy(data.data() + at, &value, sizeof(value));
}

// Reads the original layout; every index is checked, so a damaged file throws nothing and changes nothing.
class Layout {
public:
    explicit Layout(const std::vector<uint8_t>& data) : data_(data) {}

    bool Valid() const {
        if (data_.size() < kHeader + kFooter || std::memcmp(data_.data(), "FMBS", 4) != 0 ||
            std::memcmp(data_.data() + data_.size() - kFooter, "FEOC", 4) != 0 ||
            Load<uint32_t>(data_, 4) != data_.size() - kSizeBias) {
            return false;
        }
        for (const Section& s : {kKeys, kLayers, kSegments, kAnims, kChannels}) {
            const uint64_t at = Load<uint64_t>(data_, 0xb0 + 8 * s.index), bytes = Count(s) * s.record;
            if (at < kHeader || at > data_.size() - kFooter || bytes > data_.size() - kFooter - at) return false;
        }
        return true;
    }

    size_t Count(const Section& s) const {
        return s.count_size == 4 ? Load<uint32_t>(data_, s.count_at) : Load<uint16_t>(data_, s.count_at);
    }
    size_t At(const Section& s, size_t i) const { return Load<uint64_t>(data_, 0xb0 + 8 * s.index) + i * s.record; }

    std::string AnimName(size_t anim) const {
        const char* name = reinterpret_cast<const char*>(data_.data() + At(kAnims, anim) + kAnimName);
        return std::string(name, strnlen(name, kAnimNameSize));
    }
    // The segments of each channel of an animation; nothing when an index is out of range.
    std::optional<std::vector<std::vector<size_t>>> Channels(size_t anim) const {
        const size_t first = Load<uint16_t>(data_, At(kAnims, anim) + kAnimChannel);
        const size_t count = data_[At(kAnims, anim) + kAnimChannelCount];
        if (first + count > Count(kChannels)) return std::nullopt;
        std::vector<std::vector<size_t>> channels;
        for (size_t c = first; c < first + count; ++c) {
            const size_t segment = Load<uint16_t>(data_, At(kChannels, c)), segments = Load<uint16_t>(data_, At(kChannels, c) + 2);
            if (segment + segments > Count(kSegments)) return std::nullopt;
            std::vector<size_t>& list = channels.emplace_back();
            for (size_t s = segment; s < segment + segments; ++s) {
                if (LayerOf(s) >= Count(kLayers)) return std::nullopt;
                list.push_back(s);
            }
        }
        return channels;
    }
    size_t LayerOf(size_t segment) const { return Load<uint32_t>(data_, At(kSegments, segment)); }
    uint16_t TransformOf(size_t segment) const { return Load<uint16_t>(data_, At(kSegments, segment) + 4); }
    std::pair<size_t, size_t> KeysOf(size_t layer) const {
        return {Load<uint16_t>(data_, At(kLayers, layer) + 16), Load<uint16_t>(data_, At(kLayers, layer) + 22)};
    }

private:
    const std::vector<uint8_t>& data_;
};

struct ButtonArt {
    int source;
    const char* interface_name;
    const char* memory_name;
};
constexpr ButtonArt kButtonArt[] = {
    {SDL_GAMEPAD_BUTTON_SOUTH, "BUTTON03", "BUTTON_B"},
    {SDL_GAMEPAD_BUTTON_EAST, "BUTTON01", "BUTTON_A"},
    {SDL_GAMEPAD_BUTTON_WEST, "BUTTON02", "BUTTON_Y"},
    {SDL_GAMEPAD_BUTTON_NORTH, "BUTTON00", "BUTTON_X"},
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, "BUTTON07", "BUTTON_L1"},
    {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, "BUTTON08", "BUTTON_R1"},
    {OSL_PAD_SOURCE_LEFT_TRIGGER, "BUTTON52", "BUTTON_L2"},
    {OSL_PAD_SOURCE_RIGHT_TRIGGER, "BUTTON53", "BUTTON_R2"},
    {SDL_GAMEPAD_BUTTON_START, "BUTTON04", "BUTTON_ST"},
    {SDL_GAMEPAD_BUTTON_BACK, "BUTTON05", "BUTTON_SE"},
    {SDL_GAMEPAD_BUTTON_TOUCHPAD, "BUTTON05", "BUTTON_SE"},
    {SDL_GAMEPAD_BUTTON_DPAD_UP, "BUTTON17", "BUTTON_UP"},
    {SDL_GAMEPAD_BUTTON_DPAD_DOWN, "BUTTON18", "BUTTON_DW"},
    {SDL_GAMEPAD_BUTTON_DPAD_LEFT, "BUTTON19", "BUTTON_LE"},
    {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, "BUTTON20", "BUTTON_RI"},
};
// Each interface button has three animations; the game draws the last on PlayStation 4.
constexpr const char* kVariants[] = {"", "_1", "_2"};
constexpr const char* kStickLeft = "BUTTON34";
constexpr const char* kStickRight = "BUTTON41";

const ButtonArt* ArtOf(int source) {
    const auto* it = std::find_if(std::begin(kButtonArt), std::end(kButtonArt), [&](const ButtonArt& a) { return a.source == source; });
    return it == std::end(kButtonArt) ? nullptr : it;
}

class Remapper {
public:
    Remapper(const std::vector<uint8_t>& original, std::vector<uint8_t>& out) : in_(original), original_(original), out_(out) {
        for (size_t i = 0; i < in_.Count(kAnims); ++i) {
            const std::string name = in_.AnimName(i);
            if (name.rfind("BUTTON", 0) == 0) buttons_.emplace(name, i);
        }
    }

    bool Has(const std::string& name) const { return buttons_.count(name) != 0; }

    bool Move(const std::string& target, const std::string& source) {
        const size_t to = buttons_.at(target), from = buttons_.at(source);
        const auto old_layers = EndLayers(to), new_layers = EndLayers(from);
        if (!old_layers || !new_layers) return false;
        CopyAnim(to, from);
        if (Exclusive(old_layers->first, target)) moved_[old_layers->first] = new_layers->first;
        if (Exclusive(old_layers->second, target)) moved_[old_layers->second] = new_layers->second;
        return true;
    }

    // A stick click has no art of its own: the centred stick with its letter is put together in keys that only the
    // unused variants of the moving stick draw.
    bool MoveToStick(const std::string& target, const char* stick, size_t spare_segment) {
        const size_t to = buttons_.at(target);
        if (!Has(std::string(stick) + "_2") || !Has(stick) || !Has(kStickLeft)) return false;
        const size_t moving = buttons_.at(std::string(stick) + "_2"), spare = buttons_.at(stick);
        const auto art = in_.Channels(moving), host = in_.Channels(spare), donor = in_.Channels(buttons_.at(kStickLeft));
        if (!art || !host || !donor || art->size() != 2 || (*art)[0].size() < 2 || (*art)[1].size() < 2 || host->empty() ||
            donor->empty() || (*donor)[0].size() <= spare_segment) {
            return false;
        }
        const size_t body = (*art)[0][1], letter = (*art)[1][1], layer = in_.LayerOf((*donor)[0][spare_segment]);
        const auto [body_key, body_count] = in_.KeysOf(in_.LayerOf(body));
        const auto [letter_key, letter_count] = in_.KeysOf(in_.LayerOf(letter));
        const auto [spare_key, spare_count] = in_.KeysOf(layer);
        const size_t keys = in_.Count(kKeys);
        if (body_count != 2 || letter_count != 1 || spare_count != 3 || body_key + 2 > keys || letter_key + 1 > keys ||
            spare_key + 3 > keys || in_.TransformOf(body) != in_.TransformOf(letter) || !SpareLayer(layer)) {
            return false;
        }
        const auto copy = [&](size_t to_at, size_t from_at, size_t size) {
            std::memcpy(out_.data() + to_at, original_.data() + from_at, size);
        };
        copy(in_.At(kKeys, spare_key), in_.At(kKeys, body_key), 2 * kKeys.record);
        copy(in_.At(kKeys, spare_key + 2), in_.At(kKeys, letter_key), kKeys.record);
        copy(in_.At(kLayers, layer), in_.At(kAnims, moving), kAnimName);
        for (const size_t segment : (*host)[0]) {
            Store<uint32_t>(out_, in_.At(kSegments, segment), static_cast<uint32_t>(layer));
            Store<uint16_t>(out_, in_.At(kSegments, segment) + 4, in_.TransformOf(body));
        }
        const auto old_layers = EndLayers(to);
        if (!old_layers) return false;
        CopyAnim(to, moving);
        copy(in_.At(kAnims, to) + kAnimChannel, in_.At(kAnims, spare) + kAnimChannel, 2);
        out_[in_.At(kAnims, to) + kAnimChannelCount] = 1;
        if (Exclusive(old_layers->first, target)) moved_[old_layers->first] = layer;
        if (Exclusive(old_layers->second, target)) moved_[old_layers->second] = layer;
        return true;
    }

    // The other animations that draw a button inside a bigger picture (Refined's SYPHER_BUTTON_00..04).
    void FollowElsewhere() {
        for (size_t i = 0; i < in_.Count(kAnims); ++i) {
            if (in_.AnimName(i).rfind("BUTTON", 0) == 0) continue;
            const auto channels = in_.Channels(i);
            if (!channels) continue;
            for (const auto& channel : *channels) {
                for (const size_t segment : channel) {
                    const auto it = moved_.find(in_.LayerOf(segment));
                    if (it != moved_.end()) Store<uint32_t>(out_, in_.At(kSegments, segment), static_cast<uint32_t>(it->second));
                }
            }
        }
    }

private:
    // What an animation draws while the button is up and while it is held: its first and last frames.
    std::optional<std::pair<size_t, size_t>> EndLayers(size_t anim) const {
        const auto channels = in_.Channels(anim);
        if (!channels || channels->empty() || (*channels)[0].empty()) return std::nullopt;
        return std::pair(in_.LayerOf((*channels)[0].front()), in_.LayerOf((*channels)[0].back()));
    }
    void CopyAnim(size_t to, size_t from) {
        const size_t to_at = in_.At(kAnims, to), from_at = in_.At(kAnims, from);
        std::memcpy(out_.data() + to_at, original_.data() + from_at, kAnimName);
        std::memcpy(out_.data() + to_at + kAnimChannel, original_.data() + from_at + kAnimChannel, kAnims.record - kAnimChannel);
    }
    // Whether, among the buttons, only variants of `button` draw the layer.
    bool Exclusive(size_t layer, const std::string& button) const {
        const std::string family = button.substr(0, 8);
        return std::none_of(buttons_.begin(), buttons_.end(), [&](const auto& b) {
            return b.first.substr(0, 8) != family && Draws(b.second, layer);
        });
    }
    bool Draws(size_t anim, size_t layer) const {
        const auto channels = in_.Channels(anim);
        if (!channels) return false;
        for (const auto& channel : *channels) {
            for (const size_t segment : channel) {
                if (in_.LayerOf(segment) == layer) return true;
            }
        }
        return false;
    }
    // Only stick animations without a variant suffix draw the layer, and no other layer shares its keys.
    bool SpareLayer(size_t layer) const {
        const auto [key, count] = in_.KeysOf(layer);
        for (size_t l = 0; l < in_.Count(kLayers); ++l) {
            const auto [k, n] = in_.KeysOf(l);
            if (l != layer && n && k < key + count && key < k + n) return false;
        }
        for (size_t i = 0; i < in_.Count(kAnims); ++i) {
            const std::string name = in_.AnimName(i);
            const bool stick = name.size() == 8 && name >= "BUTTON23" && name <= "BUTTON43";
            if (!stick && Draws(i, layer)) return false;
        }
        return true;
    }

    Layout in_;
    const std::vector<uint8_t>& original_;
    std::vector<uint8_t>& out_;
    std::map<std::string, size_t> buttons_;
    std::map<size_t, size_t> moved_; // layer of a rebound button -> layer to draw instead
};

} // namespace

bool IsPromptLayout(std::string_view path) { return std::find(kLayouts.begin(), kLayouts.end(), path) != kLayouts.end(); }

bool RemapPromptLayout(std::vector<uint8_t>& layout, const OslPadMap& map, std::set<std::string>* kept, std::string* error) {
    const auto fail = [&](const std::string& why) {
        if (error) *error = why;
        return false;
    };
    if (!Layout(layout).Valid()) return fail("not a button layout");
    std::vector<uint8_t> out = layout;
    Remapper remapper(layout, out);
    const bool full_set = remapper.Has("BUTTON00_2");
    if (!full_set && !remapper.Has("BUTTON_A")) return fail("no button art");
    for (int action = 0; action < OSL_PAD_COUNT; ++action) {
        const int source = map.source[action];
        const ButtonArt* target = ArtOf(osl_pad_actions[action].default_source);
        if (source == osl_pad_actions[action].default_source || !target) continue;
        const ButtonArt* art = ArtOf(source);
        const bool stick = source == SDL_GAMEPAD_BUTTON_LEFT_STICK || source == SDL_GAMEPAD_BUTTON_RIGHT_STICK;
        if (!art && !(stick && full_set)) {
            if (kept) kept->insert(osl_pad_source_label(source));
            continue;
        }
        if (!full_set) {
            if (!remapper.Has(target->memory_name) || !remapper.Has(art->memory_name) ||
                !remapper.Move(target->memory_name, art->memory_name)) {
                return fail(std::string("no art for ") + target->memory_name);
            }
            continue;
        }
        for (const char* variant : kVariants) {
            const std::string to = std::string(target->interface_name) + variant;
            const bool left = source == SDL_GAMEPAD_BUTTON_LEFT_STICK;
            const bool moved = remapper.Has(to) &&
                               (stick ? remapper.MoveToStick(to, left ? kStickLeft : kStickRight, left ? 0 : 2)
                                      : remapper.Has(art->interface_name + std::string(variant)) &&
                                            remapper.Move(to, art->interface_name + std::string(variant)));
            if (!moved) return fail("no art for " + to);
        }
    }
    remapper.FollowElsewhere();
    layout = std::move(out);
    return true;
}

namespace {

using Replaced = std::vector<std::pair<std::string, ChunkedBytes>>;

// The entry as it is about to be served.
std::vector<uint8_t> CurrentBytes(const CpkArchive& archive, const CpkEntry& entry, const Replaced& replaced, std::string* error) {
    const auto served = std::find_if(replaced.begin(), replaced.end(), [&](const auto& r) { return r.first == entry.path; });
    if (served == replaced.end()) return archive.Read(entry, error);
    std::vector<uint8_t> data;
    for (const SharedBytes& chunk : served->second.chunks) data.insert(data.end(), chunk->begin(), chunk->end());
    return data;
}

void Replace(const std::string& path, std::vector<uint8_t> data, ChunkPool& pool, Replaced& replaced) {
    const auto served = std::find_if(replaced.begin(), replaced.end(), [&](const auto& r) { return r.first == path; });
    if (served != replaced.end()) {
        served->second = pool.Add(std::move(data));
    } else {
        replaced.emplace_back(path, pool.Add(std::move(data)));
    }
}

void AddLayouts(const CpkArchive& archive, const std::string& name, ButtonPrompts& prompts, ChunkPool& pool, Replaced& replaced) {
    for (const std::string_view path : kLayouts) {
        const CpkEntry* entry = archive.Find(path);
        if (!entry) continue;
        std::string error;
        std::vector<uint8_t> data = CurrentBytes(archive, *entry, replaced, &error);
        if (data.empty() || !RemapPromptLayout(data, prompts.map, &prompts.kept, &error)) {
            prompts.problems.push_back(name + ": " + entry->path + ": " + error);
            continue;
        }
        ++prompts.layouts;
        Replace(entry->path, std::move(data), pool, replaced);
    }
}

void AddText(const CpkArchive& archive, const std::string& name, ButtonPrompts& prompts, ChunkPool& pool, Replaced& replaced) {
    for (const CpkEntry& entry : archive.entries()) {
        const std::optional<std::string> resource = TextResourceOf(entry.path);
        if (!resource || !HasPromptText(*resource)) continue;
        std::string error = "not a text resource";
        const std::vector<uint8_t> data = CurrentBytes(archive, entry, replaced, &error);
        std::optional<TextContainer> container = ParseTextContainer(*resource, data);
        if (!container) {
            prompts.problems.push_back(name + ": " + entry.path + ": " + error);
            continue;
        }
        const size_t lines = FixPromptText(*resource, container->units);
        if (!lines) continue;
        prompts.lines += lines;
        Replace(entry.path, BuildTextContainer(*container), pool, replaced);
    }
}

} // namespace

void AddButtonPrompts(const CpkArchive& archive, const std::string& name, ButtonPrompts& prompts, ChunkPool& pool,
                      std::vector<std::pair<std::string, ChunkedBytes>>& replaced) {
    if (osl_pad_changed(&prompts.map)) AddLayouts(archive, name, prompts, pool, replaced);
    AddText(archive, name, prompts, pool, replaced);
}

} // namespace osl
