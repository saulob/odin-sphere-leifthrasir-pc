#include "game_profile.h"

#include <algorithm>
#include <string_view>

namespace osl {
namespace {

// PS4 metadata is "NN.NN"; the launcher shows "N.NN".
std::string DisplayVersion(std::string_view version) {
    size_t first = 0;
    while (first + 1 < version.size() && version[first] == '0' && version[first + 1] != '.') {
        ++first;
    }
    return std::string(version.substr(first));
}

constexpr PackageLayer kUsaLayers[] = {{"01.00", "01.01", false}};
constexpr PackageLayer kUsa101Layers[] = {{"01.00", "01.01", false}, {"01.01", "01.00", true}};
constexpr PackageLayer kJapanBaseLayers[] = {{"01.00", "01.00", false}};
constexpr PackageLayer kJapan102Layers[] = {{"01.00", "01.00", false}, {"01.02", "01.00", true}};
constexpr PackageLayer kEuBaseLayers[] = {{"01.00", "01.00", false}};
constexpr PackageLayer kEu101Layers[] = {{"01.00", "01.00", false}, {"01.01", "01.00", true}};
constexpr PackageLayer kHkLayers[] = {{"01.00", "01.00", false}};

// The render size instructions of the USA 1.00 eboot: the size of the render buffer pool its offscreen targets come
// from, the three offscreen targets the graphics device creates, the two GPU buffer allocations sized from the same
// pair, the two viewports the frame setup sets, and the engine's packed float screen size: the one its 2D projection
// uses and the one its partial clears divide their render-target pixel positions by. All are sized for the base PS4
// 1920x1080 target; the game has no PS4 Pro path.
constexpr OslResolutionSite kUsaResolutionSites[] = {
    {0x6ab597, 7, {0xc7, 0x84, 0x24, 0xf8, 0x00, 0x00, 0x00}, 0x4000000, 0, 0, 0, 1},
    {0x6ac0b8, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6ac0bd, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6ac1e9, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6ac1ee, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6ac3a8, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6ac3ad, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6ac3c5, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6ac3ca, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6ac3de, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6ac3e3, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6accd0, 1, {0xb9}, 1920, 0, 0, 0, 0}, {0x6accd5, 2, {0x41, 0xb8}, 1080, 1, 0, 0, 0},
    {0x6ae682, 1, {0xb9}, 1920, 0, 0, 0, 0}, {0x6ae687, 2, {0x41, 0xb8}, 1080, 1, 0, 0, 0},
    {0x6b3d72, 2, {0x48, 0xb8}, 0x44f00000, 0, 0x44870000, 1, 0},
    {0x6b994d, 2, {0x48, 0xb9}, 0x44f00000, 0, 0x44870000, 1, 0},
};

// The Japanese eboots have the same seventeen instructions in the same functions; only their offsets differ.
constexpr OslResolutionSite kJapanBaseResolutionSites[] = {
    {0x6a2157, 7, {0xc7, 0x84, 0x24, 0xf8, 0x00, 0x00, 0x00}, 0x4000000, 0, 0, 0, 1},
    {0x6a2c78, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6a2c7d, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6a2da9, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6a2dae, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6a2f68, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6a2f6d, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6a2f85, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6a2f8a, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6a2f9e, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6a2fa3, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6a3890, 1, {0xb9}, 1920, 0, 0, 0, 0}, {0x6a3895, 2, {0x41, 0xb8}, 1080, 1, 0, 0, 0},
    {0x6a5242, 1, {0xb9}, 1920, 0, 0, 0, 0}, {0x6a5247, 2, {0x41, 0xb8}, 1080, 1, 0, 0, 0},
    {0x6aa932, 2, {0x48, 0xb8}, 0x44f00000, 0, 0x44870000, 1, 0},
    {0x6b050d, 2, {0x48, 0xb9}, 0x44f00000, 0, 0x44870000, 1, 0},
};

constexpr OslResolutionSite kJapan102ResolutionSites[] = {
    {0x6a8c07, 7, {0xc7, 0x84, 0x24, 0xf8, 0x00, 0x00, 0x00}, 0x4000000, 0, 0, 0, 1},
    {0x6a9728, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6a972d, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6a9859, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6a985e, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6a9a18, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6a9a1d, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6a9a35, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6a9a3a, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6a9a4e, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6a9a53, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6aa340, 1, {0xb9}, 1920, 0, 0, 0, 0}, {0x6aa345, 2, {0x41, 0xb8}, 1080, 1, 0, 0, 0},
    {0x6abcf2, 1, {0xb9}, 1920, 0, 0, 0, 0}, {0x6abcf7, 2, {0x41, 0xb8}, 1080, 1, 0, 0, 0},
    {0x6b13e2, 2, {0x48, 0xb8}, 0x44f00000, 0, 0x44870000, 1, 0},
    {0x6b6fbd, 2, {0x48, 0xb9}, 0x44f00000, 0, 0x44870000, 1, 0},
};

constexpr OslResolutionSite kEuBaseResolutionSites[] = {
    {0x6ac9b7, 7, {0xc7, 0x84, 0x24, 0xf8, 0x00, 0x00, 0x00}, 0x4000000, 0, 0, 0, 1},
    {0x6ad4d8, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6ad4dd, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6ad609, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6ad60e, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6ad7c8, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6ad7cd, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6ad7e5, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6ad7ea, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6ad7fe, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6ad803, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6ae0f0, 1, {0xb9}, 1920, 0, 0, 0, 0}, {0x6ae0f5, 2, {0x41, 0xb8}, 1080, 1, 0, 0, 0},
    {0x6afac2, 1, {0xb9}, 1920, 0, 0, 0, 0}, {0x6afac7, 2, {0x41, 0xb8}, 1080, 1, 0, 0, 0},
    {0x6b51b2, 2, {0x48, 0xb8}, 0x44f00000, 0, 0x44870000, 1, 0},
    {0x6badfd, 2, {0x48, 0xb9}, 0x44f00000, 0, 0x44870000, 1, 0},
};

constexpr OslResolutionSite kEu101ResolutionSites[] = {
    {0x6acb67, 7, {0xc7, 0x84, 0x24, 0xf8, 0x00, 0x00, 0x00}, 0x4000000, 0, 0, 0, 1},
    {0x6ad688, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6ad68d, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6ad7b9, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6ad7be, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6ad978, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6ad97d, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6ad995, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6ad99a, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6ad9ae, 1, {0xbe}, 1920, 0, 0, 0, 0}, {0x6ad9b3, 1, {0xba}, 1080, 1, 0, 0, 0},
    {0x6ae2a0, 1, {0xb9}, 1920, 0, 0, 0, 0}, {0x6ae2a5, 2, {0x41, 0xb8}, 1080, 1, 0, 0, 0},
    {0x6afc72, 1, {0xb9}, 1920, 0, 0, 0, 0}, {0x6afc77, 2, {0x41, 0xb8}, 1080, 1, 0, 0, 0},
    {0x6b5362, 2, {0x48, 0xb8}, 0x44f00000, 0, 0x44870000, 1, 0},
    {0x6bafad, 2, {0x48, 0xb9}, 0x44f00000, 0, 0x44870000, 1, 0},
};

// Skip intro: the same code in every build, at these offsets.
constexpr OslSkipIntroSites kUsaSkipIntro{0x52d, 0x66c36b, 0x1794bd, 0x146bb0, 0x97e8d0};
constexpr OslSkipIntroSites kJapanBaseSkipIntro{0x51d, 0x6632fb, 0x1781ad, 0x145af0, 0xa6eea0};
constexpr OslSkipIntroSites kJapan102SkipIntro{0x51d, 0x669c6b, 0x1784bd, 0x145df0, 0xa1b5e0};
constexpr OslSkipIntroSites kEuBaseSkipIntro{0x52d, 0x66d5bb, 0x17993d, 0x146e80, 0x965780};
constexpr OslSkipIntroSites kEu101SkipIntro{0x52d, 0x66d770, 0x179a1d, 0x146f60, 0x965950};

// Unlock Bookshelf: the Bookshelf code's calls to the save data getter, and the entry count's Special test.
constexpr OslBookshelfSites kUsaBookshelf{
    0x5c3050,
    0x576be7,
    {0x5e9bde, 0x5eaa36, 0x5eaa83, 0x5eb4de, 0x5eb536, 0x5eb626, 0x5eb676, 0x5eba04, 0x5eba74, 0x5ebc28, 0x5ebc7c,
     0x5ebd8c, 0x5ebed6, 0x5ec412},
    {0x5ec2c1, 0x5ec576},
    0};
constexpr OslBookshelfSites kJapanBaseBookshelf{
    0x5ba6e0,
    0x56f217,
    {0x5e11fe, 0x5e2056, 0x5e20a3, 0x5e2afe, 0x5e2b56, 0x5e2c46, 0x5e2c96, 0x5e3024, 0x5e308b, 0x5e323f, 0x5e3293,
     0x5e33a3, 0x5e34e6, 0x5e3a22},
    {0x5e38d1, 0x5e3b86},
    1};
constexpr OslBookshelfSites kJapan102Bookshelf{
    0x5c0c90,
    0x574f97,
    {0x5e786e, 0x5e86c6, 0x5e8713, 0x5e916e, 0x5e91c6, 0x5e92b6, 0x5e9306, 0x5e9694, 0x5e9704, 0x5e98b8, 0x5e990c,
     0x5e9a1c, 0x5e9b66, 0x5ea0a2},
    {0x5e9f51, 0x5ea206},
    0};
constexpr OslBookshelfSites kEuBaseBookshelf{
    0x5c3b70,
    0x577597,
    {0x5ea5fe, 0x5eb456, 0x5eb4a3, 0x5ebefe, 0x5ebf56, 0x5ec046, 0x5ec096, 0x5ec424, 0x5ec494, 0x5ec648, 0x5ec69c,
     0x5ec7ac, 0x5ec8f6, 0x5ece32},
    {0x5ecce1, 0x5ecf96},
    0};
constexpr OslBookshelfSites kEu101Bookshelf{
    0x5c3d10,
    0x577737,
    {0x5ea79e, 0x5eb5f6, 0x5eb643, 0x5ec09e, 0x5ec0f6, 0x5ec1e6, 0x5ec236, 0x5ec5c4, 0x5ec634, 0x5ec7e8, 0x5ec83c,
     0x5ec94c, 0x5eca96, 0x5ecfd2},
    {0x5ece81, 0x5ed136},
    0};

// The European executable picks its menu and subtitle archives from the system language (UK is its English). The USA
// and Japanese executables have one text set; Japan keeps being told the system language it was always told. English
// on a build without it and Portuguese (Brazil) run in a native slot that the port's text is served over. Korean (the
// official Korean release's text, localization/ko) is served over the Japanese slot, drawn in its fonts' kanji cells: the
// USA and European fonts have no room for Hangul.
constexpr TextLanguage kUsaLanguages[] = {
    {kEnglishKey, "English", 1, "US"},
    {kPortugueseBrazilKey, "Portuguese (Brazil)", 1, "US", TextSource::kPortTranslation},
};

constexpr TextLanguage kJapanLanguages[] = {
    {"japanese", "Japanese", 1, ""},
    {kEnglishKey, "English", 1, "", TextSource::kPortEnglish},
    {kPortugueseBrazilKey, "Portuguese (Brazil)", 1, "", TextSource::kPortTranslation},
    {kKoreanKey, "Korean", 1, "", TextSource::kPortTranslation},
};

constexpr TextLanguage kEuLanguages[] = {
    {kEnglishKey, "English", 1, "UK"},  {"french", "French", 2, "FR"},   {"german", "German", 4, "DE"},
    {"spanish", "Spanish", 3, "ES"},    {"italian", "Italian", 5, "IT"},
    {kPortugueseBrazilKey, "Portuguese (Brazil)", 3, "ES", TextSource::kPortTranslation},
};

constexpr TextLanguage kHkLanguages[] = {
    {"traditional_chinese", "Traditional Chinese", 10, "CN"},
    {kKoreanKey, "Korean", 9, "KO"},
    {kEnglishKey, "English", 10, "CN", TextSource::kPortEnglish},
    {kPortugueseBrazilKey, "Portuguese (Brazil)", 10, "CN", TextSource::kPortTranslation},
};

constexpr const char* kUsaDataFiles[] = {"Odin2_BT_US.CPK", "Odin2_OR_US.CPK", "Odin2_RE_US.CPK"};
constexpr const char* kUsa101DataFiles[] = {"Odin2_BT_US.CPK", "Odin2_OR_US.CPK", "Odin2_RE_US.CPK",
                                            "Odin2_US_PATCH1_RE_US.CPK"};
constexpr const char* kUsa101ExtraFiles[] = {"sce_discmap_patch.plt"};
constexpr const char* kJapanBaseDataFiles[] = {"Odin2_BOOT.CPK", "Odin2_OR.CPK", "Odin2_ORHD.CPK", "Odin2_RE.CPK"};
constexpr const char* kJapan102DataFiles[] = {"Odin2_BOOT.CPK", "Odin2_OR.CPK", "Odin2_ORHD.CPK", "Odin2_RE.CPK",
                                              "Odin2_PATCH1_OR.CPK", "Odin2_PATCH1_RE.CPK"};
constexpr const char* kJapan102ExtraFiles[] = {"sce_discmap_patch.plt"};

constexpr const char* kEuBaseDataFiles[] = {
    "Odin2_BT_DE.CPK", "Odin2_BT_ES.CPK", "Odin2_BT_FR.CPK", "Odin2_BT_IT.CPK", "Odin2_BT_UK.CPK",
    "Odin2_OR_DE.CPK", "Odin2_OR_ES.CPK", "Odin2_OR_FR.CPK", "Odin2_OR_IT.CPK", "Odin2_OR_UK.CPK",
    "Odin2_RE_DE.CPK", "Odin2_RE_ES.CPK", "Odin2_RE_FR.CPK", "Odin2_RE_IT.CPK", "Odin2_RE_UK.CPK",
};
constexpr const char* kEu101DataFiles[] = {
    "Odin2_BT_DE.CPK", "Odin2_BT_ES.CPK", "Odin2_BT_FR.CPK", "Odin2_BT_IT.CPK", "Odin2_BT_UK.CPK",
    "Odin2_OR_DE.CPK", "Odin2_OR_ES.CPK", "Odin2_OR_FR.CPK", "Odin2_OR_IT.CPK", "Odin2_OR_UK.CPK",
    "Odin2_RE_DE.CPK", "Odin2_RE_ES.CPK", "Odin2_RE_FR.CPK", "Odin2_RE_IT.CPK", "Odin2_RE_UK.CPK",
    "Odin2_EU_PATCH1_OR_DE.CPK", "Odin2_EU_PATCH1_OR_ES.CPK", "Odin2_EU_PATCH1_OR_FR.CPK", "Odin2_EU_PATCH1_OR_IT.CPK",
    "Odin2_EU_PATCH1_OR_UK.CPK", "Odin2_EU_PATCH1_RE_DE.CPK", "Odin2_EU_PATCH1_RE_ES.CPK", "Odin2_EU_PATCH1_RE_FR.CPK",
    "Odin2_EU_PATCH1_RE_IT.CPK", "Odin2_EU_PATCH1_RE_UK.CPK",
};
constexpr const char* kEu101ExtraFiles[] = {"sce_discmap_patch.plt"};

constexpr const char* kHkDataFiles[] = {"Odin2_BT_CN.CPK", "Odin2_OR_CN.CPK", "Odin2_RE_CN.CPK"};
constexpr KnownEntryProfile kHkPromptProfiles[] = {
    {"HK", "Interface.ftx", 4458000, 0xc2d4a197, 0xe47e29e5},
    {"HK", "GUI/HD_Interface.ftx", 4458000, 0xc2d4a197, 0xe47e29e5},
};

constexpr const char* kAsiaDataFiles[] = {"Odin2_BT_CN.CPK", "Odin2_OR_CN.CPK", "Odin2_RE_CN.CPK",
                                          "Odin2_BT_KO.CPK", "Odin2_OR_KO.CPK", "Odin2_RE_KO.CPK"};
constexpr KnownEntryProfile kAsiaPromptProfiles[] = {
    {"Asia", "Interface.ftx", 4458000, 0xc2d4a197, 0xe47e29e5},
    {"Asia", "GUI/HD_Interface.ftx", 4458000, 0xc2d4a197, 0xe47e29e5},
};

constexpr GameBuild kGameBuilds[] = {
    {
        "CUSA05083",
        "UP0177-CUSA05083_00-ODINSPHERELE0000",
        "1.00",
        "CUSA05083-1.00",
        "7c517194aba4e5eea55d9197efae47d1567bd785b8c0dced7d1b0f4028d3eed6",
        {},
        kUsaDataFiles,
        "CUSA05083 1.00 USA",
        "USA",
        kUsaLayers,
        kUsaResolutionSites,
        0x5441b7,
        &kUsaSkipIntro,
        &kUsaBookshelf,
        kUsaLanguages,
        ExecutableMapping::kTable,
        TextLanguageMode::kSelectable,
    },
    {
        "CUSA05083",
        "UP0177-CUSA05083_00-ODINSPHERELE0000",
        "1.01",
        "CUSA05083-1.01",
        "2865b6cec33f2515def173c1ed0c03afc27a1cd5fad1b0d0f516b4527aba9a88",
        kUsa101ExtraFiles,
        kUsa101DataFiles,
        "CUSA05083 1.01 USA",
        "USA",
        kUsa101Layers,
        {},
        0,
        nullptr,
        nullptr,
        kUsaLanguages,
        ExecutableMapping::kScanned,
        TextLanguageMode::kSelectable,
        "01.01",
    },
    {
        "CUSA01290",
        "JP0005-CUSA01290_00-ODINSPHERELE0000",
        "1.00",
        "CUSA01290-1.00",
        "d0add7e35bc5f58d5c9017fdce0878006c32f944fa8eb3d7ce62671257f5bcc7",
        {},
        kJapanBaseDataFiles,
        "CUSA01290 1.00 Japan",
        "Japan",
        kJapanBaseLayers,
        kJapanBaseResolutionSites,
        0x53cea7,
        &kJapanBaseSkipIntro,
        &kJapanBaseBookshelf,
        kJapanLanguages,
        ExecutableMapping::kTable,
        TextLanguageMode::kSelectable,
    },
    {
        "CUSA01290",
        "JP0005-CUSA01290_00-ODINSPHERELE0000",
        "1.02",
        "CUSA01290-1.02",
        "db96b839fe31adba4b3eb3547202f761d34881325c2fea650c4c020eded5d071",
        kJapan102ExtraFiles,
        kJapan102DataFiles,
        "CUSA01290 1.02 Japan",
        "Japan",
        kJapan102Layers,
        kJapan102ResolutionSites,
        0x542827,
        &kJapan102SkipIntro,
        &kJapan102Bookshelf,
        kJapanLanguages,
        ExecutableMapping::kTable,
        TextLanguageMode::kSelectable,
    },
    {
        "CUSA05262",
        "EP1063-CUSA05262_00-ODINSPHERELE0000",
        "1.00",
        "CUSA05262-1.00",
        "3e6b1741e8a404d0f8fbe10bce93c6887974566f5be09ef1bddc22a00ba29feb",
        {},
        kEuBaseDataFiles,
        "CUSA05262 1.00 Europe",
        "Europe",
        kEuBaseLayers,
        kEuBaseResolutionSites,
        0x544ba7,
        &kEuBaseSkipIntro,
        &kEuBaseBookshelf,
        kEuLanguages,
        ExecutableMapping::kTable,
        TextLanguageMode::kSelectable,
    },
    {
        "CUSA05262",
        "EP1063-CUSA05262_00-ODINSPHERELE0000",
        "1.01",
        "CUSA05262-1.01",
        "572bf21e57febee415d739cded5516def9ca81e867ad3184c989367248edcd7e",
        kEu101ExtraFiles,
        kEu101DataFiles,
        "CUSA05262 1.01 Europe",
        "Europe",
        kEu101Layers,
        kEu101ResolutionSites,
        0x544c87,
        &kEu101SkipIntro,
        &kEu101Bookshelf,
        kEuLanguages,
        ExecutableMapping::kTable,
        TextLanguageMode::kSelectable,
    },
    {
        "CUSA03873",
        "HP0177-CUSA03873_00-ODINSPHERELE0000",
        "1.00",
        "CUSA03873-1.00",
        "8c483dc2c06d958ccd84bdbf726df6d23e31592c7c1bb39eb5425718b5bc1eb3",
        {},
        kHkDataFiles,
        "CUSA03873 1.00 HK",
        "HK",
        kHkLayers,
        {},
        0,
        nullptr,
        nullptr,
        kHkLanguages,
        ExecutableMapping::kScanned,
        TextLanguageMode::kSelectable,
        nullptr,
        kHkPromptProfiles,
        "Asia/Hong Kong",
    },
    // Another Asian release of the same package identity, with Korean archives: told apart from HK by its eboot.bin.
    {
        "CUSA03873",
        "HP0177-CUSA03873_00-ODINSPHERELE0000",
        "1.00",
        "CUSA03873-1.00-Asia",
        "85ea2e4396b94a7b228d11e35a267f401cb2957bd116b3a5d23f5b3cb15a2fb2",
        {},
        kAsiaDataFiles,
        "CUSA03873 1.00 Asia",
        "Asia",
        kHkLayers,
        {},
        0,
        nullptr,
        nullptr,
        kHkLanguages,
        ExecutableMapping::kScanned,
        TextLanguageMode::kSelectable,
        nullptr,
        kAsiaPromptProfiles,
        "Asia/Hong Kong",
    },
};

bool SameLayer(const PackageLayer& a, const PackageLayer& b) {
    return std::string_view(a.app_ver) == b.app_ver && std::string_view(a.sfo_version) == b.sfo_version &&
           a.update == b.update;
}

constexpr TextLanguage kDefaultLanguage{"english", "English", 1};

} // namespace

std::span<const GameBuild> SupportedBuilds() {
    return kGameBuilds;
}

std::span<const TextLanguage> TextLanguagesOf(const GameBuild* build) {
    return build ? build->text_languages : std::span<const TextLanguage>{};
}

std::vector<const TextLanguage*> TextLanguageDisplayOrder(const GameBuild* build) {
    std::vector<const TextLanguage*> order;
    for (const TextLanguage& language : TextLanguagesOf(build)) {
        order.push_back(&language);
    }
    const auto rank = [](const TextLanguage* language) {
        return language->key == kEnglishKey ? 0 : language->key == kPortugueseBrazilKey ? 1 : 2;
    };
    std::stable_sort(order.begin(), order.end(), [&](const TextLanguage* a, const TextLanguage* b) {
        return rank(a) != rank(b) ? rank(a) < rank(b) : rank(a) == 2 && a->name < b->name;
    });
    return order;
}

const TextLanguage& ResolveTextLanguage(const GameBuild* build, std::string_view key) {
    const std::span<const TextLanguage> languages = TextLanguagesOf(build);
    for (const TextLanguage& language : languages) {
        if (language.key == key) {
            return language;
        }
    }
    return languages.empty() ? kDefaultLanguage : languages.front();
}

const PackageLayer& FinishedLayer(const GameBuild& build) {
    return build.layers.back();
}

std::string BuildMetadataText(const GameBuild& build) {
    const PackageLayer& finished = FinishedLayer(build);
    return "APP_VER " + DisplayVersion(finished.app_ver) + " \xC2\xB7 VERSION " + DisplayVersion(finished.sfo_version);
}

const GameBuild* BaseBuildOf(const GameBuild& build, std::span<const GameBuild> builds) {
    if (build.layers.size() < 2) {
        return nullptr;
    }
    for (const GameBuild& candidate : builds) {
        if (std::string_view(candidate.title_id) == build.title_id && candidate.layers.size() == 1 &&
            SameLayer(candidate.layers.front(), build.layers.front())) {
            return &candidate;
        }
    }
    return nullptr;
}

const GameBuild* UpdateBuildOf(const GameBuild& build, std::span<const GameBuild> builds) {
    const GameBuild* found = nullptr;
    for (const GameBuild& candidate : builds) {
        if (std::string_view(candidate.title_id) != build.title_id || candidate.layers.size() <= build.layers.size()) {
            continue;
        }
        if (!std::equal(build.layers.begin(), build.layers.end(), candidate.layers.begin(), SameLayer)) {
            continue;
        }
        if (!found || candidate.layers.size() > found->layers.size()) {
            found = &candidate;
        }
    }
    return found;
}

std::vector<const GameBuild*> SamePackageBuilds(const GameBuild& build, std::span<const GameBuild> builds) {
    const auto same_merged = [](const char* a, const char* b) {
        return a == b || (a && b && std::string_view(a) == b);
    };
    std::vector<const GameBuild*> found;
    for (const GameBuild& candidate : builds) {
        if (std::string_view(candidate.title_id) == build.title_id && std::string_view(candidate.content_id) == build.content_id &&
            std::equal(candidate.layers.begin(), candidate.layers.end(), build.layers.begin(), build.layers.end(), SameLayer) &&
            same_merged(candidate.merged_sfo_version, build.merged_sfo_version)) {
            found.push_back(&candidate);
        }
    }
    return found;
}

const GameBuild* BuildWithEboot(const GameBuild& build, std::string_view sha256, std::span<const GameBuild> builds) {
    for (const GameBuild* candidate : SamePackageBuilds(build, builds)) {
        if (candidate->eboot_sha256 == sha256) {
            return candidate;
        }
    }
    return nullptr;
}

std::string SupportedBuildsText() {
    const std::span<const GameBuild> builds = SupportedBuilds();
    std::string text;
    for (size_t i = 0; i < builds.size(); ++i) {
        if (i > 0) {
            text += i + 1 == builds.size() ? " and " : ", ";
        }
        text += builds[i].label;
    }
    return text;
}

} // namespace osl
