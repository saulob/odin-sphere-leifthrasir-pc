// The key door prompt (osl-key-door-tests, OSL-PKF7C9): each local build's own routine and its own C library format the
// text served for every Menu & Subtitles language. Only the interface and inventory calls around them are stood in.
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <csignal>
#include <sys/mman.h>
#include <ucontext.h>
#endif

#include "game_profile.h"
#include "game_translation.h"
#include "served_archive.h"

namespace fs = std::filesystem;
using namespace osl;

namespace {

int g_checks = 0, g_failures = 0;
std::string g_label;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        ++g_checks;                                                                                \
        if (!(condition)) {                                                                        \
            ++g_failures;                                                                          \
            std::printf("FAIL %s:%d (%s): %s\n", __FILE__, __LINE__, g_label.c_str(), #condition); \
        }                                                                                          \
    } while (0)

#define SYSV __attribute__((sysv_abi))
using Bytes = std::vector<uint8_t>;

template <class T>
T At(const void* base, size_t offset) {
    T v;
    std::memcpy(&v, static_cast<const uint8_t*>(base) + offset, sizeof(v));
    return v;
}
template <class T>
void Set(void* base, size_t offset, T v) {
    std::memcpy(static_cast<uint8_t*>(base) + offset, &v, sizeof(v));
}

constexpr const char* kSheet = "msgsheet/SystemMsg.fms";

// ------------------------------------------------------------------ a fault in the C library's strlen

struct Fault {
    int count = 0;
    uint64_t instruction = 0, address = 0, argument = 0;
} g_fault;
uint8_t* g_strlen = nullptr;
constexpr size_t kStrlenBytes = 0xc0, kFirstRead = 0x1b;

// strlen is a leaf that keeps nothing on the stack: a fault in it is recorded and answered as an empty string.
template <class R>
bool TakeFault(R& rip, R& rsp, R& rax, uint64_t argument, uint64_t address) {
    const uint64_t at = static_cast<uint64_t>(rip), start = reinterpret_cast<uint64_t>(g_strlen);
    if (!g_strlen || at < start || at >= start + kStrlenBytes) return false;
    if (!g_fault.count++) g_fault = {1, at - start, address, argument};
    rip = static_cast<R>(At<uint64_t>(reinterpret_cast<const void*>(rsp), 0));
    rsp += 8;
    rax = 0;
    return true;
}

#ifdef _WIN32
LONG CALLBACK OnFault(EXCEPTION_POINTERS* e) {
    CONTEXT& c = *e->ContextRecord;
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    return TakeFault(c.Rip, c.Rsp, c.Rax, c.Rdi, e->ExceptionRecord->ExceptionInformation[1]) ? EXCEPTION_CONTINUE_EXECUTION
                                                                                            : EXCEPTION_CONTINUE_SEARCH;
}
void CatchFaults() { AddVectoredExceptionHandler(1, OnFault); }
#else
void OnFault(int number, siginfo_t* info, void* context) {
    auto& r = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
    if (!TakeFault(r[REG_RIP], r[REG_RSP], r[REG_RAX], static_cast<uint64_t>(r[REG_RDI]), reinterpret_cast<uint64_t>(info->si_addr)))
        std::signal(number, SIG_DFL);
}
void CatchFaults() {
    struct sigaction action {};
    action.sa_sigaction = OnFault;
    action.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &action, nullptr);
}
#endif

// ------------------------------------------------------------------ the interface around the routine

struct Scene {
    std::vector<std::string> sheet;
    std::string name;
    uint32_t held = 0;
    std::string shown;
    int texts = 0, unresolved = 0;
    std::array<uint8_t, 0x400> object{}, table{}, state{};
} g_scene;

SYSV uint64_t Nothing() { return 0; }
SYSV int64_t NoHint() { return -1; }
SYSV uint64_t Unresolved() { return ++g_scene.unresolved, 0; }
SYSV void* Object() { return g_scene.object.data(); }
SYSV void* PlayerState(void*) { return g_scene.state.data(); }
SYSV const char* ItemName(uint32_t) { return g_scene.name.c_str(); }
SYSV uint32_t ItemsHeld(void*, uint32_t) { return g_scene.held; }
SYSV const char* Text(uint32_t record) { return record < g_scene.sheet.size() ? g_scene.sheet[record].c_str() : ""; }
SYSV void ShowText(void*, uint32_t, const char* text) {
    g_scene.shown = text;
    ++g_scene.texts;
}

