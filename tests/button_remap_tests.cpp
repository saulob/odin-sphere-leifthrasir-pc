// Controller remapping (osl-tests --controls): Evade's button list, the button prompts after a rebinding, and the chain
// from an action through the PlayStation button to the controller button and the picture drawn for it. The local builds'
// own code and layouts are used where present; a build without files is reported, never passed.
#include "button_remap_tests.h"

#include <SDL3/SDL_gamepad.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#undef interface
#else
#include <sys/mman.h>
#endif

#include "controller_prompts.h"
#include "game_profile.h"
#include "game_text.h"
#include "game_translation.h"
#include "options.h"
#include "osl_button_config.h"
#include "osl_pad.h"
#include "prompt_layouts.h"
#include "prompt_text.h"
#include "settings.h"

namespace fs = std::filesystem;
using namespace osl;

namespace {

std::atomic<int> g_checks{0}, g_failures{0};

#define CHECK(condition)                                                          \
    do {                                                                          \
        ++g_checks;                                                               \
        if (!(condition)) {                                                       \
            ++g_failures;                                                         \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);      \
        }                                                                         \
    } while (0)

using Bytes = std::vector<uint8_t>;
using Sysv3 = __attribute__((sysv_abi)) int64_t (*)(const void*, const void*, const void*);

template <class T>
T Get(const Bytes& b, size_t at) {
    T v;
    std::memcpy(&v, b.data() + at, sizeof(v));
    return v;
}
template <class T>
void Put(Bytes& b, size_t at, T v) {
    std::memcpy(b.data() + at, &v, sizeof(v));
}

Bytes ReadAll(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(in), {});
}

// The memory image of a build's boot.bin (launcher/boot_image.cpp), as the loader patches it; empty when absent.
Bytes BootImage(const GameBuild& build) {
    const Bytes file = ReadAll(fs::path(OSL_SOURCE_DIR) / "build" / "image" / build.folder / "boot.bin");
    if (file.size() < 128 || std::memcmp(file.data(), "OSLBOOT1", 8) != 0) return {};
    const uint64_t size = Get<uint64_t>(file, 8);
    return size < file.size() ? Bytes(file.end() - static_cast<std::ptrdiff_t>(size), file.end()) : Bytes{};
}

