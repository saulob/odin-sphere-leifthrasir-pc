// The supported game builds. scripts/game_profiles.py mirrors the identity fields; tests/game_tests.cpp checks they agree.
#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "cpk_patch.h"
#include "osl_bookshelf.h"
#include "osl_resolution.h"
#include "osl_skip_intro.h"

namespace osl {

inline constexpr char kGameTitle[] = "Odin Sphere Leifthrasir";
inline constexpr char kPortRepository[] = "github.com/saulob/odin-sphere-leifthrasir-pc";
inline constexpr char kAuthorUrl[] = "https://github.com/saulob";
inline constexpr char kSponsorUrl[] = "https://github.com/sponsors/saulob";
inline constexpr char kIssuesUrl[] = "https://github.com/saulob/odin-sphere-leifthrasir-pc/issues";

// The bug report service (server/odin-bug-reports). OSL_BUG_REPORT_URL overrides it for one run.
inline constexpr char kBugReportServiceUrl[] = "https://odin-sphere-bug-reports.saulobenigno.workers.dev";

// A package of a build, by its param.sfo APP_VER and VERSION. An update (CATEGORY gp) is applied over the packages
// before it.
struct PackageLayer {
    const char* app_ver;
    const char* sfo_version;
    bool update;
};

inline constexpr std::string_view kEnglishKey = "english";
inline constexpr std::string_view kPortugueseBrazilKey = "portuguese_brazil";
inline constexpr std::string_view kKoreanKey = "korean";

// Where a Menu & Subtitles language's text comes from: the game's own slot, or the port's corpus served over that slot
// (game_translation.h). The game always runs in a slot its executable maps.
enum class TextSource { kNative, kPortEnglish, kPortTranslation };

// A Menu & Subtitles language of a build: the system language the game is told and the archive slot it then reads.
struct TextLanguage {
    std::string_view key;
    std::string_view name;
    int ps4_id;
    std::string_view slot = {}; // archive suffix of the slot (US, UK, CN); empty for the Japanese archives
    TextSource source = TextSource::kNative;
};

// Where a build's executable sites come from: its own tables below, or the signature scan of its eboot.bin that the
// installation records in the boot image report. A scanned build keeps the tables empty.
enum class ExecutableMapping { kTable, kScanned };

// Whether the player picks the menus-and-subtitles language (text_languages) or the build has one text set.
enum class TextLanguageMode { kFixed, kSelectable };

struct GameBuild {
    const char* title_id;
    const char* content_id;
    const char* version;          // the profile version: the preparation marker's "version"
    const char* folder;           // under game\prepared and game\image; distinct for each build, a region suffix for
                                  // a release that shares an earlier build's package identity
    const char* eboot_sha256;     // lower-case hex of the finished game's eboot.bin
    std::span<const char* const> extra_files; // files the update adds, required like the game data
    std::span<const char* const> data_files;  // the game's archives; required by a complete installation
    const char* label;            // the name the log, the launcher and the loader show
    const char* region;
    std::span<const PackageLayer> layers; // base package first; the last layer is the finished game
    std::span<const OslResolutionSite> resolution_sites;
    uint32_t snapshot_scale_site; // image offset of the Text Archive snapshot scale code (osl_apply_snapshot_scale)
    const OslSkipIntroSites* skip_intro; // nullptr when Skip intro is not available for the build
    const OslBookshelfSites* bookshelf;  // nullptr when Unlock Bookshelf is not available for the build
    std::span<const TextLanguage> text_languages; // native and port languages; the first is the default
    ExecutableMapping mapping;
    TextLanguageMode text_mode;
    const char* merged_sfo_version = nullptr; // VERSION of a complete (gd) package of the finished APP_VER; needs no base
    std::span<const KnownEntryProfile> prompt_profiles = {}; // button art taken without verified source blocks
    const char* save_region = nullptr; // for releases of different regions that share a Title ID and so their saves
};

// The supported builds, USA first.
std::span<const GameBuild> SupportedBuilds();

// The build's selectable menus-and-subtitles languages, its default first; empty for an unknown build.
std::span<const TextLanguage> TextLanguagesOf(const GameBuild* build);

// The languages in dropdown order: English, Portuguese (Brazil), then the rest by displayed name.
std::vector<const TextLanguage*> TextLanguageDisplayOrder(const GameBuild* build);

// True for a language the port serves over a native slot (English on a build without it, Portuguese (Brazil)).
inline bool IsPortLanguage(const TextLanguage& language) { return language.source != TextSource::kNative; }

// The build's language for a saved key; the build's default when the key is not one of its languages.
const TextLanguage& ResolveTextLanguage(const GameBuild* build, std::string_view key);

// The finished game's layer: its param.sfo is the one of the installed game.
const PackageLayer& FinishedLayer(const GameBuild& build);

// The finished package's APP_VER and VERSION, formatted for display (01.00 becomes 1.00).
std::string BuildMetadataText(const GameBuild& build);

// The build whose base package a build's update is laid over, or nullptr when the build has no update.
const GameBuild* BaseBuildOf(const GameBuild& build, std::span<const GameBuild> builds = SupportedBuilds());

// The newest build that continues this build's layers with another update, or nullptr when there is none.
const GameBuild* UpdateBuildOf(const GameBuild& build, std::span<const GameBuild> builds = SupportedBuilds());

// The builds whose packages have the same param.sfo identity as this build's (TITLE_ID, CONTENT_ID, layers), this build
// among them, in SupportedBuilds order. Only their eboot.bin tells such releases apart.
std::vector<const GameBuild*> SamePackageBuilds(const GameBuild& build,
                                                std::span<const GameBuild> builds = SupportedBuilds());

// The build among SamePackageBuilds(build) whose eboot.bin has this SHA-256, or nullptr.
const GameBuild* BuildWithEboot(const GameBuild& build, std::string_view sha256,
                                std::span<const GameBuild> builds = SupportedBuilds());

std::string SupportedBuildsText();

// Files every complete game folder has, whatever the build. The build's data and extra files are required too.
inline constexpr const char* kSharedGameFiles[] = {
    "eboot.bin",
    "sce_discmap.plt",
    "sce_module/libc.prx",
    "sce_module/libSceFios2.prx",
    "sce_sys/param.sfo",
};

// Linked after the eboot in this order: libc.prx needs libSceFios2.prx.
inline constexpr const char* kBundledModules[] = {"libc.prx", "libSceFios2.prx"};

// Written last into a prepared game folder (scripts/game_view.py writes the same one).
inline constexpr char kPreparedMarker[] = ".osl_view.json";

} // namespace osl