// ------------------------------------------------------------------ a build's image, linked as the loader links it

class Game {
public:
    explicit Game(const GameBuild& build) {
        std::ifstream in(fs::path(OSL_SOURCE_DIR) / "build" / "image" / build.folder / "boot.bin", std::ios::binary);
        const Bytes file((std::istreambuf_iterator<char>(in)), {});
        if (file.size() < 128 || std::memcmp(file.data(), "OSLBOOT1", 8) != 0) return;
        size_t at = 8;
        const auto next = [&] {
            at += 8;
            return At<uint64_t>(file.data(), at - 8);
        };
        size_ = next();
        next();
        const uint64_t segments = next(), relocations = next(), imports = next();
        for (int i = 0; i < 6; ++i) next(); // capabilities, procparam, TLS
        for (uint64_t i = next() * 7; i; --i) next();
        std::map<uint64_t, uint64_t> bindings;
        for (uint64_t i = next(); i; --i) {
            const uint64_t import = next();
            bindings[import] = next();
            next();
        }
        for (uint64_t i = segments * 3; i; --i) next();
        at += imports * 128;
        if (size_ >= file.size() || at + relocations * 32 + size_ != file.size() || !Allocate(size_ + 0x10000)) return;
        std::memcpy(code, file.data() + file.size() - size_, size_);
        for (uint64_t i = 0; i < relocations; ++i) {
            const uint64_t target = next(), kind = next(), value = next(), addend = next();
            const auto bound = bindings.find(value);
            Set<const void*>(code, target,
                             kind == 0                  ? code + value
                             : bound != bindings.end()  ? code + bound->second + addend
                             : kind == 1                ? reinterpret_cast<const uint8_t*>(Unresolved)
                                                        : code + size_ + addend);
        }
        Locate();
    }
    ~Game() {
#ifdef _WIN32
        if (code) VirtualFree(code, 0, MEM_RELEASE);
#else
        if (code) munmap(code, size_ + 0x10000);
#endif
    }
    Game(const Game&) = delete;
    Game& operator=(const Game&) = delete;

    bool present() const { return code != nullptr; }

    // The number the executable gives the language of an archive slot; 0 when it holds one text set.
    int LanguageOf(std::string_view slot) const {
        for (int i = 0; slots_ && i < 8; ++i) {
            if (slot == At<const char*>(code, slots_ + 8 * i)) return i + 1;
        }
        return 0;
    }

    struct Shown {
        std::string text;
        Fault fault;
        bool untouched = false;
    };
    Shown Approach(std::vector<std::string> sheet, const std::string& name, int language, int needed, uint32_t held, uint32_t item) const {
        g_scene = {};
        g_scene.sheet = std::move(sheet), g_scene.name = name, g_scene.held = held;
        for (size_t i = 0; i < g_scene.table.size(); i += 8) Set(g_scene.table.data(), i, reinterpret_cast<void*>(Nothing));
        std::vector<uint8_t> player(0x3000), door(0x200), system(0x200);
        Set<const void*>(g_scene.object.data(), 0, g_scene.table.data());
        Set<uint16_t>(g_scene.state.data(), 0x5c, 1);
        std::vector<uint8_t> methods(0xa20);
        for (size_t i = 0; i < methods.size(); i += 8) Set(methods.data(), i, reinterpret_cast<void*>(Nothing));
        Set<const void*>(player.data(), 0, methods.data());
        Set<const void*>(player.data(), At<uint32_t>(code, routine + 0x172), door.data());
        Set<int32_t>(door.data(), 0x80, 0xe);
        Set<uint32_t>(door.data(), 0xbc, item);
        Set<int32_t>(door.data(), 0x100, needed);
        Set<int32_t>(system.data(), 0x114, language);
        if (system_) Set<const void*>(code, system_, system.data());
        const Bytes player_before = player, door_before = door;
        g_fault = {};
        reinterpret_cast<SYSV void (*)(void*)>(code + routine)(player.data());
        CHECK(g_scene.texts == 1 && g_scene.unresolved == 0);
        return {g_scene.shown, g_fault, player == player_before && door == door_before};
    }