class ExecutableMemory {
public:
    explicit ExecutableMemory(size_t size) : size_(size) {
#ifdef _WIN32
        data_ = static_cast<uint8_t*>(VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
#else
        void* m = mmap(nullptr, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        data_ = m == MAP_FAILED ? nullptr : static_cast<uint8_t*>(m);
#endif
    }
    ~ExecutableMemory() {
#ifdef _WIN32
        if (data_) VirtualFree(data_, 0, MEM_RELEASE);
#else
        if (data_) munmap(data_, size_);
#endif
    }
    ExecutableMemory(const ExecutableMemory&) = delete;
    ExecutableMemory& operator=(const ExecutableMemory&) = delete;
    uint8_t* data() const { return data_; }
    void Write(size_t at, const void* bytes, size_t size) const {
        std::memcpy(data_ + at, bytes, size);
#ifdef _WIN32
        FlushInstructionCache(GetCurrentProcess(), data_ + at, size);
#endif
    }

private:
    uint8_t* data_ = nullptr;
    [[maybe_unused]] size_t size_;
};

// ---------------------------------------------------------------- the game's codes

enum Action { kAttack, kJump, kSkill, kGuard, kBerserk, kEvade, kAbsorb, kRelease, kItemRing, kSkillList, kAreaMap, kActions };
constexpr int8_t kDefaults[kActions] = {2, 1, 0, 0x16, 0xb, 5, 0x12, 0x18, 3, 4, 0x15};
constexpr int kCodes = 26;
// The PlayStation button of the button codes 0..7.
constexpr OslPadAction kButtonOfCode[8] = {OSL_PAD_CIRCLE, OSL_PAD_CROSS, OSL_PAD_SQUARE, OSL_PAD_TRIANGLE,
                                           OSL_PAD_L1,     OSL_PAD_R1,    OSL_PAD_L2,     OSL_PAD_R2};
// The interface animation that draws each PlayStation button on PlayStation 4.
const char* const kPictureOf[OSL_PAD_COUNT] = {
    "BUTTON03_2", "BUTTON01_2", "BUTTON02_2", "BUTTON00_2", "BUTTON07_2", "BUTTON08_2", "BUTTON52_2", "BUTTON53_2",
    "",           "",           "BUTTON04_2", "BUTTON05_2", "BUTTON17_2", "BUTTON18_2", "BUTTON19_2", "BUTTON20_2"};

// ---------------------------------------------------------------- Button Config selector

constexpr size_t kSelectorSize = 0x99, kListInSelector = 0x6d, kTableLoadBefore = 0x1a;

// Runs the game's own selector: the code it settles on after one step from `code` in `direction` on `action`'s row.
class Selector {
public:
    Selector(const Bytes& image, uint64_t list) : memory_(0x3000) {
        const size_t start = list - kListInSelector;
        const size_t table = start - kTableLoadBefore + 7 + Get<int32_t>(image, start - kTableLoadBefore + 3);
        const size_t span = table + 4 * kActions - start;
        ok_ = memory_.data() && table > start && span < 0x1000;
        if (!ok_) return;
        memory_.Write(kCode, image.data() + start, span);
        const uint8_t ret = 0xc3;
        memory_.Write(kCode + kSelectorSize, &ret, 1);
        // push rbx; mov ecx,[rdi]; mov eax,[rdi+4]; mov esi,[rdi+8]; mov r8,rdi; lea rdi,[table]; call selector; pop rbx; ret
        Bytes entry = {0x53, 0x8b, 0x0f, 0x8b, 0x47, 0x04, 0x8b, 0x77, 0x08, 0x49, 0x89, 0xf8, 0x48, 0x8d, 0x3d, 0, 0, 0, 0,
                       0xe8, 0, 0, 0, 0, 0x5b, 0xc3};
        Put<int32_t>(entry, 15, static_cast<int32_t>(kCode + (table - start)) - 19);
        Put<int32_t>(entry, 20, static_cast<int32_t>(kCode) - 24);
        memory_.Write(0, entry.data(), entry.size());
    }
    bool ok() const { return ok_; }
    int Step(int action, int code, int direction) const {
        int32_t row[3] = {code, direction, action};
        reinterpret_cast<Sysv3>(memory_.data())(row, nullptr, nullptr);
        return row[0];
    }
    // Every code the row can be set to.
    std::set<int> Codes(int action) const {
        std::set<int> codes;
        for (int code = 0; code < kCodes; ++code) codes.insert(Step(action, code, 1));
        return codes;
    }

private:
    static constexpr size_t kCode = 0x100;
    ExecutableMemory memory_;
    bool ok_ = false;
};

std::set<int> Range(int first, int last) {
    std::set<int> r;
    for (int i = first; i <= last; ++i) r.insert(i);
    return r;
}

void CheckEvadeList(Bytes image, const char* label) {
    char error[160] = "";
    const Bytes before = image;
    const uint64_t list = osl_find_evade_buttons(image.data(), image.size(), error, sizeof(error));
    CHECK(list != 0);
    if (!list) {
        std::printf("  %s: %s\n", label, error);
        return;
    }
    const Selector original(before, list);
    CHECK(osl_apply_evade_buttons(image.data(), image.size(), error, sizeof(error)) == 1);
    const Selector widened(image, list);
    CHECK(original.ok() && widened.ok());
    if (!original.ok() || !widened.ok()) return;

    CHECK(original.Codes(kEvade) == Range(4, 7));
    CHECK(widened.Codes(kEvade) == Range(0, 7));
    CHECK(original.Step(kEvade, 7, 1) == 4 && widened.Step(kEvade, 7, 1) == 0 && widened.Step(kEvade, 0, -1) == 7);
    for (int action = 0; action < kActions; ++action) {
        if (action == kEvade) continue;
        for (int code = 0; code < kCodes; ++code) {
            CHECK(original.Step(action, code, 1) == widened.Step(action, code, 1));
            CHECK(original.Step(action, code, -1) == widened.Step(action, code, -1));
        }
    }
    CHECK(original.Codes(kAttack) == Range(0, 5) && original.Codes(kJump) == Range(0, 5) && original.Codes(kSkill) == Range(0, 7));

    size_t changed = 0;
    for (size_t i = 0; i < image.size(); ++i) changed += image[i] != before[i];
    CHECK(changed == 1 && before[list] == OSL_EVADE_BUTTONS_ORIGINAL && image[list] == OSL_EVADE_BUTTONS_WIDENED);
    // A second call finds a changed selector and leaves it.
    const Bytes once = image;
    CHECK(osl_apply_evade_buttons(image.data(), image.size(), error, sizeof(error)) == 0 && image == once);
}

// The selector and its jump table in an otherwise empty image.
Bytes SyntheticMenu() {
    static const uint8_t selector[kSelectorSize] = {
        0x01, 0xc1, 0x83, 0xf9, 0x1a, 0x72, 0x1a, 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00, 0x89, 0xca, 0xc1, 0xfa, 0x1f,
        0x83, 0xe2, 0x34, 0x8d, 0x4c, 0x0a, 0xe6, 0x83, 0xf9, 0x19, 0x77, 0xef, 0xbb, 0x01, 0x00, 0x00, 0x00, 0x89, 0xf2, 0xd3, 0xe3,
        0x83, 0xfe, 0x0a, 0x77, 0xd1, 0x48, 0x63, 0x14, 0x97, 0x48, 0x01, 0xfa, 0xff, 0xe2, 0xf7, 0xc3, 0xff, 0x00, 0x20, 0x00, 0x74,
        0xc0, 0xeb, 0x54, 0x83, 0xf9, 0x05, 0x77, 0xb9, 0xeb, 0x4d, 0x83, 0xf9, 0x06, 0x73, 0xb2, 0xeb, 0x46, 0x83, 0xf9, 0x08, 0x73,
        0xab, 0xeb, 0x3f, 0xf7, 0xc3, 0x00, 0xe0, 0x5f, 0x00, 0x74, 0xa1, 0xeb, 0x35, 0xf7, 0xc3, 0x00, 0x1f, 0x1e, 0x00, 0x74, 0x97,
        0xeb, 0x2b, 0xf6, 0xc3, 0xf0, 0x74, 0x90, 0xeb, 0x24, 0xf7, 0xc3, 0x00, 0xe0, 0x9f, 0x00, 0x74, 0x86, 0xeb, 0x1a, 0xf7, 0xc3,
        0x00, 0xe0, 0x1f, 0x01, 0x0f, 0x84, 0x78, 0xff, 0xff, 0xff, 0xeb, 0x0c, 0xf7, 0xc3, 0xf0, 0x00, 0x20, 0x00, 0x0f, 0x84, 0x6a,
        0xff, 0xff, 0xff, 0x41, 0x89, 0x08};
    static const int32_t rows[kActions] = {-638, -631, -624, -617, -607, -597, -590, -580, -648, -648, -566};
    constexpr size_t kStart = 0x750, kTable = kStart + 0x2c0;
    Bytes image(0x1000, 0xcc);
    const uint8_t load[] = {0x48, 0x8d, 0x3d};
    std::copy(std::begin(load), std::end(load), image.begin() + kStart - kTableLoadBefore);
    Put<int32_t>(image, kStart - kTableLoadBefore + 3, static_cast<int32_t>(kTable - (kStart - kTableLoadBefore + 7)));
    std::copy(std::begin(selector), std::end(selector), image.begin() + kStart);
    std::memcpy(image.data() + kTable, rows, sizeof(rows));
    return image;
}

void TestEvadeList() {
    const Bytes menu = SyntheticMenu();
    CheckEvadeList(menu, "synthetic menu");

    const auto refuses = [](Bytes image) {
        const Bytes before = image;
        char error[160] = "";
        CHECK(osl_apply_evade_buttons(image.data(), image.size(), error, sizeof(error)) == 0 && error[0] && image == before);
    };
    refuses({});
    refuses(Bytes(0x1000, 0));
    refuses(Bytes(menu.begin(), menu.begin() + 0x750 + kSelectorSize - 1));
    refuses(Bytes(menu.begin(), menu.begin() + 0x750 + 0x2c0 + 20));
    for (const size_t at : {size_t(0x750), size_t(0x750 + kListInSelector), size_t(0x750 + kSelectorSize - 1),
                            size_t(0x750 - kTableLoadBefore), size_t(0x750 + 0x2c0 + 4 * kEvade)}) {
        Bytes other = menu;
        other[at] ^= 0x01;
        refuses(other);
    }
    Bytes twice = menu;
    twice.insert(twice.end(), menu.begin(), menu.end());
    refuses(twice);
}

// ---------------------------------------------------------------- the game's own prompt and conflict code

struct Signature {
    const char* text;
    std::optional<uint64_t> Find(const Bytes& image) const {
        std::vector<int> want;
        for (const char* p = text; *p; p += *p == ' ' ? 1 : 2) {
            if (*p != ' ') want.push_back(*p == '?' ? -1 : static_cast<int>(std::strtol(std::string(p, 2).c_str(), nullptr, 16)));
        }
        std::optional<uint64_t> found;
        for (size_t at = 0; at + want.size() <= image.size(); ++at) {
            if (image[at] != want[0] || image[at + 1] != want[1] || image[at + 2] != want[2]) continue;
            size_t i = 3;
            while (i < want.size() && (want[i] < 0 || image[at + i] == want[i])) ++i;
            if (i < want.size()) continue;
            if (found) return std::nullopt;
            found = at;
        }
        return found;
    }
};
// The Refined glyph lookup, Button Config's conflict check, a code's button and the settings getter.
constexpr Signature kGlyph{"55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec 58 48 8b 1d ?? ?? ?? ?? 41 89 f7 49 89 d6 49 89 fc 45 85 ff 48 8b 03"};
constexpr Signature kConflict{"55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec 38 49 89 fc 48 89 75 c8 48 ba ab aa aa aa aa aa aa aa 49 8b 44 24 10"};
constexpr Signature kCodeToButton{"83 ff 15 77 0e 48 63 c7 48 8d 0d ?? ?? ?? ?? 8b 04 81 c3 b8 ff ff ff ff c3"};
constexpr Signature kSettings{"48 8d 05 ?? ?? ?? ?? 48 8b 00 48 8b b8 88 01 00 00 e9 ?? ?? ?? ??"};
// The Confirm and Back glyphs' read of the system's enter button; the Japanese builds have none.
constexpr Signature kEnterButton{"48 8d 05 ?? ?? ?? ?? b9 06 00 00 00 48 8b 00 83 b8 28 01 00 00 00"};
constexpr size_t kConfigInSettings = 0x18464 + 0x40, kGlyphGlobal = 0x14, kGlyphFloatCall = 0x48;

class RefinedCode {
public:
    explicit RefinedCode(const Bytes& image) : memory_(image.size() + 0x10000), settings_(0x19000), object_(0x400) {
        const auto glyph = kGlyph.Find(image), conflict = kConflict.Find(image), code = kCodeToButton.Find(image), settings = kSettings.Find(image);
        if (!memory_.data() || !glyph || !conflict || !code || !settings || image[*glyph + kGlyphFloatCall] != 0xe8) return;
        glyph_ = *glyph, conflict_ = *conflict, code_ = *code;
        memory_.Write(0, image.data(), image.size());
        // The lookup reads its guard value, a few layout numbers, its object's glyph count and the settings: all provided here.
        static const uint64_t guard = 0;
        const uint64_t* guard_at = &guard;
        const size_t global = *glyph + kGlyphGlobal + 4 + Get<int32_t>(image, *glyph + kGlyphGlobal);
        const Bytes lookup(image.begin() + static_cast<std::ptrdiff_t>(*glyph), image.begin() + static_cast<std::ptrdiff_t>(std::min(image.size(), *glyph + 0x900)));
        if (const auto enter = kEnterButton.Find(lookup)) {
            static const uint8_t system[0x200] = {};
            const uint8_t* system_at = system;
            const size_t pointer = *glyph + *enter + 7 + Get<int32_t>(lookup, *enter + 3);
            if (pointer + 8 > image.size()) return;
            memory_.Write(pointer, &system_at, sizeof(system_at));
        }
        const uint8_t zero_float[] = {0xc5, 0xf8, 0x57, 0xc0, 0xc3};
        const size_t number = *glyph + kGlyphFloatCall + 5 + Get<int32_t>(image, *glyph + kGlyphFloatCall + 1);
        if (global + 8 > image.size() || number + 8 > image.size()) return;
        memory_.Write(global, &guard_at, sizeof(guard_at));
        memory_.Write(number, zero_float, sizeof(zero_float));
        Bytes getter = {0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xc3};
        Put<uint64_t>(getter, 2, reinterpret_cast<uint64_t>(settings_.data()));
        memory_.Write(*settings, getter.data(), getter.size());
        const uint8_t count[] = {0xb8, 0xff, 0xff, 0x00, 0x00, 0xc3};
        memory_.Write(image.size() + 0x100, count, sizeof(count));
        table_ = reinterpret_cast<uint64_t>(memory_.data() + image.size() + 0x100);
        Put<uint64_t>(object_, 0, reinterpret_cast<uint64_t>(&table_));
        ok_ = true;
    }
    bool ok() const { return ok_; }
    // The animation the Classic engine draws for a text glyph, with its Button Config item holding `value`.
    int Classic(int glyph, int value) {
        std::fill(classic_values_.begin(), classic_values_.end(), 0);
        if (glyph >= kClassicGlyphs) classic_values_[kClassicKey + glyph] = value;
        return static_cast<int>(reinterpret_cast<__attribute__((sysv_abi)) uint64_t (*)(int)>(memory_.data() + thunk_)(glyph) & 0xffffffffu);
    }
    // Runs the drawing pass's own switch: from its first test to where every case meets.
    bool PrepareClassic(const Bytes& image) {
        static const uint8_t lookup[] = {0x81, 0xc6, 0x42, 0x01, 0x00, 0x00, 0x48, 0x83, 0xc7, 0x10};
        const auto last = std::find_end(image.begin(), image.end(), std::begin(lookup), std::end(lookup));
        if (last == image.end()) return false;
        size_t entry = static_cast<size_t>(last - image.begin());
        const size_t lowest = entry - 80;
        while (entry > lowest && Get<uint32_t>(image, entry) != 0x008cfe81u) --entry;
        if (entry == lowest || image[entry + 6] != 0x0f || image[entry + 7] != 0x8c || image[entry + 12] != 0x48 || image[entry + 13] != 0x8d) return false;
        const size_t fixed = entry + 12 + Get<int32_t>(image, entry + 8);
        if (fixed + 19 > image.size() || image[fixed] != 0x48 || image[fixed + 1] != 0x63 || image[fixed + 14] != 0xe9) return false;
        const size_t meet = fixed + 19 + Get<int32_t>(image, fixed + 15);
        const size_t global = entry + 19 + Get<int32_t>(image, entry + 15);
        if (meet + 5 > image.size() || global + 8 > image.size()) return false;

        uint8_t* const object = classic_object_.data();
        uint8_t* const config = classic_config_.data();
        const uint8_t* object_at = object;
        const uint8_t* config_at = config;
        const int32_t* values_at = classic_values_.data();
        const uint32_t count = static_cast<uint32_t>(classic_values_.size());
        std::memcpy(object + 0xc8, &config_at, sizeof(config_at));
        std::memcpy(config + 0x10, &values_at, sizeof(values_at));
        std::memcpy(config + 0x18, &count, sizeof(count));
        memory_.Write(global, &object_at, sizeof(object_at));

        thunk_ = image.size() + 0x400;
        const size_t leave = image.size() + 0x480;
        // push rbx, rbp, r12-r15; sub rsp,0x1008; lea rbp,[rsp+0x800]; mov esi,edi; jmp entry
        Bytes thunk = {0x53, 0x55, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xec, 0x08, 0x10, 0, 0,
                       0x48, 0x8d, 0xac, 0x24, 0, 0x08, 0, 0, 0x89, 0xfe, 0xe9, 0, 0, 0, 0};
        Put<int32_t>(thunk, thunk.size() - 4, static_cast<int32_t>(entry - (thunk_ + thunk.size())));
        const uint8_t epilogue[] = {0x48, 0x81, 0xc4, 0x08, 0x10, 0, 0, 0x41, 0x5f, 0x41, 0x5e, 0x41, 0x5d, 0x41, 0x5c, 0x5d, 0x5b, 0xc3};
        Bytes jump = {0xe9, 0, 0, 0, 0};
        Put<int32_t>(jump, 1, static_cast<int32_t>(leave - (meet + 5)));
        memory_.Write(thunk_, thunk.data(), thunk.size());
        memory_.Write(leave, epilogue, sizeof(epilogue));
        memory_.Write(meet, jump.data(), jump.size());
        return true;
    }
    int Picture(int glyph, const int8_t* config) {
        std::memcpy(settings_.data() + kConfigInSettings, config, kActions);
        alignas(16) int32_t out[64] = {};
        reinterpret_cast<__attribute__((sysv_abi)) int (*)(void*, int, void*)>(memory_.data() + glyph_)(object_.data(), glyph, out);
        return out[0];
    }
    int Conflict(const int8_t* config, int action) {
        int32_t rows[kActions][3];
        for (int i = 0; i < kActions; ++i) rows[i][0] = i, rows[i][1] = config[i], rows[i][2] = 0;
        const void* list[4] = {nullptr, rows, rows + kActions, rows + kActions};
        return reinterpret_cast<__attribute__((sysv_abi)) int (*)(void*, void*)>(memory_.data() + conflict_)(list, rows[action]);
    }
    int Button(int code) const {
        return reinterpret_cast<__attribute__((sysv_abi)) int (*)(int)>(memory_.data() + code_)(code);
    }

private:
    static constexpr int kClassicGlyphs = 140, kClassicKey = 322;
    ExecutableMemory memory_;
    Bytes settings_, object_;
    Bytes classic_object_ = Bytes(0x200), classic_config_ = Bytes(0x40); // one per instance: builds run in parallel
    std::vector<int32_t> classic_values_ = std::vector<int32_t>(600);
    size_t thunk_ = 0;
    uint64_t table_ = 0;
    size_t glyph_ = 0, conflict_ = 0, code_ = 0;
    bool ok_ = false;
};

// ---------------------------------------------------------------- layouts

constexpr size_t kAnimRecord = 48, kChannelRecord = 24, kSegmentRecord = 32, kLayerRecord = 28, kKeyRecord = 16;

struct View {
    const Bytes& d;
    size_t At(size_t section) const { return Get<uint64_t>(d, 0xb0 + 8 * section); }
    size_t Anims() const { return Get<uint16_t>(d, 0x64); }
    std::string Name(size_t anim) const {
        const char* n = reinterpret_cast<const char*>(d.data() + At(9) + anim * kAnimRecord + 16);
        return std::string(n, strnlen(n, 24));
    }
    int Index(const std::string& name) const {
        for (size_t i = 0; i < Anims(); ++i) {
            if (Name(i) == name) return static_cast<int>(i);
        }
        return -1;
    }
    std::string Raw(size_t at, size_t size) const { return std::string(reinterpret_cast<const char*>(d.data() + at), size); }
    std::string Keys(size_t layer) const {
        const size_t at = At(6) + layer * kLayerRecord;
        return Raw(At(4) + Get<uint16_t>(d, at + 16) * kKeyRecord, Get<uint16_t>(d, at + 22) * kKeyRecord);
    }
    // All an animation draws: bounds, then per channel and segment the transform, length and sprites.
    std::vector<std::vector<std::string>> Picture(size_t anim, bool bounds = true) const {
        const size_t at = At(9) + anim * kAnimRecord;
        std::vector<std::vector<std::string>> out;
        if (bounds) out.push_back({Raw(at, 16)});
        for (size_t c = Get<uint16_t>(d, at + 40), end = c + d[at + 42]; c < end; ++c) {
            std::vector<std::string>& channel = out.emplace_back();
            const size_t ch = At(10) + c * kChannelRecord;
            for (size_t s = Get<uint16_t>(d, ch), last = s + Get<uint16_t>(d, ch + 2); s < last; ++s) {
                const size_t seg = At(8) + s * kSegmentRecord;
                channel.push_back(Raw(seg + 4, 4) + Keys(Get<uint32_t>(d, seg)));
            }
        }
        return out;
    }
    std::vector<std::vector<std::string>> Picture(const std::string& name) const {
        const int i = Index(name);
        return i < 0 ? std::vector<std::vector<std::string>>{} : Picture(static_cast<size_t>(i));
    }
};

// A small FMBS layout with the shapes the game's have: three variants per button whose last two share sprites, one released
// D-pad picture for the four directions, sticks of two channels, and a bigger picture that includes Circle.
class LayoutBuilder {
public:
    size_t Layer(size_t keys) {
        const size_t first = keys_.size() / kKeyRecord;
        for (size_t k = 0; k < keys; ++k) {
            Bytes key(kKeyRecord);
            Put<uint32_t>(key, 0, static_cast<uint32_t>(1000 + keys_.size() / kKeyRecord));
            keys_.insert(keys_.end(), key.begin(), key.end());
        }
        Bytes layer(kLayerRecord);
        Put<float>(layer, 0, static_cast<float>(layers_.size()));
        Put<uint16_t>(layer, 16, static_cast<uint16_t>(first));
        Put<uint16_t>(layer, 22, static_cast<uint16_t>(keys));
        layers_.insert(layers_.end(), layer.begin(), layer.end());
        return layers_.size() / kLayerRecord - 1;
    }
    void Anim(const std::string& name, const std::vector<std::vector<size_t>>& channels, uint16_t transform = 0) {
        Bytes anim(kAnimRecord);
        Put<float>(anim, 0, static_cast<float>(anims_.size() + 1));
        std::memcpy(anim.data() + 16, name.data(), name.size());
        Put<uint16_t>(anim, 40, static_cast<uint16_t>(channels_.size() / kChannelRecord));
        anim[42] = static_cast<uint8_t>(channels.size());
        anims_.insert(anims_.end(), anim.begin(), anim.end());
        for (const auto& layers : channels) {
            Bytes channel(kChannelRecord);
            Put<uint16_t>(channel, 0, static_cast<uint16_t>(segments_.size() / kSegmentRecord));
            Put<uint16_t>(channel, 2, static_cast<uint16_t>(layers.size()));
            channels_.insert(channels_.end(), channel.begin(), channel.end());
            for (const size_t layer : layers) {
                Bytes segment(kSegmentRecord);
                Put<uint32_t>(segment, 0, static_cast<uint32_t>(layer));
                Put<uint16_t>(segment, 4, transform);
                Put<uint16_t>(segment, 6, 30);
                segments_.insert(segments_.end(), segment.begin(), segment.end());
            }
        }
    }
    Bytes Build() const {
        Bytes out(0x120);
        std::memcpy(out.data(), "FMBS", 4);
        const auto add = [&](size_t section, size_t count_at, bool wide, const Bytes& records, size_t record) {
            Put<uint64_t>(out, 0xb0 + 8 * section, out.size());
            if (wide) Put<uint32_t>(out, count_at, static_cast<uint32_t>(records.size() / record));
            else Put<uint16_t>(out, count_at, static_cast<uint16_t>(records.size() / record));
            out.insert(out.end(), records.begin(), records.end());
        };
        add(4, 0x50, true, keys_, kKeyRecord);
        add(6, 0x62, false, layers_, kLayerRecord);
        add(8, 0x60, false, segments_, kSegmentRecord);
        add(9, 0x64, false, anims_, kAnimRecord);
        add(10, 0x66, false, channels_, kChannelRecord);
        out.insert(out.end(), {'F', 'E', 'O', 'C', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
        Put<uint32_t>(out, 4, static_cast<uint32_t>(out.size() - 304));
        return out;
    }

private:
    Bytes keys_, layers_, segments_, anims_, channels_;
};

Bytes SyntheticInterface() {
    LayoutBuilder b;
    size_t circle[2] = {}, square[2] = {};
    const auto button = [&](const std::string& name, uint16_t transform) {
        const size_t old_up = b.Layer(3), old_down = b.Layer(1), up = b.Layer(1), down = b.Layer(2);
        b.Anim(name, {{old_up, old_up, old_down}}, transform);
        b.Anim(name + "_1", {{up, up, down}}, transform);
        b.Anim(name + "_2", {{up, up, down}}, transform);
        if (name == "BUTTON01") circle[0] = up, circle[1] = down;
        if (name == "BUTTON02") square[0] = up, square[1] = down;
    };
    b.Anim("LOGO", {{b.Layer(2)}});
    for (const char* name : {"BUTTON00", "BUTTON01", "BUTTON02", "BUTTON03", "BUTTON07", "BUTTON08", "BUTTON52", "BUTTON53"}) button(name, 0);
    button("BUTTON04", 7);
    button("BUTTON05", 8);
    for (const char* variant : {"", "_1", "_2"}) {
        const size_t released = b.Layer(1);
        for (const char* name : {"BUTTON17", "BUTTON18", "BUTTON19", "BUTTON20"}) b.Anim(name + std::string(variant), {{released, released, b.Layer(4)}});
        b.Anim("BUTTON46" + std::string(variant), {{released}});
    }
    for (const char* name : {"BUTTON34", "BUTTON41"}) {
        const size_t old_letter = b.Layer(1), letter = b.Layer(1), centre = b.Layer(2);
        b.Anim(name, {{b.Layer(3), b.Layer(2), b.Layer(3), b.Layer(2)}, {old_letter, old_letter, old_letter, old_letter}});
        for (const char* variant : {"_1", "_2"}) b.Anim(name + std::string(variant), {{b.Layer(3), centre, b.Layer(3), centre}, {letter, letter, letter, letter}});
    }
    b.Anim("SYPHER_BUTTON_00", {{circle[0]}, {b.Layer(2)}, {circle[0], circle[1], circle[0]}, {square[0], square[1]}}, 9);
    return b.Build();
}

OslPadMap Map(std::initializer_list<std::pair<OslPadAction, int>> bindings) {
    OslPadMap map;
    osl_pad_defaults(&map);
    for (const auto& [action, source] : bindings) map.source[action] = source;
    return map;
}

Bytes Remapped(Bytes layout, const OslPadMap& map) {
    std::string error;
    const size_t size = layout.size();
    CHECK(RemapPromptLayout(layout, map, nullptr, &error));
    if (!error.empty()) std::printf("  remap refused: %s\n", error.c_str());
    CHECK(layout.size() == size);
    return layout;
}

const char* PictureOfSource(int source) {
    for (int action = 0; action < OSL_PAD_COUNT; ++action) {
        if (osl_pad_actions[action].default_source == source) return kPictureOf[action];
    }
    return "";
}

// Every rule that holds for any full Interface layout, synthetic or the game's.
void CheckInterfaceLayout(const Bytes& original) {
    const View before{original};
    const auto unchanged_except = [&](const Bytes& layout, const std::set<std::string>& changed) {
        const View after{layout};
        bool same = true;
        for (size_t i = 0; i < before.Anims(); ++i) {
            const std::string name = before.Name(i), family = name.substr(0, 8);
            if (after.Name(i) != name) same = false;
            if (changed.count(family) || name.rfind("SYPHER_BUTTON", 0) == 0) continue;
            same = same && after.Picture(i) == before.Picture(i);
        }
        return same;
    };

    // No rebinding changes nothing.
    CHECK(Remapped(original, Map({})) == original);

    // Every button, trigger and D-pad direction, on every other one's picture.
    for (int action = 0; action < OSL_PAD_COUNT; ++action) {
        const std::string target = kPictureOf[action];
        if (target.empty()) continue;
        for (int from = 0; from < OSL_PAD_COUNT; ++from) {
            const std::string source = kPictureOf[from];
            if (source.empty() || from == action) continue;
            const Bytes out = Remapped(original, Map({{static_cast<OslPadAction>(action), osl_pad_actions[from].default_source}}));
            const View after{out};
            CHECK(before.Picture(target) != before.Picture(source));
            CHECK(after.Picture(target) == before.Picture(source));
            CHECK(after.Picture(source) == before.Picture(source));
            CHECK(unchanged_except(out, {target.substr(0, 8)}));
        }
    }

    // Swapped buttons swap pictures.
    const Bytes swapped = Remapped(original, Map({{OSL_PAD_CROSS, SDL_GAMEPAD_BUTTON_EAST}, {OSL_PAD_CIRCLE, SDL_GAMEPAD_BUTTON_SOUTH}}));
    CHECK(View{swapped}.Picture("BUTTON03_2") == before.Picture("BUTTON01_2") && View{swapped}.Picture("BUTTON01_2") == before.Picture("BUTTON03_2"));
    CHECK(Remapped(swapped, Map({{OSL_PAD_CROSS, SDL_GAMEPAD_BUTTON_EAST}, {OSL_PAD_CIRCLE, SDL_GAMEPAD_BUTTON_SOUTH}})) == original);

    // A stick click draws the still stick with its letter; the moving sticks of the PlayStation 4 variant stay.
    for (const auto& [click, stick] : {std::pair(SDL_GAMEPAD_BUTTON_LEFT_STICK, "BUTTON34"), std::pair(SDL_GAMEPAD_BUTTON_RIGHT_STICK, "BUTTON41")}) {
        const Bytes out = Remapped(original, Map({{OSL_PAD_R1, click}}));
        const View after{out};
        const auto moving = before.Picture(stick + std::string("_2")), still = after.Picture("BUTTON08_2");
        CHECK(still.size() == 2 && moving.size() == 3);
        if (still.size() != 2 || moving.size() != 3) continue;
        for (const std::string& frame : still[1]) CHECK(frame.substr(4) == moving[1][1].substr(4) + moving[2][1].substr(4));
        for (size_t i = 0; i < before.Anims(); ++i) {
            const std::string name = before.Name(i);
            const bool spare = name.size() == 8 && name >= "BUTTON23" && name <= "BUTTON43";
            if (!spare && name.substr(0, 8) != "BUTTON08") CHECK(after.Picture(i) == before.Picture(i));
        }
    }
    const Bytes both = Remapped(original, Map({{OSL_PAD_R1, SDL_GAMEPAD_BUTTON_LEFT_STICK}, {OSL_PAD_L1, SDL_GAMEPAD_BUTTON_RIGHT_STICK}}));
    CHECK(View{both}.Picture("BUTTON08_2") != View{both}.Picture("BUTTON07_2"));
    CHECK(View{both}.Picture("BUTTON08_2") == View{Remapped(original, Map({{OSL_PAD_R1, SDL_GAMEPAD_BUTTON_LEFT_STICK}}))}.Picture("BUTTON08_2"));

    // No picture exists for a paddle: the button keeps its own and the source is named.
    Bytes paddle = original;
    std::set<std::string> kept;
    CHECK(RemapPromptLayout(paddle, Map({{OSL_PAD_R1, SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1}}), &kept, nullptr) && paddle == original);
    CHECK(kept == std::set<std::string>{osl_pad_source_label(SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1)});
}

// Refined's command pictures draw Circle and Square among directions: they follow at their own place and size.
void CheckCommandPictures(const Bytes& original) {
    const View before{original};
    const int command = before.Index("SYPHER_BUTTON_00");
    CHECK(command >= 0);
    if (command < 0) return;
    const Bytes out = Remapped(original, Map({{OSL_PAD_CIRCLE, OSL_PAD_SOURCE_RIGHT_TRIGGER}}));
    const View after{out};
    const auto was = before.Picture(command), now = after.Picture(command);
    const std::string circle = before.Picture("BUTTON01_2")[1].front().substr(4), trigger = before.Picture("BUTTON53_2")[1].front().substr(4);
    CHECK(was.size() == now.size() && was[0] == now[0]);
    size_t moved = 0;
    for (size_t c = 1; c < was.size() && c < now.size(); ++c) {
        for (size_t s = 0; s < was[c].size() && s < now[c].size(); ++s) {
            CHECK(was[c][s].substr(0, 4) == now[c][s].substr(0, 4));
            if (was[c][s].substr(4) == circle) {
                CHECK(now[c][s].substr(4) == trigger);
                ++moved;
            }
        }
    }
    CHECK(moved > 0);
}

void CheckMemoryLayout(const Bytes& original) {
    const View before{original};
    CHECK(Remapped(original, Map({})) == original);
    const Bytes out = Remapped(original, Map({{OSL_PAD_R1, SDL_GAMEPAD_BUTTON_EAST}, {OSL_PAD_CIRCLE, OSL_PAD_SOURCE_LEFT_TRIGGER}}));
    const View after{out};
    CHECK(after.Picture("BUTTON_R1") == before.Picture("BUTTON_A") && after.Picture("BUTTON_A") == before.Picture("BUTTON_L2"));
    for (size_t i = 0; i < before.Anims(); ++i) {
        const std::string name = before.Name(i);
        if (name != "BUTTON_R1" && name != "BUTTON_A") CHECK(after.Picture(i) == before.Picture(i));
    }
    // These layouts hold no stick art: a stick click keeps the button's own picture and is named.
    for (const auto click : {SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK}) {
        Bytes stick = original;
        std::set<std::string> kept;
        CHECK(RemapPromptLayout(stick, Map({{OSL_PAD_R1, click}}), &kept, nullptr) && stick == original);
        CHECK(kept == std::set<std::string>{osl_pad_source_label(click)});
    }
}

void TestLayouts() {
    const Bytes layout = SyntheticInterface();
    CheckInterfaceLayout(layout);
    CheckCommandPictures(layout);

    LayoutBuilder memory;
    for (const char* name : {"BUTTON_A", "BUTTON_B", "BUTTON_Y", "BUTTON_X", "BUTTON_R1", "BUTTON_R2", "BUTTON_L1", "BUTTON_L2", "BUTTON_ST",
                             "BUTTON_SE", "BUTTON_RI", "BUTTON_LE", "BUTTON_UP", "BUTTON_DW", "ITEM"}) {
        memory.Anim(name, {{memory.Layer(4), memory.Layer(4)}});
    }
    CheckMemoryLayout(memory.Build());

    const OslPadMap map = Map({{OSL_PAD_R1, SDL_GAMEPAD_BUTTON_EAST}});
    const auto refuses = [&](Bytes damaged) {
        const Bytes was = damaged;
        std::string error;
        CHECK(!RemapPromptLayout(damaged, map, nullptr, &error) && !error.empty() && damaged == was);
    };
    refuses({});
    refuses(Bytes(0x200, 0));
    refuses(Bytes(layout.begin(), layout.end() - 1));
    Bytes damaged = layout;
    Put<uint64_t>(damaged, 0xb0 + 8 * 9, layout.size());
    refuses(damaged);
    damaged = layout;
    Put<uint16_t>(damaged, 0x64, 0xffff);
    refuses(damaged);
    damaged = layout;
    const View view{layout};
    Put<uint16_t>(damaged, view.At(9) + static_cast<size_t>(view.Index("BUTTON01_2")) * kAnimRecord + 40, 0xfff0);
    refuses(damaged);
    damaged = layout;
    damaged[view.At(9) + static_cast<size_t>(view.Index("BUTTON08_2")) * kAnimRecord + 16] = 'X';
    refuses(damaged);
    LayoutBuilder plain;
    plain.Anim("LOGO", {{plain.Layer(1)}});
    refuses(plain.Build());

    CHECK(IsPromptLayout("Interface.mbs") && IsPromptLayout("GUI/REHD_Interface.mbs") && IsPromptLayout("OnMemory.mbs") &&
          IsPromptLayout("OnMemory/REHD_OnMemory.mbs") && !IsPromptLayout("Interface.ftx") && !IsPromptLayout("GUI/REHD_title.mbs"));
}

// ---------------------------------------------------------------- the lines that name a button

constexpr const char* kRefinedText = "msgsheet/SystemMsg.fms";
constexpr const char* kClassicText = "story/sysmsg";

std::vector<std::string> Fixed(const char* resource, std::vector<std::string> units) {
    FixPromptText(resource, units);
    return units;
}

void TestPromptText() {
    using Units = std::vector<std::string>;
    const auto line = [](const std::string& text) { return Fixed(kRefinedText, {text})[0]; };
    CHECK(line("Evasive Action (R1)\nYou will avoid") == "Evasive Action (@#(112))\nYou will avoid");
    CHECK(line("Continuous attacks (\u25a1), Guard (hold \u25a1)\nDefeat") == "Continuous attacks (@#(106)), Guard (hold @#(108))\nDefeat");
    CHECK(line("\u56de\u907f\uff08R1\uff09\n") == "\u56de\u907f\uff08@#(112)\uff09\n");
    CHECK(line("\uff08\u25a1\uff09\u3001\uff08\u25a1\u9577\u62bc\u3057\uff09") == "\uff08@#(106)\uff09\u3001\uff08@#(108)\u9577\u62bc\u3057\uff09");
    CHECK(line("Slide (\u2193+\u25a1) against") == "Slide (\u2193+@#(106)) against");
    CHECK(line("Glide (jump then hold \u00d7), Glide Attack (\u25a1 while gliding)") ==
          "Glide (jump then hold @#(107)), Glide Attack (@#(106) while gliding)");
    CHECK(line("Rising (\u2191+\u25a1), Slam (\u2193+\u25a1 in midair)") == "Rising (\u2191+@#(106)), Slam (\u2193+@#(106) in midair)");
    for (const char* other : {"PP\u00d7%d", "\u00d7 %02d", "Shortcut (R1+\u25cb)", "(@#(39))##(ATTACK)", "R1 or \u25a1 outside parentheses",
                              "(x2)", "@#(0)", "@#(100)Confirm @#(101)Cancel"}) {
        CHECK(line(other) == other);
    }

    const Units commands = {"@#(0)", "@#(13)@#(0)", "@#(8)@#(0)", "@#(9)@#(0)"};
    CHECK((Fixed(kRefinedText, commands) == Units{"@#(109)", "@#(13)@#(109)", "@#(8)@#(109)", "@#(9)@#(109)"}));
    const Units partial = {"@#(0)", "@#(13)@#(0)", "@#(8)@#(0)", "Other"};
    CHECK(Fixed(kRefinedText, partial) == partial);

    Units classic(1010, "text");
    classic[1001] = "Press @#(41) or @#(40) to move, @#(142) to attack the enemy.";
    classic[1006] = "Guard.\n[Press and hold @#(2) to guard.]";
    Units once = classic;
    CHECK(FixPromptText(kClassicText, once) == 2);
    CHECK(once[1001] == "Press @#(41) or @#(40) to move, @#(140) to attack the enemy.");
    CHECK(once[1006] == "Guard.\n[Press and hold @#(142) to guard.]");
    Units twice = once;
    CHECK(FixPromptText(kClassicText, twice) == 0 && twice == once);
    Units japanese = classic;
    japanese[1001] = "@#(41)@#(40) @#(140)", japanese[1006] = "[@#(142)]";
    CHECK(Fixed(kClassicText, japanese) == japanese);
    CHECK(Fixed("msgsheet/ObjName.fms", {"(R1)"}) == Units{"(R1)"});
    CHECK(Fixed(kClassicText, {"short"}) == Units{"short"});
}

// ---------------------------------------------------------------- settings

void TestBindings(const fs::path& dir) {
    // Evade is on R1 by default: B on that row evades and draws B, and Cross and Circle keep confirming and going back.
    const OslPadMap map = Map({{OSL_PAD_R1, SDL_GAMEPAD_BUTTON_EAST}, {OSL_PAD_CIRCLE, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER}});
    const auto pressed = [&](int button) {
        OslPadInput in{};
        in.buttons = 1u << button;
        OslPadOutput out;
        osl_pad_translate(&map, &in, &out);
        return out.pressed;
    };
    CHECK(pressed(SDL_GAMEPAD_BUTTON_EAST) == 1u << OSL_PAD_R1 && pressed(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) == 1u << OSL_PAD_CIRCLE);
    CHECK(pressed(SDL_GAMEPAD_BUTTON_SOUTH) == 1u << OSL_PAD_CROSS);
    for (int action = 0; action < OSL_PAD_COUNT; ++action) CHECK(!osl_pad_shared(&map, action));
    const OslPadMap shared = Map({{OSL_PAD_R1, SDL_GAMEPAD_BUTTON_EAST}});
    for (int action = 0; action < OSL_PAD_COUNT; ++action) {
        CHECK(!!osl_pad_shared(&shared, action) == (action == OSL_PAD_R1 || action == OSL_PAD_CIRCLE));
    }
    const OslPadMap click = Map({{OSL_PAD_CROSS, SDL_GAMEPAD_BUTTON_TOUCHPAD}});
    for (int action = 0; action < OSL_PAD_COUNT; ++action) {
        CHECK(!!osl_pad_shared(&click, action) == (action == OSL_PAD_CROSS || action == OSL_PAD_TOUCHPAD));
    }

    const fs::path ini = dir / "osl.ini";
    std::ofstream(ini) << "# mine\npad_circle = rightshoulder\npad_l1 = nonsense\ncontroller_prompts = playstation\nother = 1\n";
    {
        LauncherSettings settings(ini);
        CHECK(SavedPadSource(settings, OSL_PAD_CIRCLE) == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
        CHECK(SavedPadSource(settings, OSL_PAD_L1) == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
        CHECK(PadSourceShared(settings, OSL_PAD_CIRCLE) && PadSourceShared(settings, OSL_PAD_R1) && !PadSourceShared(settings, OSL_PAD_CROSS));
        SetPadSource(settings, OSL_PAD_R1, SDL_GAMEPAD_BUTTON_EAST);
        CHECK(!PadSourceShared(settings, OSL_PAD_CIRCLE) && !PadSourceShared(settings, OSL_PAD_R1));
        CHECK(settings.Save());
    }
    OslPadMap loaded;
    osl_pad_load_effective(ini.string().c_str(), &loaded);
    CHECK(std::memcmp(&loaded, &map, sizeof(map)) == 0);
    {
        // The prompt style is another line: changing it moves no binding.
        LauncherSettings settings(ini);
        CHECK(settings.SaveNow({{"controller_prompts", kPromptsXbox}}));
    }
    osl_pad_load_effective(ini.string().c_str(), &loaded);
    CHECK(std::memcmp(&loaded, &map, sizeof(map)) == 0);
#ifdef _WIN32
    _putenv_s("OSL_PAD_MAP", "circle=y");
#else
    setenv("OSL_PAD_MAP", "circle=y", 1);
#endif
    osl_pad_load_effective(ini.string().c_str(), &loaded);
    CHECK(loaded.source[OSL_PAD_CIRCLE] == SDL_GAMEPAD_BUTTON_NORTH && loaded.source[OSL_PAD_R1] == SDL_GAMEPAD_BUTTON_EAST);
#ifdef _WIN32
    _putenv_s("OSL_PAD_MAP", "");
#else
    unsetenv("OSL_PAD_MAP");
#endif
    {
        LauncherSettings settings(ini);
        ResetPads(settings);
        CHECK(settings.Save() && settings.Get("controller_prompts") == kPromptsXbox);
        const Bytes written = ReadAll(ini);
        const std::string text(written.begin(), written.end());
        CHECK(text.find("# mine") != std::string::npos && text.find("other = 1") != std::string::npos);
        for (int action = 0; action < OSL_PAD_COUNT; ++action) CHECK(!PadSourceShared(settings, static_cast<OslPadAction>(action)));
    }
    osl_pad_load_effective(ini.string().c_str(), &loaded);
    CHECK(osl_pad_changed(&loaded) == 0);
}

void TestStyles() {
    // The Xbox art repaints atlases only, so both styles draw through the same remapped layouts.
    const Bytes xbox = ReadAll(fs::path(OSL_SOURCE_DIR) / "launcher" / "prompts" / "xbox-prompts.dcpx");
    const std::optional<BlockPatch> patch = ParseBlockPatch(xbox);
    CHECK(patch && !patch->targets.empty());
    if (!patch) return;
    for (const BlockPatchTarget& target : patch->targets) CHECK(!IsPromptLayout(target.name));
}

// ---------------------------------------------------------------- the local builds

struct BuildResult {
    bool image = false, archives = false;
    size_t layouts = 0, glyphs = 0, conflicts = 0, lines = 0, classic = 0;
};

// The bytes of a replaced entry as the game reads them.
Bytes Served(const ArchiveOverlay& overlay, const std::string& path) {
    for (const ArchiveOverlay::Placed& placed : overlay.placed) {
        if (placed.path != path) continue;
        Bytes out(placed.size);
        for (const auto& [at, bytes] : overlay.patches) {
            const uint64_t begin = std::max(at, placed.offset), end = std::min(at + bytes->size(), placed.offset + placed.size);
            if (begin < end) std::memcpy(out.data() + (begin - placed.offset), bytes->data() + (begin - at), end - begin);
        }
        return out;
    }
    return {};
}

void CheckRefinedChain(RefinedCode& code, const Bytes& layout, BuildResult& result) {
    const View before{layout};
    const auto picture = [&](int anim) { return anim >= 0 && anim < static_cast<int>(before.Anims()) ? before.Name(anim) : std::string(); };
    const OslPadMap map = Map({{OSL_PAD_CIRCLE, OSL_PAD_SOURCE_RIGHT_TRIGGER}, {OSL_PAD_R1, SDL_GAMEPAD_BUTTON_EAST}, {OSL_PAD_R2, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER}});
    const Bytes remapped = Remapped(layout, map);
    std::set<int> buttons;
    for (int c = 0; c < 8; ++c) buttons.insert(code.Button(c));
    CHECK(buttons.size() == 8 && !buttons.count(-1));

    // Attack, Jump, Skill and Evade (glyphs 106, 107, 109, 112) on each button their rows take once patched.
    for (const auto& [glyph, action, codes] : {std::tuple(106, kAttack, 6), std::tuple(107, kJump, 6), std::tuple(109, kSkill, 8), std::tuple(112, kEvade, 8)}) {
        for (int c = 0; c < codes; ++c) {
            int8_t config[kActions];
            std::copy(std::begin(kDefaults), std::end(kDefaults), config);
            config[action] = static_cast<int8_t>(c);
            const int anim = code.Picture(glyph, config);
            const OslPadAction button = kButtonOfCode[c];
            CHECK(picture(anim) == kPictureOf[button]);
            // What the player sees is the controller button that performs the action.
            CHECK(View{remapped}.Picture(static_cast<size_t>(anim)) == before.Picture(PictureOfSource(map.source[button])));
            OslPadInput in{};
            const int source = map.source[button];
            if (source == OSL_PAD_SOURCE_LEFT_TRIGGER) in.left_trigger = 255;
            else if (source == OSL_PAD_SOURCE_RIGHT_TRIGGER) in.right_trigger = 255;
            else in.buttons = 1u << source;
            OslPadOutput out;
            osl_pad_translate(&map, &in, &out);
            CHECK((out.pressed >> button) & 1u);
            // Confirm and Back do not follow an action.
            CHECK(code.Picture(100, config) == code.Picture(100, kDefaults) && code.Picture(101, config) == code.Picture(101, kDefaults));
            ++result.glyphs;
        }
    }

    // The game's own warning covers Evade on a button another action uses, and only then.
    for (int a = 0; a < kActions; ++a) CHECK(code.Conflict(kDefaults, a) == -1);
    for (int c = 0; c < 8; ++c) {
        int8_t config[kActions];
        std::copy(std::begin(kDefaults), std::end(kDefaults), config);
        config[kEvade] = static_cast<int8_t>(c);
        const bool used = std::any_of(std::begin(kDefaults), std::end(kDefaults), [&](int8_t d) { return d == c; }) && c != kDefaults[kEvade];
        CHECK((code.Conflict(config, kEvade) >= 0) == used);
        ++result.conflicts;
    }
    int8_t swapped[kActions];
    std::copy(std::begin(kDefaults), std::end(kDefaults), swapped);
    std::swap(swapped[kEvade], swapped[kSkill]);
    for (int a = 0; a < kActions; ++a) CHECK(code.Conflict(swapped, a) == -1);
}

// Each hold Button Config offers for Guard draws its own button.
void CheckGuardGlyph(RefinedCode& code, const Bytes& image, const Bytes& layout, BuildResult& result) {
    char error[160] = "";
    const uint64_t list = osl_find_evade_buttons(image.data(), image.size(), error, sizeof(error));
    if (!list) return;
    const Selector menu(image, list);
    const View view{layout};
    const auto name = [&](int anim) { return anim >= 0 && anim < static_cast<int>(view.Anims()) ? view.Name(anim) : std::string(); };
    CHECK(name(code.Picture(108, kDefaults)) == kPictureOf[OSL_PAD_SQUARE]);
    // Codes 13 to 20 hold the buttons of codes 0 to 7; the default, 22, is Square too.
    std::set<int> offered = Range(13, 20);
    offered.insert(22);
    CHECK(menu.Codes(kGuard) == offered);
    for (const int value : offered) {
        int8_t config[kActions];
        std::copy(std::begin(kDefaults), std::end(kDefaults), config);
        config[kGuard] = static_cast<int8_t>(value);
        CHECK(name(code.Picture(108, config)) == kPictureOf[value == 22 ? OSL_PAD_SQUARE : kButtonOfCode[value - 13]]);
        ++result.glyphs;
    }
}

// The Classic tutorial's glyphs through the engine's own switch, then through a rebound controller.
void CheckClassicChain(RefinedCode& code, const Bytes& layout, BuildResult& result) {
    const View before{layout};
    const OslPadMap map = Map({{OSL_PAD_CROSS, SDL_GAMEPAD_BUTTON_EAST}, {OSL_PAD_R1, SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1},
                              {OSL_PAD_SQUARE, OSL_PAD_SOURCE_LEFT_TRIGGER}});
    const Bytes remapped = Remapped(layout, map);
    const auto name = [&](int anim) { return anim >= 0 && anim < static_cast<int>(before.Anims()) ? before.Name(anim) : std::string(); };
    constexpr std::pair<int, OslPadAction> kValues[] = {{1, OSL_PAD_CROSS}, {2, OSL_PAD_SQUARE},   {3, OSL_PAD_TRIANGLE},
                                                        {4, OSL_PAD_L1},    {5, OSL_PAD_R1},       {6, OSL_PAD_L2},
                                                        {7, OSL_PAD_R2},    {8, OSL_PAD_TOUCHPAD}, {9, OSL_PAD_CIRCLE}};
    for (const int glyph : {140, 142}) {
        for (const auto& [value, button] : kValues) {
            const int anim = code.Classic(glyph, value);
            CHECK(name(anim) == kPictureOf[button]);
            const int source = map.source[button];
            if (anim >= 0 && anim < static_cast<int>(before.Anims()) && *PictureOfSource(source)) {
                CHECK(View{remapped}.Picture(static_cast<size_t>(anim)) == before.Picture(PictureOfSource(source)));
            }
            ++result.classic;
        }
    }
    for (const auto& [value, button] : kValues) CHECK(name(code.Classic(2, value)) == kPictureOf[OSL_PAD_SQUARE]);
}

size_t Count(const std::vector<std::string>& units, const std::string& token) {
    size_t n = 0;
    for (const std::string& unit : units) {
        for (size_t at = unit.find(token); at != std::string::npos; at = unit.find(token, at + 1)) ++n;
    }
    return n;
}

std::string WithoutButtons(std::string text) {
    for (const char* button : {"@#(0)", "@#(106)", "@#(107)", "@#(108)", "@#(109)", "@#(112)", "\xe2\x96\xa1", "\xc3\x97", "R1"}) {
        for (size_t at = text.find(button); at != std::string::npos; at = text.find(button)) text.erase(at, std::strlen(button));
    }
    return text;
}

// The served text of one archive against its original: every line that named a button now has the action's glyph, and
// nothing else differs.
void CheckText(const GameBuild& build, const CpkArchive& archive, const ArchiveOverlay* overlay, BuildResult& result) {
    for (const CpkEntry& entry : archive.entries()) {
        const std::optional<std::string> resource = TextResourceOf(entry.path);
        if (!resource || !HasPromptText(*resource)) continue;
        const Bytes original = archive.Read(entry);
        const Bytes served = overlay ? Served(*overlay, entry.path) : Bytes{};
        const std::optional<TextContainer> before = ParseTextContainer(*resource, original);
        const std::optional<TextContainer> after = ParseTextContainer(*resource, served.empty() ? original : served);
        CHECK(before && after && before->units.size() == after->units.size());
        if (!before || !after || before->units.size() != after->units.size()) continue;
        std::vector<size_t> changed;
        for (size_t i = 0; i < before->units.size(); ++i) {
            if (before->units[i] != after->units[i]) changed.push_back(i);
        }
        result.lines += changed.size();
        if (*resource == kRefinedText) {
            // Seven tutorial lines and the four skill command labels.
            CHECK(changed.size() == 11);
            for (const size_t i : changed) CHECK(WithoutButtons(before->units[i]) == WithoutButtons(after->units[i]));
            const auto added = [&](const char* token) { return Count(after->units, token) - Count(before->units, token); };
            CHECK(added("@#(108)") == 1 && added("@#(112)") == 1 && added("@#(107)") == 2 && added("@#(109)") == 4);
            CHECK(added("@#(106)") >= 7);
            CHECK(Count(after->units, "\xe2\x96\xa1") == 0 && Count(after->units, "(R1)") == 0 &&
                  Count(after->units, "\xef\xbc\x88R1\xef\xbc\x89") == 0);
        } else if (std::string_view(build.region) == "Japan") {
            CHECK(changed.empty());
        } else {
            CHECK((changed == std::vector<size_t>{1001, 1006}));
            if (changed.size() == 2) {
                CHECK(Count({after->units[1001]}, "@#(140)") == 1 && Count({after->units[1006]}, "@#(142)") == 1);
            }
        }
    }
}

bool Prepared(const GameBuild& build) {
    const fs::path app0 = fs::path(OSL_SOURCE_DIR) / "game" / "prepared" / build.folder;
    std::error_code ec;
    return std::any_of(build.data_files.begin(), build.data_files.end(), [&](const char* name) { return fs::is_regular_file(app0 / name, ec); });
}

BuildResult CheckBuild(const GameBuild& build) {
    BuildResult result;
    const Bytes image = BootImage(build);
    result.image = !image.empty();
    if (result.image) CheckEvadeList(image, build.label);

    const fs::path app0 = fs::path(OSL_SOURCE_DIR) / "game" / "prepared" / build.folder;
    std::error_code ec;
    const OslPadMap map = Map({{OSL_PAD_R1, SDL_GAMEPAD_BUTTON_EAST}, {OSL_PAD_CIRCLE, SDL_GAMEPAD_BUTTON_LEFT_STICK}});
    std::map<fs::path, std::pair<uintmax_t, fs::file_time_type>> files;
    for (const char* name : build.data_files) {
        if (fs::is_regular_file(app0 / name, ec)) files[app0 / name] = {fs::file_size(app0 / name), fs::last_write_time(app0 / name)};
    }
    if (files.empty()) return result;
    result.archives = true;

    ButtonPrompts prompts;
    prompts.map = map;
    std::set<uint32_t> seen;
    std::set<std::string> kinds;
    std::set<std::string_view> slots;
    Bytes refined, classic;
    std::vector<std::future<void>> checks;
    for (const TextLanguage& language : TextLanguagesOf(&build)) {
        if (!slots.insert(language.slot).second) continue;
        std::vector<ServedArchive> served;
        const size_t lines = prompts.lines;
        ServeButtonPrompts(app0, build, language, prompts, served);
        CHECK(prompts.lines > lines);
        // The runtime holds 64 overlays and each archive takes one per guest folder that shows it.
        CHECK(served.size() <= 32);
        std::set<std::string> slot_kinds;
        for (const char* name : build.data_files) {
            const std::string suffix = "_" + std::string(language.slot) + ".CPK";
            if (!language.slot.empty() && !std::string_view(name).ends_with(suffix) && !std::string_view(name).ends_with("_UK.CPK"))
                continue;
            CpkArchive archive;
            if (!files.count(app0 / name) || !archive.Open(app0 / name)) continue;
            const auto it = std::find_if(served.begin(), served.end(), [&](const ServedArchive& s) { return s.archive == name; });
            CheckText(build, archive, it == served.end() ? nullptr : &it->overlay, result);
            for (const CpkEntry& entry : archive.entries()) {
                if (!IsPromptLayout(entry.path)) continue;
                const Bytes original = archive.Read(entry);
                CHECK(it != served.end());
                if (it == served.end()) continue;
                CHECK(Served(it->overlay, entry.path) == Remapped(original, map));
                ++result.layouts;
                kinds.insert(entry.path);
                slot_kinds.insert(entry.path);
                if (!seen.insert(Crc32(original)).second) continue;
                checks.push_back(std::async(std::launch::async, entry.path.find("Interface") != std::string::npos ? CheckInterfaceLayout : CheckMemoryLayout, original));
                if (entry.path == "GUI/REHD_Interface.mbs") {
                    CheckCommandPictures(original);
                    refined = original;
                }
                if (entry.path == "Interface.mbs") classic = original;
            }
        }
        CHECK(slot_kinds.size() == 4); // in every language, not only across them
    }
    for (std::future<void>& check : checks) check.get();
    CHECK(prompts.problems.empty());
    CHECK(prompts.kept == std::set<std::string>{osl_pad_source_label(SDL_GAMEPAD_BUTTON_LEFT_STICK)});
    for (const std::string& problem : prompts.problems) std::printf("  %s: %s\n", build.label, problem.c_str());
    CHECK(kinds.size() == 4 && result.layouts == prompts.layouts && result.lines == prompts.lines);
    for (const auto& [file, was] : files) CHECK(fs::file_size(file) == was.first && fs::last_write_time(file) == was.second);

    if (result.image && !refined.empty() && !classic.empty()) {
        RefinedCode code(image);
        CHECK(code.ok());
        if (code.ok()) {
            CheckRefinedChain(code, refined, result);
            CheckGuardGlyph(code, image, refined, result);
            const bool prepared = code.PrepareClassic(image);
            CHECK(prepared);
            if (prepared) CheckClassicChain(code, classic, result);
        }
    }
    return result;
}

// Portuguese (Brazil) serves its own layouts: the prompts are remapped on top of them and the rest is as without.
void CheckTranslated(const GameBuild& build) {
    const fs::path app0 = fs::path(OSL_SOURCE_DIR) / "game" / "prepared" / build.folder;
    const TextLanguage& language = ResolveTextLanguage(&build, kPortugueseBrazilKey);
    auto plain_run = std::async(std::launch::async, [&] { return TranslateGameText(app0, build, language); });
    ButtonPrompts prompts;
    prompts.map = Map({{OSL_PAD_R1, SDL_GAMEPAD_BUTTON_EAST}});
    TextTranslation both = TranslateGameText(app0, build, language, EmbeddedTextCorpus(), &prompts);
    const TextTranslation plain = plain_run.get();
    ServeButtonPrompts(app0, build, language, prompts, both.archives);
    CHECK(prompts.problems.empty() && both.served == plain.served && both.served > 0 && prompts.lines > 0);
    size_t translated_layouts = 0, others = 0;
    std::set<std::string> names;
    for (const ServedArchive& archive : both.archives) CHECK(names.insert(archive.archive).second);
    for (const ServedArchive& archive : plain.archives) {
        const auto it = std::find_if(both.archives.begin(), both.archives.end(), [&](const ServedArchive& a) { return a.archive == archive.archive; });
        CHECK(it != both.archives.end());
        if (it == both.archives.end()) continue;
        for (const ArchiveOverlay::Placed& placed : archive.overlay.placed) {
            const Bytes was = Served(archive.overlay, placed.path), now = Served(it->overlay, placed.path);
            const std::optional<std::string> resource = TextResourceOf(placed.path);
            if (IsPromptLayout(placed.path)) {
                CHECK(now == Remapped(was, prompts.map) && now != was);
                ++translated_layouts;
            } else if (resource && HasPromptText(*resource)) {
                std::optional<TextContainer> expected = ParseTextContainer(*resource, was);
                CHECK(expected.has_value());
                if (expected) {
                    CHECK(FixPromptText(*resource, expected->units) > 0 && now == BuildTextContainer(*expected));
                }
            } else {
                CHECK(now == was);
                ++others;
            }
        }
    }
    CHECK(translated_layouts > 0 && others > 0);
    std::printf("  %-26s Portuguese (Brazil): %zu translated layouts remapped, %zu other entries as before\n", build.label, translated_layouts, others);
}

} // namespace

bool RunButtonRemapTests(const fs::path& temp, int* checks) {
    TestBindings(temp);
    TestEvadeList();
    TestPromptText();
    TestLayouts();
    TestStyles();

    std::vector<std::pair<const GameBuild*, std::future<BuildResult>>> runs;
    const GameBuild* translated = nullptr;
    for (const GameBuild& build : SupportedBuilds()) {
        runs.emplace_back(&build, std::async(std::launch::async, CheckBuild, std::cref(build)));
        const auto languages = TextLanguagesOf(&build);
        const bool offered = std::any_of(languages.begin(), languages.end(), [](const TextLanguage& l) { return l.key == kPortugueseBrazilKey; });
        if (offered && Prepared(build)) translated = &build;
    }
    std::future<void> translation;
    if (translated) translation = std::async(std::launch::async, CheckTranslated, std::cref(*translated));
    std::printf("Controller remapping by build (the game's own code and layouts; DATA UNAVAILABLE is never PASS):\n");
    size_t verified = 0;
    for (auto& [build, run] : runs) {
        const BuildResult r = run.get();
        if (!r.image && !r.archives) {
            std::printf("  %-26s DATA UNAVAILABLE (no local files; other menu code is refused and left as it is)\n", build->label);
            continue;
        }
        std::printf("  %-26s Evade list %s, %zu layouts, %zu text lines, %zu Refined prompts, %zu Classic prompts, %zu conflict cases\n",
                    build->label, r.image ? "VERIFIED" : "DATA UNAVAILABLE", r.layouts, r.lines, r.glyphs, r.classic, r.conflicts);
        verified += r.image && r.archives && r.glyphs && r.classic && r.conflicts && r.lines;
    }
    if (translation.valid()) translation.get();
    std::printf("Controller remapping: %zu of %zu builds verified on real files\n", verified, runs.size());
    *checks = g_checks;
    return g_failures == 0;
}