    uint8_t* code = nullptr;
    uint64_t routine = 0;
    size_t use_one = 0, need_several = 0, use_several = 0; // SystemMsg records of the prompt
    bool ok = false;

private:
    bool Allocate(size_t size) {
#ifdef _WIN32
        code = static_cast<uint8_t*>(VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
#else
        void* m = mmap(nullptr, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        code = m == MAP_FAILED ? nullptr : static_cast<uint8_t*>(m);
#endif
        return code != nullptr;
    }

    std::vector<uint64_t> Find(uint64_t from, uint64_t to, std::initializer_list<int> want) const {
        std::vector<uint64_t> found;
        for (uint64_t at = from; at + want.size() <= to; ++at) {
            uint64_t i = at;
            bool same = true;
            for (const int byte : want) {
                if (byte >= 0 && code[i] != byte) {
                    same = false;
                    break;
                }
                ++i;
            }
            if (same) found.push_back(at);
        }
        return found;
    }
    uint64_t Relative(uint64_t displacement) const { return displacement + 4 + static_cast<int64_t>(At<int32_t>(code, displacement)); }

    void Replace(uint64_t offset, void* function) const {
        const uint8_t jump[] = {0x48, 0xb8}, go[] = {0xff, 0xe0};
        std::memcpy(code + offset, jump, 2);
        Set(code, offset + 2, function);
        std::memcpy(code + offset + 10, go, 2);
    }

    void Locate() {
        for (const uint64_t at : Find(0, size_, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83,
                                                 0xe4, 0xe0, 0x48, 0x81, 0xec, 0xa0, 0x00, 0x00, 0x00})) {
            if (Find(at + 0x170, at + 0x190, {0x83, 0xb8, 0x80, 0x00, 0x00, 0x00, 0x0e}).size() != 1) continue;
            CHECK(routine == 0);
            routine = at;
        }
        const auto length = Find(0, size_, {0x49, 0x89, 0xfa, 0x49, 0xb8, 0xff, 0xfe, 0xfe, 0xfe, 0xfe, 0xfe, 0xfe, 0xfe, 0x49, 0xb9});
        CHECK(routine != 0 && length.size() == 1);
        if (!routine || length.size() != 1) return;
        g_strlen = code + length[0];

        const auto end = Find(routine, routine + 0x400, {0x5b, 0x41, 0x5c, 0x41, 0x5d, 0x41, 0x5e, 0x41, 0x5f, 0x5d, 0xc3});
        CHECK(end.size() == 1);
        if (end.size() != 1) return;
        std::vector<uint64_t> calls;
        for (uint64_t at = routine; at < end[0]; ++at) {
            const uint64_t target = code[at] == 0xe8 ? Relative(at + 1) : 1;
            if (target % 16 == 0 && target < size_) calls.push_back(target);
        }
        const size_t n = calls.size();
        CHECK(n == 27 || n == 29);
        if (n != 27 && n != 29) return;
        Replace(calls[0], reinterpret_cast<void*>(Object));
        Replace(calls[1], reinterpret_cast<void*>(Nothing));
        Replace(calls[2], reinterpret_cast<void*>(Object));
        Replace(calls[3], reinterpret_cast<void*>(PlayerState));
        Replace(calls[4], reinterpret_cast<void*>(Nothing));
        Replace(calls[10], reinterpret_cast<void*>(ItemName));
        Replace(calls[11], reinterpret_cast<void*>(ItemsHeld));
        Replace(calls[12], reinterpret_cast<void*>(Text));
        Replace(calls[n - 10], reinterpret_cast<void*>(Object));
        Replace(calls[n - 9], reinterpret_cast<void*>(ShowText));
        Replace(calls[n - 4], reinterpret_cast<void*>(Object));
        Replace(calls[n - 3], reinterpret_cast<void*>(NoHint));

        const auto record = Find(routine, end[0], {0x8d, 0xbc, 0x00, -1, -1, -1, -1});
        CHECK(record.size() == 1);
        if (record.size() != 1) return;
        use_one = At<uint32_t>(code, record[0] + 3), need_several = use_one + 1, use_several = use_one + 2;

        // mov rax, [system]; cmp dword [rax + 0x114], language: only an executable with several text sets asks.
        const auto asks = Find(routine, end[0], {0x48, 0x8d, 0x05, -1, -1, -1, -1, 0x48, 0x8b, 0x00, 0x83, 0xb8, 0x14, 0x01, 0x00, 0x00});
        const auto slots = Find(0, 0x10000, {0x48, 0x8d, 0x0d, -1, -1, -1, -1, 0x48, 0x8b, 0x1c, 0xc1, 0x49, 0x89, 0xbf, 0x18, 0x01, 0x00, 0x00});
        CHECK(asks.size() <= 1);
        if (!asks.empty()) {
            CHECK(slots.size() == 1);
            if (slots.size() != 1) return;
            system_ = Relative(asks[0] + 3);
            slots_ = Relative(slots[0] + 3);
        }
#ifdef _WIN32
        FlushInstructionCache(GetCurrentProcess(), code, size_);
#endif
        ok = true;
    }

    uint64_t size_ = 0, system_ = 0, slots_ = 0;
};

// ------------------------------------------------------------------ the text each language's player gets

std::vector<std::vector<std::string>> SheetsOf(const fs::path& app0, const GameBuild& build, const TextLanguage& language, const TextTranslation& served) {
    std::vector<std::vector<std::string>> out;
    const std::string suffix = "_" + std::string(language.slot) + ".CPK";
    for (const char* file : build.data_files) {
        const std::string name = file;
        if (!language.slot.empty() && (name.size() < suffix.size() || name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0)) continue;
        ServedArchive native;
        native.archive = name;
        std::error_code ec;
        native.overlay.length = fs::file_size(app0 / name, ec);
        if (ec) continue;
        const ServedArchive* archive = &native;
        for (const ServedArchive& a : served.archives) {
            if (a.archive == name) archive = &a;
        }
        if (auto sheet = osl_test::ServedContainer(app0, *archive, kSheet)) out.push_back(std::move(sheet->units));
    }
    return out;
}

std::string Filled(std::string text, const std::string& name, int count) {
    for (const auto& [conversion, value] : {std::pair<std::string, std::string>{"%s", name}, {"%d", std::to_string(count)}}) {
        if (const size_t at = text.find(conversion); at != std::string::npos) text.replace(at, conversion.size(), value);
    }
    return text;
}

constexpr uint32_t kKey = 0x26a, kOtherItem = 0x10;

void TestLanguage(const Game& game, const std::vector<std::string>& sheet, int language, bool native) {
    CHECK(sheet.size() > game.use_several);
    if (sheet.size() <= game.use_several) return;
    int original_defects = 0;
    for (const std::string& name : {std::string("Chave"), std::string("Llave de Muspelheim"), std::string("Poção")}) {
        for (const uint32_t item : {kKey, kOtherItem}) {
            for (const int needed : {0, 1, 2, 3, 9}) {
                for (const int held : {0, 1, 2, 3, 9}) {
                    const Game::Shown shown = game.Approach(sheet, name, language, needed, uint32_t(held), item);
                    const int count = std::max(needed, 1);
                    const std::string& text = count == 1 ? sheet[game.use_one] : sheet[held >= count ? game.use_several : game.need_several];
                    CHECK(shown.untouched);
                    if (native && shown.fault.count) {
                        // The game's own Spanish "Necesitas x%d %s." has the order its executable does not use.
                        CHECK(language == game.LanguageOf("ES") && count > 1 && held < count);
                        ++original_defects;
                        continue;
                    }
                    CHECK(shown.fault.count == 0);
                    if (count == 1 && held < count) continue;
                    CHECK(shown.text == Filled(text, name, count));
                }
            }
        }
    }
    if (original_defects) std::printf("note: %s: the game's own text faults in %d missing-key prompts (original defect, not changed)\n", g_label.c_str(), original_defects);
}

// The report itself: the English order in the Spanish slot, whose executable passes the name first.
void TestReportedFault(const Game& game, std::vector<std::string> sheet, bool base) {
    const int spanish = game.LanguageOf("ES");
    CHECK(spanish == 6);
    if (sheet.size() <= game.use_several) return;
    sheet[game.need_several] = "Você precisa de %d %s.";
    sheet[game.use_several] = "Usar %d %s: @#(33)+@#(100)";
    // The 1.01 update passes the count first when keys are missing; 1.00 the name first in both messages.
    if (!base) CHECK(game.Approach(sheet, "Chave", spanish, 2, 1, kKey).fault.count == 0);
    for (const uint32_t held : base ? std::vector<uint32_t>{1, 2} : std::vector<uint32_t>{2}) {
        const Game::Shown shown = game.Approach(sheet, "Chave", spanish, 2, held, kKey);
        CHECK(shown.fault.count == 1 && shown.fault.instruction == kFirstRead && shown.fault.address == 0 && shown.fault.argument == 2);
        std::printf("Key door: %s: English order, %u of 2 keys: strlen+0x%llx (guest 0x%llx) reads 0x%llx, argument %llu\n", g_label.c_str(), held,
                    static_cast<unsigned long long>(shown.fault.instruction),
                    static_cast<unsigned long long>(uint64_t(g_strlen - game.code) + shown.fault.instruction),
                    static_cast<unsigned long long>(shown.fault.address), static_cast<unsigned long long>(shown.fault.argument));
    }
    for (const char* slot : {"UK", "FR", "DE", "IT"}) CHECK(game.Approach(sheet, "Chave", game.LanguageOf(slot), 2, 2, kKey).fault.count == 0);
}

// Without a text in the executable's order the slot keeps its own record.
void TestUnknownOrder(const Game& game, const fs::path& app0, const GameBuild& build, const TextLanguage& language) {
    TextCorpus corpus = EmbeddedTextCorpus();
    corpus.portuguese_reordered.clear();
    const TextTranslation served = TranslateGameText(app0, build, language, corpus);
    CHECK(served.reasons.contains("arguments differ from the slot's record"));
    const auto kept = SheetsOf(app0, build, language, served), native = SheetsOf(app0, build, language, {});
    CHECK(!kept.empty() && kept.size() == native.size());
    for (size_t i = 0; i < kept.size() && i < native.size(); ++i) {
        CHECK(kept[i].size() > game.use_several && kept[i][game.use_several] == native[i][game.use_several]);
        CHECK(kept[i][game.use_one] != native[i][game.use_one]);
    }
}

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    CatchFaults();
    int run = 0, all = 0;
    for (const GameBuild& build : SupportedBuilds()) {
        ++all;
        g_label = build.label;
        const fs::path app0 = fs::path(OSL_SOURCE_DIR) / "game" / "prepared" / build.folder;
        const Game game(build);
        if (!game.present() || !fs::is_regular_file(app0 / "eboot.bin")) {
            std::printf("not covered: %s: DATA UNAVAILABLE (no prepared game or boot.bin)\n", build.label);
            continue;
        }
        CHECK(game.ok);
        if (!game.ok) continue;
        for (const TextLanguage& language : build.text_languages) {
            g_label = std::string(build.label) + " " + std::string(language.name);
            const TextTranslation served = TranslateGameText(app0, build, language);
            const auto sheets = SheetsOf(app0, build, language, served);
            CHECK(!sheets.empty());
            for (const auto& sheet : sheets) TestLanguage(game, sheet, game.LanguageOf(language.slot), !IsPortLanguage(language));
            if (!sheets.empty() && language.key == kPortugueseBrazilKey) {
                if (game.LanguageOf("ES")) {
                    CHECK(served.kept == 0 && sheets.back()[game.need_several].starts_with("Você precisa de") && sheets.back()[game.use_several].starts_with("Usar"));
                    TestReportedFault(game, sheets.back(), std::string_view(build.folder) == "CUSA05262-1.00");
                    TestUnknownOrder(game, app0, build, language);
                }
                std::printf("Key door: %s: \"%s\" / \"%s\"\n", g_label.c_str(), sheets.back()[game.need_several].c_str(), sheets.back()[game.use_several].c_str());
            }
        }
        ++run;
    }
    std::printf("Key door: %d of %d builds run on real files\n", run, all);
    if (!run) std::printf("skipped: no prepared build\n");
    std::printf("Key door tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
