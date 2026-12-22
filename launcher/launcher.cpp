#include "osl_launcher.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <cfloat>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <imgui.h>

#include "trg/headers.h"
#include "trg/launcher.h"
#include "trg/platform.h"

#include "osl_accent.h"
#include "osl_displays.h"
#include "osl_graphics.h"
#include "osl_png.h"
#include "osl_resolution.h"
#include "cheats_page.h"
#include "controller_prompts.h"
#include "game_files.h"
#include "game_install.h"
#include "header_art.h"
#include "host.h"
#include "incident_page.h"
#include "launcher_quit.h"
#include "localization/ui_text.h"
#include "options.h"
#include "other_process.h"
#include "pad_capture.h"
#include "package_browser.h"
#include "page_icons.h"
#include "placement.h"
#include "play_gate.h"
#include "problem_dialog.h"
#include "runtime_log.h"
#include "prompts_patch.h"
#include "save_page.h"
#include "title_exit_assets.h"
#include "title_patch.h"
#include "settings.h"
#include "shift_key.h"
#include "trophy_page.h"
#include "update_config.h"
#include "updater/update_platform.h"
#include "updater/update_ui.h"
#include "utf8.h"

#ifndef OSL_PORT_VERSION
#define OSL_PORT_VERSION "unknown"
#endif
#define OSL_TRG_LAUNCHER_VERSION "1.1.0"

// Dear ImGui's SDL3 backend; it is not declared in its header.
ImGuiKey ImGui_ImplSDL3_KeyEventToImGuiKey(SDL_Keycode keycode, SDL_Scancode scancode);

namespace osl {
namespace {

ImVec4 PaletteColor(int red, int green, int blue, float alpha = 1.0f) {
    return ImVec4(red / 255.0f, green / 255.0f, blue / 255.0f, alpha);
}

const ImVec4 kAccent = PaletteColor(kAccentRed, kAccentGreen, kAccentBlue);
const ImVec4 kAccentHot = PaletteColor(kAccentHotRed, kAccentHotGreen, kAccentHotBlue);
const ImVec4 kAccentPressed = PaletteColor(kAccentPressedRed, kAccentPressedGreen, kAccentPressedBlue);
const ImVec4 kAccentSubtle = PaletteColor(kAccentSubtleRed, kAccentSubtleGreen, kAccentSubtleBlue);
constexpr double kPlayFeedbackSeconds = 0.4;
constexpr char kPortTitle[] = "Odin Sphere Leifthrasir PC";
const std::string kPortUrl = std::string("https://") + kPortRepository;

ImGuiKey ImGuiKeyOf(int scancode) {
    const SDL_Keycode keycode = SDL_GetKeyFromScancode(static_cast<SDL_Scancode>(scancode), SDL_KMOD_NONE, false);
    return ImGui_ImplSDL3_KeyEventToImGuiKey(keycode, static_cast<SDL_Scancode>(scancode));
}

// The physical key behind a key ImGui reported; 0 when none is bindable.
int ScancodeOf(ImGuiKey key) {
    for (int scancode = 1; scancode < SDL_SCANCODE_COUNT; ++scancode) {
        if (osl_key_bindable(scancode) && ImGuiKeyOf(scancode) == key) {
            return scancode;
        }
    }
    return 0;
}

std::string GameFilesHelp() {
    return TrValue("Select your own legally obtained Odin Sphere Leifthrasir package (.pkg). Supported: " +
                   SupportedBuildsText() +
                   ". The game is unpacked into the game folder next to the program (about 4 GB). No game files are "
                   "included. Reinstalling keeps your saves and settings.");
}
#ifdef _WIN32
constexpr char kShowLauncherHelp[] = "Off starts the game directly. Hold Shift while starting to bring it back.";
#else
constexpr char kShowLauncherHelp[] =
    "Off starts the game directly. Hold Shift while starting, or start the program with --launcher, to bring it back.";
#endif
constexpr char kWindowSizeHelp[] =
    "The game window's size in pixels in Windowed mode. The picture keeps its shape: other window shapes get black bars.";
constexpr char kGraphicsCardHelp[] =
    "The graphics card the Vulkan renderer runs the game on. If the selected card is no longer available, the first "
    "card in the list is used. OpenGL and Direct3D 11 use the system's default graphics adapter.";
#ifdef _WIN32
constexpr char kRendererHelp[] =
    "Vulkan is the supported renderer. OpenGL and Direct3D 11 are experimental and render only part of the game's "
    "features. Direct3D 11 is intended mainly for Windows systems where Vulkan or OpenGL has problems. Auto uses "
    "Vulkan, and OpenGL when this system cannot run Vulkan. It takes effect the next time the game starts.";
#else
constexpr char kRendererHelp[] =
    "Vulkan is the supported renderer. OpenGL is experimental and renders only part of the game's features. Auto uses "
    "Vulkan, and OpenGL when this system cannot run Vulkan. It takes effect the next time the game starts.";
#endif
constexpr char kMonitorHelp[] = "The display the game opens on.";
constexpr char kVSyncHelp[] = "On prevents tearing. Off allows it, for the lowest latency and G-Sync/FreeSync.";
constexpr char kPresentationHelp[] =
    "Controls how the rendered image fits a window or display with a different aspect ratio.";
constexpr char kUpscaleHelp[] =
    "Enlarges the game's picture to a bigger window with AMD FidelityFX Super Resolution 1. It has no effect when the "
    "window is the size of the render resolution or smaller. Vulkan renderer only.";
constexpr char kSharpenHelp[] =
    "Sharpens the final picture (AMD RCAS). It applies when the window is the size of the render resolution, or "
    "together with FSR 1 in a bigger window. Vulkan renderer only.";
constexpr char kAntiAliasingHelp[] =
    "SMAA smooths jagged edges on the finished picture, at a small cost in performance. Vulkan renderer only.";
constexpr char kAnisotropyHelp[] =
    "Sharper textures on floors and walls seen at an angle. Game uses the game's own filtering.";
constexpr char kTextLanguageHelp[] = "Language used by game menus and subtitles.";
constexpr char kSkipIntroHelp[] = "Starts directly at the title screen, skipping the startup notice, logos and intro.";
constexpr char kUnlockBookshelfHelp[] =
    "Unlocks the Bookshelf from the start of the game and unlocks every entry, including Prophecies, Alchemy, Notes, "
    "Cafe and Kitchen recipes, and Special artwork";
constexpr char kAspectRatioHelp[] = "Sets the game's target rendering shape and the Window size choices.";
constexpr char kRestrictedAspectRatioHelp[] =
    "This game build renders at 16:9; the other aspect ratios are not available for it.";
constexpr char kRenderResolutionHelp[] =
    "The resolution the game renders at. It is separate from the window size: the picture is scaled to the window. "
    "1440p and above need a powerful graphics card.";
constexpr char kRestrictedRenderResolutionHelp[] =
    "This game build renders at its original size; the custom render resolutions are not available for it.";
constexpr char kFrameRateHelp[] =
    "60 FPS is the original game rate. 30 shows every second frame. Faster targets show the last frame again until the "
    "next one: the game still makes 60 new frames a second, so game speed and motion are unchanged. Unlimited repeats "
    "as often as the display allows, up to 480 a second. VSync keeps it at the display's refresh rate. Applies to "
    "Vulkan, OpenGL and Direct3D 11.";
constexpr char kShowFpsTitleHelp[] =
    "Shows the rate the window is presented at in its title: Odin Sphere Leifthrasir | FPS: 60.00. It counts repeated "
    "frames, so it follows the Frame rate setting.";
constexpr char kShowResolutionTitleHelp[] =
    "Shows the game's render resolution in the window title: Odin Sphere Leifthrasir | 1920x1080";
constexpr char kFrameCounterHelp[] = "Shows the game's frame rate in the corner. F2 toggles it while playing.";
constexpr char kPortHotkeysHelp[] =
    "Cheats menu opens the in-game cheats while playing. Window mode switches between Windowed and Borderless Fullscreen.";
constexpr char kControllerPromptsHelp[] = "The button images shown in the game's prompts. They do not change the bindings.";
constexpr char kControllerBindingsHelp[] =
    "Click a row, then press a controller button or pull a trigger. Esc cancels. Each row is a PlayStation button, "
    "which is what the game receives; the controller button shown presses it. The bindings apply to every connected "
    "controller, and a controller button can be used for more than one row.";
constexpr char kActionBindingsHelp[] =
    "The game's prompts show the controller button of each row. To choose which button an action uses, such as Evade on "
    "B, open Button Config in the game's own options: the prompts follow it too.";
constexpr char kSharedPadHelp[] = "Another row uses the same controller button: one press sends both.";

std::string RequestedRenderer(const OslLauncherConfig& config) {
    return config.launcher_renderer && *config.launcher_renderer ? config.launcher_renderer : std::string(kLauncherRendererAuto);
}

bool SoftwareRecovery(const OslLauncherConfig& config) {
    return RequestedRenderer(config) == kLauncherRendererSoftware;
}

// A launcher window opened from the user folder remembers a renderer attempt that never returned (kRendererMarker).
void RecordRendererAttempts(HostOptions& options, const OslLauncherConfig& config) {
    options.renderer_marker = PathFromUtf8(config.user_dir ? config.user_dir : "user") / kRendererMarker;
    options.another_instance = [] { return OtherProcessRunning(trg::update::CurrentExecutablePath()); };
}

std::vector<std::string> ListGpuNames() {
    char names[16][256] = {};
    const int count = osl_gpu_names(names, 16);
    return {names, names + count};
}

trg::Theme LauncherTheme() {
    trg::Theme theme = trg::Theme::Midnight().WithAccent(kAccent);
    theme.accent_hot = kAccentHot;
    theme.on_accent = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
    theme.frame_active = kAccentPressed;
    theme.popup = ImVec4(kAccentSubtle.x, kAccentSubtle.y, kAccentSubtle.z, 0.99f);
    // Warnings stay red-orange so they are never mistaken for the ruby accent.
    theme.warn = ImVec4(0.47f, 0.18f, 0.10f, 1.0f);
    theme.warn_dot = ImVec4(1.0f, 0.45f, 0.30f, 1.0f);
    return theme;
}

trg::HeaderPainter LauncherHeader(std::function<ImTextureID(int, int)> art, float art_aspect) {
    const trg::HeaderPainter gradient =
        trg::headers::Gradient(IM_COL32(10, 12, 24, 255),
                               IM_COL32(kAccentSubtleRed, kAccentSubtleGreen, kAccentSubtleBlue, 255),
                               IM_COL32(kAccentPressedRed / 2, kAccentPressedGreen / 2, kAccentPressedBlue / 2, 255),
                               IM_COL32(6, 8, 14, 255));
    return [gradient, art = std::move(art), art_aspect](const trg::HeaderContext& c) {
        gradient(c);
        if (art_aspect <= 0.0f) {
            return;
        }
        const HeaderArtRect rect = PlaceHeaderArt(c.min.y, c.max.x, c.max.y, art_aspect);
        const float framebuffer = std::max(ImGui::GetIO().DisplayFramebufferScale.x, 1.0f);
        const ImTextureID texture = art(static_cast<int>((rect.max_x - rect.min_x) * framebuffer + 0.5f),
                                        static_cast<int>((rect.max_y - rect.min_y) * framebuffer + 0.5f));
        if (texture == ImTextureID{}) {
            return;
        }
        for (const HeaderArtStrip& strip : SplitHeaderArt(rect)) {
            c.draw->AddImage(ImTextureRef(texture), ImVec2(strip.min_x, rect.min_y), ImVec2(strip.max_x, rect.max_y),
                             ImVec2(strip.min_u, 0.0f), ImVec2(strip.max_u, 1.0f));
        }
    };
}

__attribute__((format(printf, 1, 2))) void Log(const char* format, ...) {
    std::printf("Launcher: ");
    va_list args;
    va_start(args, format);
    std::vprintf(format, args);
    va_end(args);
    std::printf("\n");
}

bool LoadLauncherImage(const char* file, OslPng::Image& image) {
    const char* base = SDL_GetBasePath();
    if (!base) {
        return false;
    }
    const std::filesystem::path path = PathFromUtf8(base) / "assets" / "launcher" / file;
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        Log("launcher image not found: %s", Utf8(path).c_str());
        return false;
    }
    const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!OslPng::DecodeRgba(bytes.data(), bytes.size(), image)) {
        Log("launcher image could not be decoded: %s", Utf8(path).c_str());
        return false;
    }
    return true;
}

ImTextureID LoadSponsorIcon(LauncherHost& host) {
    OslPng::Image image;
    if (!LoadLauncherImage("sponsor-heart.png", image)) {
        return ImTextureID{};
    }
    // Transparent texels are white too, so linear filtering does not darken the heart's edge.
    for (size_t i = 0; i + 3 < image.rgba.size(); i += 4) {
        if (image.rgba[i + 3] == 0) {
            image.rgba[i] = image.rgba[i + 1] = image.rgba[i + 2] = 255;
        }
    }
    return host.CreateTexture(image.rgba.data(), image.width, image.height);
}

const char* StatusTitle(GameFileState state) {
    switch (state) {
    case GameFileState::kValid: return "Ready to play";
    case GameFileState::kMissing: return "Game files needed";
    case GameFileState::kDifferentVersion: return "Different version of Odin Sphere Leifthrasir";
    case GameFileState::kReadError: return "Could not read the game files";
    }
    return "";
}

std::string StatusDetail(GameFileState state) {
    switch (state) {
    case GameFileState::kValid: return "";
    case GameFileState::kMissing: return "Install the game from your own .pkg file.";
    case GameFileState::kDifferentVersion: return "Install a supported build from your own .pkg file.";
    case GameFileState::kReadError: return "Check that the game folder can be read, then install again.";
    }
    return "";
}

GameCheck CheckAndLog(const GamePaths& paths) {
    const GameCheck check = CheckGameFiles(paths);
    Log("game files in %s: %s%s%s%s", Utf8(paths.app0).c_str(), StateName(check.state), check.detail.empty() ? "" : " (",
        check.detail.c_str(), check.detail.empty() ? "" : ")");
    if (check.build) {
        Log("build %s", check.build->label);
    }
    if (!check.eboot_sha256.empty()) {
        Log("eboot.bin SHA-256 %s", check.eboot_sha256.c_str());
    }
    return check;
}

// Portuguese (Brazil) only when the pending Menu & Subtitles choice is it; English for every other language.
void UseTextLanguageOf(const trg::SettingsStore& settings) {
    localization::SetActiveLanguage(settings.Get(kTextLanguageKey, kEnglishKey));
}

std::filesystem::path SettingsPath(const OslLauncherConfig& config) {
    if (config.settings_file && *config.settings_file) {
        return PathFromUtf8(config.settings_file);
    }
    return PathFromUtf8(config.user_dir ? config.user_dir : "user") / "osl.ini";
}

enum class Outcome { kRunning, kPlay, kQuit };

class LauncherApp {
public:
    LauncherApp(const OslLauncherConfig& config, LauncherSettings& settings, GamePaths paths, GameCheck check)
        : config_(config), settings_(settings), paths_(std::move(paths)), files_(check.state), build_(check.build),
          features_(FeaturesOf(check.build, paths_.image_dir)) {}

    const std::string& failure_text() const { return host_.FailureText(); }

    // Runs the launcher window until Play or Quit. False when no window could be opened.
    bool Run(Outcome& outcome) {
        HostOptions options;
        options.title = kGameTitle;
        const WindowPlacement saved = ReadPlacement(settings_);
        if (PlacementIsSet(saved)) {
            options.restore = saved;
        }
        // OSL_LAUNCHER_SHOTS=<folder>: every page into the folder, hidden, then quit (development aid).
        const char* shots = std::getenv("OSL_LAUNCHER_SHOTS");
        options.hidden = shots != nullptr;
        options.renderer = RequestedRenderer(config_);
        if (!options.hidden) {
            RecordRendererAttempts(options, config_);
        }
        if (!host_.Open(options)) {
            return false;
        }
        displays_ = ListDisplays();
        if (!SoftwareRecovery(config_)) {
            gpu_names_ = ListGpuNames();
        }
        SelectListedGpu();
        prompts_installed_ = InstalledPrompts();
        Log("controller prompts: %s installed", PromptStyleKey(prompts_installed_));
        placement_ = PlacementTracker(host_.Restored());
        fonts_ = trg::LoadSystemFonts(trg::layout::kTextBody);
        if (LoadLauncherImage("header-art.png", header_art_image_)) {
            header_art_aspect_ = float(header_art_image_.width) / float(header_art_image_.height);
        }
        sponsor_icon_ = LoadSponsorIcon(host_);
        trophy_page_ = std::make_unique<TrophyPage>(host_, UserDir());
        save_page_ = std::make_unique<SavePage>(UserDir(), SaveHooks());
        incident_page_ = std::make_unique<IncidentPage>(IncidentPlaces());
        incident_page_->CheckReports();
        trg::SetTranslator(&localization::TranslateLauncherText);
        UseTextLanguageOf(settings_);
        launcher_ = std::make_unique<trg::Launcher>(MakeConfig());
        trg::update::UpdateConfig update_config = MakeUpdateConfig(InstallDir(), OSL_PORT_VERSION);
        update_config.keep_log = runtime_log_keep;
        updater_ = std::make_unique<trg::update::UpdateController>(std::move(update_config));
        updater_->StartCheck();
        ApplySavedPrompts();

        outcome = Outcome::kRunning;
        host_.BeginFrame();
        outcome = Frame();
        host_.EndFrame(LauncherTheme().bg);
        host_.Show();
        Log("shown");

        while (outcome == Outcome::kRunning) {
            if (!host_.WaitForFrame()) {
                outcome = Outcome::kQuit;
                break;
            }
            host_.BeginFrame();
            outcome = Frame();
            std::string shot;
            if (shots) {
                constexpr int kFramesPerPage = 8;
                const int page = frames_ / kFramesPerPage;
                if (page >= static_cast<int>(std::size(kPageOrder))) {
                    outcome = Outcome::kQuit;
                } else if (frames_ % kFramesPerPage == 0) {
                    launcher_->GoToPage(page);
                } else if (frames_ % kFramesPerPage == kFramesPerPage - 1) {
                    shot = std::string(shots) + "/page_" + std::to_string(page) + "_" + PageName(kPageOrder[page]) + ".png";
                }
                ++frames_;
            }
            host_.EndFrame(LauncherTheme().bg, shot.empty() ? nullptr : shot.c_str());
        }
        SavePlacement(placement_.Flush());
        if (updater_) {
            updater_->Cancel();
            if (updater_->Busy()) {
                // A network call in flight is abandoned, not joined: the launcher must not wait for GitHub.
                updater_.release();
            }
        }
        launcher_.reset();
        trophy_page_.reset();
        save_page_.reset();
        incident_page_.reset();
        controllers_.Close();
        host_.Close();
        Log(outcome == Outcome::kPlay ? "closed, starting the game" : "closed");
        return true;
    }

private:
    Outcome Frame() {
        UseTextLanguageOf(settings_);
        TrackPlacement();
        PollInstall();
        PollPrompts();
        updater_->Poll();
        if (play_.starting() && ImGui::GetTime() - play_started_ >= kPlayFeedbackSeconds) {
            return Outcome::kPlay;
        }
        ImGuiIO& io = ImGui::GetIO();
        PollPadCapture();
        if (play_.starting()) {
            io.ClearInputKeys();
            io.ClearInputMouse();
        }
        ImGui::BeginDisabled(play_.starting());
        const trg::Result result = launcher_->Frame();
        ImGui::EndDisabled();
        if (result == trg::Result::kNone && !play_.starting() &&
            HandleUpdateAction(trg::update::DrawUpdateBanner(updater_->snapshot(), launcher_->config().theme, fonts_,
                                                             HeaderTextRight()))) {
            return Outcome::kQuit;
        }
        if (const std::optional<std::filesystem::path> picked = browser_.Draw(fonts_.regular, fonts_.size, LauncherTheme())) {
            if (browser_save_pick_) {
                save_page_->Picked(*browser_save_pick_, *picked);
            } else {
                StartInstall(Utf8(*picked));
            }
        }
        if (!browser_.active()) {
            browser_save_pick_.reset();
        }
        if (play_.starting()) {
            DrawStartingMessage();
        }
        problem_.Draw(fonts_, LauncherTheme());
        switch (result) {
        case trg::Result::kPlay:
            RequestPlay();
            break;
        case trg::Result::kQuit:
            if (!play_.starting() && LauncherQuitAllowed(ImGui::IsKeyPressed(ImGuiKey_Escape, false))) {
                return Outcome::kQuit;
            }
            break;
        case trg::Result::kNone:
            break;
        }
        return Outcome::kRunning;
    }

    static std::filesystem::path InstallDir() {
        const std::filesystem::path executable = trg::update::CurrentExecutablePath();
        return executable.has_parent_path() ? executable.parent_path() : std::filesystem::current_path();
    }

    // Where TRG's header text ends (Launcher::DrawHeader's layout), so the update banner leaves it uncovered.
    float HeaderTextRight() const {
        ImGui::PushFont(fonts_.regular, fonts_.size);
        const float s = ImGui::GetFontSize() / fonts_.size;
        ImGui::PopFont();
        const trg::Branding& branding = launcher_->config().branding;
        const float header = trg::layout::HeaderHeight(ImGui::GetMainViewport()->Size.y, s);
        const float title_size = std::clamp(header * 0.34f, 30 * s, 44 * s);
        ImFont* bold = fonts_.bold ? fonts_.bold : fonts_.semibold ? fonts_.semibold : fonts_.regular;
        ImFont* semibold = fonts_.semibold ? fonts_.semibold : bold;
        float subtitle = 0.0f;
        for (const trg::SubtitleSegment& segment : branding.subtitle_segments) {
            subtitle += semibold->CalcTextSizeA(15 * s, FLT_MAX, 0.0f, Tr(segment.text.c_str())).x;
        }
        const float title = bold->CalcTextSizeA(title_size, FLT_MAX, 0.0f, branding.title.c_str()).x;
        return 26 * s + std::max(title, subtitle) + 26 * s;
    }

    // True when the update helper was started and the launcher must quit so it can replace the program.
    bool HandleUpdateAction(trg::update::UpdateUiAction action) {
        switch (action) {
        case trg::update::UpdateUiAction::kDownload:
            updater_->StartDownload();
            return false;
        case trg::update::UpdateUiAction::kRetry:
            if (!updater_->RetryNeedsInstall()) {
                updater_->Retry();
                return false;
            }
            return ReadyToInstallUpdate() && updater_->Retry();
        case trg::update::UpdateUiAction::kRestart:
            return ReadyToInstallUpdate() && updater_->BeginInstall();
        case trg::update::UpdateUiAction::kNone:
            return false;
        }
        return false;
    }

    // The game files and the settings are settled before the helper replaces the program.
    bool ReadyToInstallUpdate() {
        if (install_.running() || prompts_.running()) {
            launcher_->SetStatus("Wait for the game file changes to finish.", 5.0);
            return false;
        }
        if (!launcher_->Save()) {
            return false;
        }
        SavePlacement(placement_.Flush());
        Log("settings saved, installing the update");
        return true;
    }

    // PLAY saves the settings once here, then starts the transition. A failed save keeps the launcher open.
    void RequestPlay() {
        if (play_.starting()) {
            return;
        }
        Recheck();
        if (files_ == GameFileState::kValid && !GraphicsUsable()) {
            return;
        }
        const bool busy = install_.running() || prompts_.running();
        switch (play_.Request(busy, files_ == GameFileState::kValid, [this] { return launcher_->Save(); })) {
        case PlayRequest::kStarting:
            play_started_ = ImGui::GetTime();
            launcher_->SetStatus("", 0.0);
            Log("settings saved, starting the game");
            break;
        case PlayRequest::kFilesNotReady:
            launcher_->SetStatus(std::string(Tr(StatusTitle(files_))) + ". " + Tr("Install the game files first."),
                                 6.0);
            break;
        case PlayRequest::kBusy:
            launcher_->SetStatus("Wait for the game file changes to finish.", 6.0);
            break;
        case PlayRequest::kSaveFailed:
            Log("could not save the settings");
            break;
        }
    }

    bool GraphicsUsable() {
        if (!config_.check_graphics) {
            return true;
        }
        char cause[320] = "", advice[320] = "";
        if (config_.check_graphics(cause, sizeof(cause), advice, sizeof(advice))) {
            return true;
        }
        problem_.Show(cause, advice);
        Log("this system cannot run the game, staying open");
        return false;
    }

    void Recheck() {
        const GameCheck check = CheckAndLog(paths_);
        files_ = check.state;
        build_ = check.build;
        features_ = FeaturesOf(build_, paths_.image_dir);
    }

    void TrackPlacement() {
        const auto state = host_.State();
        if (!state) {
            return;
        }
        placement_.Observe(*state, host_.Fullscreen(), ImGui::GetTime());
        SavePlacement(placement_.TakeSettled(ImGui::GetTime()));
    }

    void SavePlacement(const std::optional<WindowPlacement>& placement) {
        if (placement && !settings_.SaveNow(PlacementValues(*placement))) {
            Log("could not save the launcher window placement");
        }
    }

    void DrawStartingMessage() {
        const char* const kText = Tr("Settings saved. Starting game...");
        ImGui::PushFont(fonts_.semibold, fonts_.size * 1.25f);
        const float size = ImGui::GetFontSize();
        const ImVec2 text_size = ImGui::CalcTextSize(kText);
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        const ImVec2 pos(viewport->Pos.x + (viewport->Size.x - text_size.x) * 0.5f,
                         viewport->Pos.y + (viewport->Size.y - text_size.y) * 0.5f);
        ImGui::GetForegroundDrawList()->AddText(ImGui::GetFont(), size, pos, ImGui::GetColorU32(kAccent), kText);
        ImGui::PopFont();
    }

    trg::LauncherConfig MakeConfig() {
        trg::LauncherConfig c;
        c.settings = &settings_;
        c.save_on_play = false;
        c.theme = LauncherTheme();
        c.fonts = fonts_;
        c.branding.title = "ODIN SPHERE LEIFTHRASIR";
        c.branding.subtitle_color = kAccent;
        c.branding.subtitle_segments = {
            {"PC PORT   \xC2\xB7   ", ""},
            {"v" OSL_PORT_VERSION "   \xC2\xB7   ", ""},
            {"BY SAULOB", kAuthorUrl},
        };
        c.branding.background = LauncherHeader([this](int width, int height) { return HeaderArtTexture(width, height); },
                                               header_art_aspect_);
        c.sponsor = {"Sponsor on GitHub", kSponsorUrl, sponsor_icon_};
        c.hints = "Enter  Play     Alt+F4  Quit     Ctrl+S  Save";
        c.note = "Play applies the changes. Save keeps them without starting.";
        for (const PageId page : kPageOrder) {
            c.pages.push_back(MakePage(page));
            c.pages.back().icon = [this, page](int pixels) { return PageIconTexture(page, pixels); };
        }
        c.can_play = [this] {
            if (install_.running()) {
                return trg::PlayCheck{false, "Wait for the installation to finish.", 0};
            }
            if (prompts_.running()) {
                return trg::PlayCheck{false, "Wait for the game file changes to finish.", 0};
            }
            if (files_ == GameFileState::kValid) {
                return trg::PlayCheck{};
            }
            return trg::PlayCheck{false, "The game files are not ready: see the Play page.", 0};
        };
        return c;
    }

    ImTextureID HeaderArtTexture(int width, int height) {
        if (width != header_art_width_ || height != header_art_height_) {
            header_art_width_ = width;
            header_art_height_ = height;
            host_.DestroyTexture(header_art_);
            const std::vector<uint8_t> rgba = ScaleArtRgba(header_art_image_.rgba.data(), header_art_image_.width,
                                                           header_art_image_.height, width, height);
            header_art_ = rgba.empty() ? ImTextureID{} : host_.CreateTexture(rgba.data(), width, height);
        }
        return header_art_;
    }

    ImTextureID PageIconTexture(PageId page, int pixels) {
        const auto [icon, is_new] = page_icons_.try_emplace({page, pixels});
        if (is_new) {
            const std::vector<uint8_t> rgba = RenderPageIcon(page, pixels);
            if (!rgba.empty()) {
                icon->second = host_.CreateTexture(rgba.data(), pixels, pixels);
            }
            if (icon->second == ImTextureID{}) {
                Log("sidebar icon unavailable: page %d at %d px", static_cast<int>(page), pixels);
            }
        }
        return icon->second;
    }

    trg::Page MakePage(PageId page) {
        const std::string name(PageName(page));
        switch (page) {
        case PageId::kPlay:
            return {name, "Check the game files and start playing.", [this](trg::Ui& ui) { PagePlay(ui); },
                    [this] { return files_ != GameFileState::kValid; }, nullptr};
        case PageId::kDisplay:
            return {name, "Window, monitor, scaling and presentation.", [this](trg::Ui& ui) { PageDisplay(ui); },
                    nullptr, nullptr};
        case PageId::kGraphics:
            return {name, "Resolution, anti-aliasing and texture filtering.", [this](trg::Ui& ui) { PageGraphics(ui); },
                    nullptr, nullptr};
        case PageId::kGameplay:
            return {name, "Language and readouts.", [this](trg::Ui& ui) { PageGameplay(ui); }, nullptr, nullptr};
        case PageId::kCheats:
            return {name, kCheatsSubtitle, [this](trg::Ui& ui) { PageCheats(ui); }, nullptr, nullptr};
        case PageId::kSaves:
            return {name, "Your saves: backups, export, import and restore.", [this](trg::Ui& ui) { save_page_->Draw(ui); },
                    nullptr, nullptr};
        case PageId::kControls:
            return {name, "Controller and keyboard.", [this](trg::Ui& ui) { PageControls(ui); }, nullptr, nullptr};
        case PageId::kTrophies:
            return {name, "Your trophies on this PC.", [this](trg::Ui& ui) { PageTrophies(ui); }, nullptr, nullptr};
        case PageId::kBugReport:
            return {name, "Describe a problem and send a report with one game log.",
                    [this](trg::Ui& ui) { PageBugReport(ui); }, [this] { return incident_page_->HasReportUpdates(); }, nullptr};
        case PageId::kAbout:
            return {name, "This port, and where your files and settings live.", [this](trg::Ui& ui) { PageAbout(ui); },
                    nullptr, nullptr};
        }
        return {};
    }

    void PagePlay(trg::Ui& ui) {
        const bool ready = files_ == GameFileState::kValid;
        const std::string title = ready && build_ ? std::string(Tr(StatusTitle(files_))) + " \xC2\xB7 " + build_->label
                                                  : Tr(StatusTitle(files_));
        const std::string detail = ready && build_ ? BuildMetadataText(*build_) : StatusDetail(files_);
        ui.StatusCard(ready ? trg::Status::kReady : trg::Status::kAttention, title.c_str(), detail.c_str());
        if (ready && build_) {
            if (const GameBuild* update = UpdateBuildOf(*build_)) {
                const std::string text = "Install the " + std::string(update->label) + " update package to play it.";
                ui.Info("Update available", text.c_str());
            }
        }
        if (!install_failure_.empty()) {
            ui.Spacer(4);
            ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().warn_dot);
            ImGui::TextUnformatted(Tr(install_failure_.c_str()));
            ImGui::PopStyleColor();
            ui.Help(install_failure_text_.c_str());
            ui.Spacer(4);
        }
        const std::string files_help = GameFilesHelp();
        ui.Row("Game files", files_help.c_str());
        if (!ui.TaskProgress(install_)) {
            const bool clicked = ready ? ImGui::Button(Tr("Reinstall game..."), ImVec2(-FLT_MIN, 0))
                                       : ui.AccentButton("Install game...");
            if (clicked) {
                BrowseAndInstall();
            }
        }
        ui.Toggle("Show this launcher", kShowLauncherHelp, kShowLauncherKey, true, "Off", "On");
        ui.EndRows();
    }

    // The desktop's chooser (Windows' own, zenity or kdialog) unless there is none or OSL_FILE_CHOOSER=builtin.
    static bool UseBuiltInChooser() {
#ifdef _WIN32
        return false;
#else
        const std::string_view preference = FileChooserPreference();
        if (preference != "") {
            return preference == "builtin";
        }
        return std::system("command -v zenity >/dev/null 2>&1 || command -v kdialog >/dev/null 2>&1") != 0;
#endif
    }

    void BrowseAndInstall() {
        if (install_.running() || browser_.active() || prompts_.running()) {
            return;
        }
        if (UseBuiltInChooser()) {
            browser_save_pick_.reset();
            browser_.Open(paths_.app0.parent_path().parent_path().parent_path());
            return;
        }
        StartInstall(trg::BrowseForFile(Tr("Select your Odin Sphere Leifthrasir package"),
                                        {{Tr("PS4 packages (*.pkg)"), "*.pkg"}}));
    }

    SavePageHooks SaveHooks() {
        SavePageHooks hooks;
        hooks.choose = [this](SavePick pick) { ChooseForSavePage(pick); };
        hooks.open_folder = [](const std::filesystem::path& folder) { trg::OpenInFileManager(Utf8(folder)); };
        hooks.play_starting = [this] { return play_.starting(); };
        hooks.other_copy_running = [] { return OtherCopyRunning(trg::update::CurrentExecutablePath()); };
        hooks.installed_title = [this] { return std::string(build_ && files_ == GameFileState::kValid ? build_->title_id : ""); };
        hooks.log = [](const std::string& line) { Log("saves: %s", line.c_str()); };
        return hooks;
    }

    void ChooseForSavePage(SavePick pick) {
        if (browser_.active()) {
            return;
        }
        const bool exporting = pick == SavePick::kExportFolder;
        const char* title = exporting                         ? "Choose the folder to export OS2SAVEFILE00.DAT to"
                            : pick == SavePick::kImportFolder ? "Choose the folder of the save"
                            : pick == SavePick::kImportBackup ? "Choose a backup to import"
                                                              : "Choose an OS2SAVEFILE00.DAT or a ZIP of a save";
        const bool folder = exporting || pick == SavePick::kImportFolder;
        const ImportMode mode = pick == SavePick::kImportBackup ? ImportMode::kBackup : ImportMode::kSave;
        if (UseBuiltInChooser()) {
            browser_save_pick_ = pick;
            std::error_code ec;
            const std::filesystem::path backups = BackupFolder(UserDir());
            const std::filesystem::path start =
                mode == ImportMode::kBackup && std::filesystem::is_directory(backups, ec) ? backups : InstallDir();
            if (folder) {
                browser_.OpenFolders(start, title);
            } else {
                browser_.OpenFiles(start, ImportChooserExtensions(mode), title);
            }
            return;
        }
        std::string picked;
        if (folder) {
            picked = trg::BrowseForFolder(Tr(title));
        } else {
#ifdef _WIN32
            constexpr ChooserPlatform kPlatform = ChooserPlatform::kWindows;
#else
            constexpr ChooserPlatform kPlatform = ChooserPlatform::kLinux;
#endif
            std::vector<trg::FileFilter> filters;
            for (const auto& [name, patterns] : ImportChooserFilters(mode, kPlatform)) {
                filters.push_back({Tr(name), patterns});
            }
            picked = trg::BrowseForFile(Tr(title), filters);
        }
        if (!picked.empty()) {
            save_page_->Picked(pick, PathFromUtf8(picked));
        }
    }

    void StartInstall(const std::string& picked) {
        if (picked.empty() || prompts_.running()) {
            return;
        }
        install_failure_.clear();
        install_failure_text_.clear();
        outcome_ = std::make_shared<InstallResult>();
        const bool started = install_.Start(
            "Checking the package...",
            [outcome = outcome_, source = PathFromUtf8(picked), roots = RootsOf(paths_),
             replace = files_ == GameFileState::kValid](trg::Task& task) {
                InstallHooks hooks;
                hooks.replace_active = replace;
                hooks.prompt_patch = XboxPromptsPatch();
                hooks.title_patch = TitleExitPatch();
                hooks.phase = [&task](const char* text) {
                    task.SetLabel(text);
                    task.Progress(0, 0);
                };
                hooks.progress = [&task](uint64_t done, uint64_t total) {
                    task.Progress(static_cast<long long>(done), static_cast<long long>(total));
                    return !task.cancelled();
                };
                *outcome = InstallGame(source, roots, hooks);
                return outcome->ok() ? std::string() : std::string(DescribeInstall(outcome->status).title);
            });
        if (started) {
            Log("installing the game from %s", picked.c_str());
        }
    }

    // Runs every frame so a finished install is picked up whichever page is open.
    void PollInstall() {
        if (install_.Finish() == trg::Task::State::kIdle) {
            return;
        }
        const std::shared_ptr<InstallResult> outcome = std::move(outcome_);
        if (!outcome) {
            return;
        }
        const InstallMessage message = DescribeInstall(outcome->status);
        if (outcome->ok()) {
            if (outcome->status == InstallStatus::kUpToDate) {
                Log("game already up to date: %s", outcome->detail.c_str());
            } else if (outcome->status == InstallStatus::kActivated) {
                Log("game activated: %s", outcome->build->label);
            } else {
                Log("game installed: %zu files (%zu linked), %llu bytes", outcome->files, outcome->linked,
                    static_cast<unsigned long long>(outcome->bytes));
            }
            if (!outcome->report.empty()) {
                std::printf("%s", outcome->report.c_str());
            }
            paths_ = ActiveBuildPaths(RootsOf(paths_));
            Recheck();
            if (trophy_page_) {
                trophy_page_->Invalidate();
            }
            launcher_->SetStatus(Tr(message.title) + ". " + TrValue(message.text), 6.0);
            prompts_installed_ = InstalledPrompts();
            ApplySavedPrompts();
            return;
        }
        if (outcome->status == InstallStatus::kCancelled) {
            Log("game install cancelled");
            launcher_->SetStatus(Tr(message.title) + ". " + TrValue(message.text), 6.0);
            return;
        }
        Log("game install failed: %s (%s)", message.title.c_str(), outcome->detail.c_str());
        if (!outcome->report.empty()) {
            std::printf("%s", outcome->report.c_str());
        }
        install_failure_ = message.title;
        install_failure_text_ = message.text;
        launcher_->SetStatus(TrValue("Install failed: " + Tr(install_failure_)), 8.0);
    }

    const Display* SelectedDisplay() const { return DisplayForSetting(displays_, settings_.GetInt(kMonitorKey, 1)); }

    const OslAspectRatio& SavedAspectRatio() const {
        return osl_aspect_ratios[osl_aspect_index(settings_.Get(kAspectRatioKey, kDefaultAspectRatio).c_str())];
    }

    std::string SavedRendererName() const {
        const std::string saved = settings_.Get(kRendererKey, kDefaultRenderer);
        for (const RendererChoice& choice : kRendererChoices) {
            if (saved == choice.key()) {
                return std::string(choice.name);
            }
        }
        return "Vulkan";
    }

    void PageDisplay(trg::Ui& ui) {
        ui.Choice("Display mode", "Borderless Fullscreen fills the monitor. F11 switches while playing.", kDisplayModeKey,
                  "windowed", {{"windowed", "Windowed"}, {"borderless", "Borderless Fullscreen"}}, 2);
        const OslAspectRatio& previous_aspect = SavedAspectRatio();
        ui.Row("Window size", kWindowSizeHelp);
        WindowSizeCombo();
        ui.Row("Monitor", kMonitorHelp);
        MonitorCombo();
        std::vector<trg::Option> aspects;
        const bool custom = features_.custom_resolution;
        for (const OslAspectRatio& aspect : osl_aspect_ratios) {
            if (custom || std::string_view(aspect.key) == kDefaultAspectRatio) {
                aspects.push_back({aspect.key, aspect.name});
            }
        }
        ui.Combo("Aspect Ratio", custom ? kAspectRatioHelp : kRestrictedAspectRatioHelp, kAspectRatioKey,
                 kDefaultAspectRatio, aspects);
        if (&SavedAspectRatio() != &previous_aspect) {
            const int height = settings_.GetInt(kWindowHeightKey, kDefaultWindowHeight);
            settings_.SetInt(kWindowWidthKey, WindowSizeOf(height, SavedAspectRatio()).width);
        }
        std::vector<trg::Option> renderers;
        for (const RendererChoice& choice : kRendererChoices) {
            renderers.push_back({std::string(choice.key()), std::string(choice.name)});
        }
        ui.Combo("Renderer", kRendererHelp, kRendererKey, kDefaultRenderer, renderers);
        ui.Row("Graphics card", kGraphicsCardHelp);
        GraphicsCardCombo();
        ui.Toggle("VSync", kVSyncHelp, kVSyncKey, true, "Off", "On");
        std::vector<trg::Option> presentations;
        for (const PresentationChoice& choice : kPresentationChoices) {
            presentations.push_back({std::string(choice.key), std::string(choice.name)});
        }
        ui.Choice("Presentation", kPresentationHelp, kPresentationKey, kDefaultPresentation, presentations, 2);
        ui.Heading("Scaling and sharpening");
        ui.Toggle("Upscaling", kUpscaleHelp, kUpscaleKey, false, "Off", "FSR 1");
        ui.Toggle("Sharpening", kSharpenHelp, kSharpenKey, true, "Off", "On");
        ImGui::BeginDisabled(!settings_.GetBool(kSharpenKey, true));
        ui.SliderInt("Sharpening strength", "How strong the sharpening is.", kSharpenStrengthKey, 75, 0, 100, "%d%%", 5);
        ImGui::EndDisabled();
        ui.EndRows();
    }

    void WindowSizeCombo() {
        int width = settings_.GetInt(kWindowWidthKey, kDefaultWindowWidth);
        int height = settings_.GetInt(kWindowHeightKey, kDefaultWindowHeight);
        if (width <= 0 || height <= 0) {
            width = kDefaultWindowWidth;
            height = kDefaultWindowHeight;
        }
        const WindowSize current{width, height};
        const Display* display = SelectedDisplay();
        if (ImGui::BeginCombo("##window_size", WindowSizeLabel(current).c_str())) {
            for (const WindowSize size : WindowSizesFor(SavedAspectRatio())) {
                const bool selected = size == current;
                if (!selected && display && !WindowSizeFits(size, *display)) {
                    continue;
                }
                if (ImGui::Selectable(WindowSizeLabel(size).c_str(), selected) && !selected) {
                    settings_.SetInt(kWindowWidthKey, size.width);
                    settings_.SetInt(kWindowHeightKey, size.height);
                }
            }
            ImGui::EndCombo();
        }
    }

    void SelectListedGpu() {
        const std::string card = OslGraphics::ResolveGpu(gpu_names_, settings_.Get(kGraphicsCardKey));
        if (!card.empty() && card != settings_.Get(kGraphicsCardKey)) {
            settings_.Set(kGraphicsCardKey, card);
        }
    }

    void GraphicsCardCombo() {
        const std::string current = settings_.Get(kGraphicsCardKey);
        const char* empty = SoftwareRecovery(config_) ? "Graphics card detection is off in software recovery mode" : "None found";
        ImGui::BeginDisabled(gpu_names_.empty());
        if (ImGui::BeginCombo("##graphics_card", gpu_names_.empty() ? Tr(empty) : current.c_str())) {
            for (const std::string& name : gpu_names_) {
                if (ImGui::Selectable(name.c_str(), name == current) && name != current) {
                    settings_.Set(kGraphicsCardKey, name);
                }
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
    }

    void MonitorCombo() {
        const int current = settings_.GetInt(kMonitorKey, 1);
        if (ImGui::BeginCombo("##monitor", MonitorLabel(current, displays_).c_str())) {
            for (int i = 1; i <= static_cast<int>(displays_.size()); ++i) {
                if (ImGui::Selectable(MonitorLabel(i, displays_).c_str(), i == current) && i != current) {
                    settings_.SetInt(kMonitorKey, i);
                }
            }
            ImGui::EndCombo();
        }
    }

    void PageGraphics(trg::Ui& ui) {
        const bool custom = features_.custom_resolution;
        std::vector<trg::Option> options;
        for (const OslResolution& resolution : osl_resolutions) {
            if (custom || std::string_view(resolution.key) == kNativeResolution) {
                options.push_back({resolution.key, ResolutionLabel(resolution)});
            }
        }
        ui.Combo("Render resolution", custom ? kRenderResolutionHelp : kRestrictedRenderResolutionHelp,
                 kRenderResolutionKey, kNativeResolution, options);
        ui.Toggle("Anti-aliasing", kAntiAliasingHelp, kAntiAliasingKey, false, "Off", "SMAA");
        ui.Combo("Texture filtering", kAnisotropyHelp, kAnisotropyKey, "0",
                 {{"0", "Game"}, {"2", "2x"}, {"4", "4x"}, {"8", "8x"}, {"16", "16x"}});
        ui.EndRows();
    }

    void PageGameplay(trg::Ui& ui) {
        const std::span<const TextLanguage> available = TextLanguagesOf(build_);
        if (available.size() > 1) {
            std::vector<trg::Option> languages;
            for (const TextLanguage* language : TextLanguageDisplayOrder(build_)) {
                languages.push_back({std::string(language->key), std::string(language->name)});
            }
            const std::string saved = settings_.Get(kTextLanguageKey, available.front().key);
            const std::string_view effective = ResolveTextLanguage(build_, saved).key;
            if (saved != effective) {
                settings_.Set(kTextLanguageKey, std::string(effective));
            }
            if (ui.Combo("Menu & Subtitles", kTextLanguageHelp, kTextLanguageKey, available.front().key.data(),
                         languages)) {
                UseTextLanguageOf(settings_);
            }
        }
        if (features_.skip_intro) {
            ui.Toggle("Skip intro", kSkipIntroHelp, kSkipIntroKey, false, "Off", "On");
        }
        if (features_.unlock_bookshelf) {
            ui.Toggle("Unlock Bookshelf", kUnlockBookshelfHelp, kUnlockBookshelfKey, false, "Off", "On");
        }
        std::vector<trg::Option> frame_rates;
        for (const int fps : {30, 60, 90, 120, 144, 165, 240, 0}) {
            frame_rates.push_back({std::to_string(fps), FrameRateLabel(fps)});
        }
        ui.Combo("Frame rate", kFrameRateHelp, kFrameRateKey, "60", frame_rates);
        ui.Toggle("Frame rate in title", kShowFpsTitleHelp, kShowFpsTitleKey, false, "Off", "On");
        ui.Toggle("Render resolution in title", kShowResolutionTitleHelp, kShowResolutionTitleKey, false, "Off", "On");
        ui.Toggle("Frame counter", kFrameCounterHelp, kShowFrameCounterKey, false, "Hidden", "Shown");
        ui.EndRows();
    }

    void PageCheats(trg::Ui& ui) {
        std::string help = kCheatsHelp;
        if (const size_t at = help.find(kCheatsHotkeyName); at != std::string::npos) {
            help.replace(at, sizeof(kCheatsHotkeyName) - 1, KeyDisplayName(SavedKey(settings_, OSL_KEY_HOTKEY_CHEATS)));
        }
        ui.Help(help.c_str());
        ui.Spacer(6);
        const bool available = CheatsAvailable(files_, build_);
        if (!available) {
            ui.Help(kCheatsUnavailableHelp);
            ui.Spacer(4);
        }
        ImGui::BeginDisabled(!available);
        for (const CheatPageRow& row : CheatPageRows()) {
            if (row.heading) {
                ui.Heading(row.heading);
            } else if (row.cheat) {
                ui.Toggle(row.cheat->label, row.cheat->description, row.cheat->key, kCheatDefault, "Off", "On");
            } else {
                std::vector<trg::Option> choices;
                for (const OslChoice& choice : osl_experience_choices) {
                    choices.push_back({choice.saved, choice.label});
                }
                ui.Combo(row.setting->label, row.setting->description, row.setting->key, osl_experience_choices[0].saved,
                         choices);
            }
        }
        ImGui::EndDisabled();
        ui.EndRows();
    }

    void PageControls(trg::Ui& ui) {
        ui.Info("Controller", "Automatic: Xbox controllers work without setup.");
        ui.Row("Controller prompts", kControllerPromptsHelp);
        ControllerPromptsCombo(ui);
        if (ui.ConfirmRow("Controller defaults", "Puts every controller binding back to the standard layout.",
                          "Reset to defaults", "Put every controller button back to its default?", "Reset")) {
            ResetPads(settings_);
            ui.SetStatus("Controller bindings reset to defaults.");
        }
        if (ui.Section("Controller bindings", true)) {
            ui.Help(kControllerBindingsHelp);
            ui.Help(kActionBindingsHelp);
            for (int action = 0; action < OSL_PAD_COUNT; ++action) {
                PadRow(ui, static_cast<OslPadAction>(action));
            }
        }
        ui.Info("Keyboard", "Always on, together with the controller.");
        if (ui.ConfirmRow("Keyboard defaults", "Puts the keyboard controls and the port hotkeys back to their defaults.",
                          "Reset to defaults", "Put every key back to its default?", "Reset")) {
            ResetKeys(settings_);
            ui.SetStatus("Keys reset to defaults.");
        }
        if (ui.Section("Keyboard controls", true)) {
            ui.Help("Click a key, then press the new one. Esc cancels. A key can be used for more than one control.");
            for (int action = 0; action < OSL_KEY_FIRST_HOTKEY; ++action) {
                KeyRow(ui, static_cast<OslKeyAction>(action));
            }
        }
        if (ui.Section("Port hotkeys", true)) {
            ui.Help(kPortHotkeysHelp);
            for (int action = OSL_KEY_FIRST_HOTKEY; action < OSL_KEY_COUNT; ++action) {
                KeyRow(ui, static_cast<OslKeyAction>(action));
            }
        }
    }

    void KeyRow(trg::Ui& ui, OslKeyAction action) {
        // Key names stay as they are: "##" keeps a key called Home or Up from matching a row.
        const std::string name = KeyDisplayName(SavedKey(settings_, action));
        const std::optional<ImGuiKey> key =
            ui.KeyBindRow(osl_key_actions[action].label, nullptr, name.empty() ? name : name + "##key");
        if (!key) {
            return;
        }
        if (const int scancode = ScancodeOf(*key)) {
            SetKey(settings_, action, scancode);
        } else {
            ui.SetStatus("That key cannot be used.");
        }
    }

    void PadRow(trg::Ui& ui, OslPadAction action) {
        ui.Row(osl_pad_actions[action].label, PadSourceShared(settings_, action) ? kSharedPadHelp : nullptr);
        ImGui::PushID(osl_pad_actions[action].ini_key);
        if (pad_capture_.active() && pad_capture_.action() == action) {
            pad_capture_drawn_ = true;
            if (ui.AccentButton("Press a controller button...  (Esc cancels)")) {
                pad_capture_.Cancel();
                pad_hold_ = true;
            }
        } else if (ImGui::Button(Tr(osl_pad_source_label(SavedPadSource(settings_, action))), ImVec2(-FLT_MIN, 0))) {
            if (pad_capture_.Begin(action, ControllerReader::Connected())) {
                pad_capture_drawn_ = true;
            } else {
                ui.SetStatus("No controller connected. Connect one to change this binding.");
            }
        }
        ImGui::PopID();
    }

    // While a binding waits, and until the pressed button is released, the controller must not also drive the
    // launcher: Menu would press Play.
    void PollPadCapture() {
        if (pad_capture_.active() && !pad_capture_drawn_) {
            pad_capture_.Cancel();
            pad_hold_ = true;
        }
        pad_capture_drawn_ = false;
        if (!pad_capture_.active() && !pad_hold_) {
            return;
        }
        const std::vector<OslPadInput> pads = controllers_.Read();
        if (pad_capture_.active()) {
            const OslPadAction action = pad_capture_.action();
            const PadCaptureResult result = pad_capture_.Update(pads, ImGui::IsKeyPressed(ImGuiKey_Escape, false));
            if (result.kind == PadCaptureResult::Kind::kAssigned) {
                SetPadSource(settings_, action, result.source);
            } else if (result.kind == PadCaptureResult::Kind::kNoController) {
                launcher_->SetStatus("No controller connected. Connect one to change this binding.");
            }
            pad_hold_ = !pad_capture_.active();
        } else if (std::none_of(pads.begin(), pads.end(),
                                [](const OslPadInput& pad) { return osl_pad_first_pressed(&pad) != OSL_PAD_SOURCE_NONE; })) {
            pad_hold_ = false;
            controllers_.Close();
        }
        ImGui::GetIO().ClearInputKeys();
    }

    PromptStyle InstalledPrompts() const {
        return files_ == GameFileState::kValid && build_ ? InstalledPromptStyle(paths_.app0, *build_, XboxPromptsPatch())
                                                         : PromptStyle::kPlayStation;
    }

    PromptStyle SavedPromptStyle() const {
        return ParsePromptStyle(settings_.Get(kControllerPromptsKey, kPromptsPlayStation)).value_or(PromptStyle::kPlayStation);
    }

    // The installed state is the truth here; the setting remembers the choice for a reinstall or another build.
    void ControllerPromptsCombo(trg::Ui& ui) {
        if (ui.TaskProgress(prompts_)) {
            return;
        }
        const bool ready = files_ == GameFileState::kValid && build_ && !install_.running();
        ImGui::BeginDisabled(!ready);
        const char* shown = ready ? PromptStyleLabel(prompts_installed_) : Tr("Install the game first");
        if (ImGui::BeginCombo("##controller_prompts", shown)) {
            for (const PromptStyle style : {PromptStyle::kPlayStation, PromptStyle::kXbox}) {
                const bool selected = style == prompts_installed_;
                if (ImGui::Selectable(PromptStyleLabel(style), selected) && !selected) {
                    StartPrompts(style);
                }
                if (selected) {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
    }

    // A leftover or partial patch is removed even when PlayStation is selected, so the archives follow the setting.
    void ApplySavedPrompts() {
        if (files_ != GameFileState::kValid || !build_) {
            return;
        }
        const PromptStyle style = SavedPromptStyle();
        const bool title_pending = TitleExitPending(paths_.app0, *build_, TitleExitPatch());
        if (style != prompts_installed_ || (style == PromptStyle::kPlayStation && AnyPromptPatch(paths_.app0, *build_)) ||
            title_pending) {
            Log("controller prompts: applying the saved %s%s", PromptStyleKey(style), title_pending ? " and the title menu update" : "");
            StartPrompts(style);
        }
    }

    void StartPrompts(PromptStyle style) {
        if (prompts_.running() || install_.running() || !build_) {
            return;
        }
        prompts_outcome_ = std::make_shared<PromptsResult>();
        const bool started = prompts_.Start(
            style == PromptStyle::kXbox ? "Switching to Xbox prompts..."
            : AnyPromptPatch(paths_.app0, *build_) ? "Restoring PlayStation prompts..."
                                                   : "Updating the game files...",
            [outcome = prompts_outcome_, style, app0 = paths_.app0, build = *build_](trg::Task& task) {
                PatchHooks hooks;
                hooks.phase = [&task](const char* text) {
                    task.SetLabel(text);
                    task.Progress(0, 0);
                };
                hooks.progress = [&task](uint64_t done, uint64_t total) {
                    task.Progress(static_cast<long long>(done), static_cast<long long>(total));
                    return !task.cancelled();
                };
                *outcome = SetPromptStyle(app0, build, style, XboxPromptsPatch(), hooks, TitleExitPatch());
                if (outcome->ok) {
                    return std::string();
                }
                if (outcome->cancelled) {
                    return std::string("Cancelled");
                }
                return std::string(outcome->unsupported.empty() ? "Could not change the game files"
                                                                : "Controller prompts are not available for this game version");
            });
        if (started) {
            Log("controller prompts: switching to %s", PromptStyleKey(style));
        }
    }

    // Runs every frame so a finished change is picked up whichever page is open.
    void PollPrompts() {
        if (prompts_.Finish() == trg::Task::State::kIdle) {
            return;
        }
        const std::shared_ptr<PromptsResult> outcome = std::move(prompts_outcome_);
        if (!outcome) {
            return;
        }
        prompts_installed_ = InstalledPrompts();
        // A failed change leaves the original prompts, and the setting says so: the next start does not retry it.
        if (!settings_.SaveNow({{kControllerPromptsKey, PromptStyleKey(prompts_installed_)}})) {
            Log("could not save the controller prompts setting");
        }
        for (const std::string& line : outcome->title_unsupported) {
            Log("%s", line.c_str());
        }
        if (outcome->ok) {
            Log("controller prompts: %s (%s)", PromptStyleKey(prompts_installed_), outcome->detail.c_str());
            const std::string style = PromptStyleLabel(prompts_installed_);
            launcher_->SetStatus(TrValue("Controller prompts: " + style + "."), 6.0);
            return;
        }
        if (outcome->cancelled) {
            Log("controller prompts: cancelled (%s)", outcome->detail.c_str());
            launcher_->SetStatus("Game files unchanged.", 6.0);
            return;
        }
        Log("controller prompts: failed: %s", outcome->detail.c_str());
        for (const std::string& line : outcome->unsupported) {
            Log("%s", line.c_str());
        }
        launcher_->SetStatus(outcome->unsupported.empty()
                                 ? "Could not change the controller prompts. See the log."
                                 : "Controller prompts are not available for this game version. Please provide the log.",
                             8.0);
    }

    std::filesystem::path UserDir() const { return PathFromUtf8(config_.user_dir ? config_.user_dir : "user"); }

    void PageTrophies(trg::Ui& ui) {
        trophy_page_->SetGame(files_ == GameFileState::kValid ? paths_.app0 : std::filesystem::path());
        trophy_page_->Draw(ui);
    }

    IncidentPage::Places IncidentPlaces() const {
        const std::filesystem::path logs = PathFromUtf8(config_.logs_dir ? config_.logs_dir : "logs");
        const std::filesystem::path running = config_.log_file ? PathFromUtf8(config_.log_file) : std::filesystem::path();
        return {logs, running, UserDir(), {InstallDir(), UserDir().parent_path(), logs.parent_path()},
                [](const std::string& line) { Log("%s", line.c_str()); }};
    }

    ReportFacts CurrentReportFacts() const {
        static const std::string operating_system = OperatingSystemText();
        const bool known = build_ && files_ == GameFileState::kValid;
        return {OSL_PORT_VERSION,
                known ? build_->label : "Not installed",
                known ? build_->version : "",
                known ? build_->region : "",
                known ? build_->title_id : "",
                known ? build_->eboot_sha256 : "",
                operating_system};
    }

    void PageBugReport(trg::Ui& ui) { incident_page_->Draw(ui, CurrentReportFacts()); }

    void PageAbout(trg::Ui& ui) {
        ui.SponsorCard(
            "This open source PC port is maintained and developed in my free time. If you enjoy the project and would "
            "like to support its continued development, you can sponsor my work on GitHub.",
            "Support is completely optional and helps support ongoing improvements and future projects.");
        ui.Paragraph("Odin Sphere Leifthrasir for PlayStation 4, running natively on this PC. No game files are included; "
                     "the game runs from the user's own copy.");
        ui.Spacer(4);
        std::error_code ec;
        if (std::filesystem::is_directory(paths_.app0, ec)) {
            ui.FolderRow("Game files", "Where the prepared game is read from.", "Open game folder", Utf8(paths_.app0));
        }
        const std::filesystem::path user = UserDir();
        std::filesystem::create_directories(user, ec);
        ui.FolderRow("Saves and settings", "Settings, saves and caches.", "Open user folder", Utf8(user));
        if (ui.ButtonRow("Settings file", "Launcher choices stored as plain text.", "Show settings file") &&
            launcher_->Save()) {
            trg::OpenInFileManager(Utf8(std::filesystem::exists(settings_.file(), ec) ? settings_.file() : user));
        }
        if (ui.ConfirmRow("Reset settings", "Put the launcher and display settings back to their defaults.",
                          "Reset all settings", "Put every setting back to its default?", "Reset")) {
            settings_.ResetToDefaults();
            SelectListedGpu();
            launcher_->SetStatus("Settings reset to defaults. Save or press Play to keep them.", 6.0);
            Log("settings reset to defaults (pending)");
        }
        ui.Heading("Diagnostics");
        ui.Toggle("Detailed logging", "Keeps logs for normal sessions. Crash diagnostics are always preserved.",
                  kDetailedLoggingKey, true);
        if (ui.ButtonRow("Logs folder", "Open the folder containing session and crash logs", "Open logs folder")) {
            OpenLogsFolder();
        }
        ui.Info("Port version", OSL_PORT_VERSION);
        const std::string game = InstalledGameName(files_, build_);
        ui.Info("Game", game.c_str());
        ui.Info("Renderer", SavedRendererName().c_str());
#ifdef _WIN32
        ui.Info("Platform", "Windows x64");
#else
        ui.Info("Platform", "Linux x86-64 (experimental)");
#endif
        char libraries[96];
        std::snprintf(libraries, sizeof(libraries), "SDL %d.%d.%d  \xC2\xB7  Dear ImGui %s  \xC2\xB7  TRG Launcher %s",
                      SDL_VERSIONNUM_MAJOR(SDL_GetVersion()), SDL_VERSIONNUM_MINOR(SDL_GetVersion()),
                      SDL_VERSIONNUM_MICRO(SDL_GetVersion()), IMGUI_VERSION, OSL_TRG_LAUNCHER_VERSION);
        ui.Info("Libraries", libraries);
        ui.Link(kPortRepository, kPortUrl);
    }

    void OpenLogsFolder() {
        if (!config_.logs_dir || !*config_.logs_dir) {
            Log("could not open the logs folder: no logs directory is configured");
            launcher_->SetStatus("Could not open the logs folder.", 6.0);
            return;
        }
        std::error_code ec;
        std::filesystem::path folder = PathFromUtf8(config_.logs_dir);
        std::filesystem::create_directories(folder, ec);
        if (!std::filesystem::is_directory(folder, ec)) {
            Log("could not create the logs folder %s: %s", Utf8(folder).c_str(), ec.message().c_str());
            const std::filesystem::path parent = folder.parent_path();
            ec.clear();
            if (parent.empty() || !std::filesystem::is_directory(parent, ec)) {
                launcher_->SetStatus("Could not open the logs folder.", 6.0);
                return;
            }
            folder = parent;
        }
        trg::OpenInFileManager(Utf8(folder));
    }

    const OslLauncherConfig& config_;
    LauncherSettings& settings_;
    GamePaths paths_;
    GameFileState files_;
    const GameBuild* build_ = nullptr;
    BuildFeatures features_;
    LauncherHost host_;
    std::vector<Display> displays_;
    std::vector<std::string> gpu_names_;
    trg::Fonts fonts_;
    OslPng::Image header_art_image_;
    ImTextureID header_art_{};
    int header_art_width_ = 0;
    int header_art_height_ = 0;
    float header_art_aspect_ = 0.0f;
    ImTextureID sponsor_icon_{};
    std::map<std::pair<PageId, int>, ImTextureID> page_icons_;
    std::unique_ptr<trg::Launcher> launcher_;
    std::unique_ptr<TrophyPage> trophy_page_;
    std::unique_ptr<SavePage> save_page_;
    std::optional<SavePick> browser_save_pick_;
    std::unique_ptr<IncidentPage> incident_page_;
    std::unique_ptr<trg::update::UpdateController> updater_;
    PlayGate play_;
    ProblemDialog problem_;
    PlacementTracker placement_;
    int frames_ = 0;
    double play_started_ = 0.0;
    std::shared_ptr<InstallResult> outcome_;
    trg::Task install_;
    PromptStyle prompts_installed_ = PromptStyle::kPlayStation;
    std::shared_ptr<PromptsResult> prompts_outcome_;
    trg::Task prompts_;
    PackageBrowser browser_;
    PadCapture pad_capture_;
    ControllerReader controllers_;
    bool pad_capture_drawn_ = false;
    bool pad_hold_ = false;
    std::string install_failure_;
    std::string install_failure_text_;
};

OslLauncherResult ReportLauncherFailure(const std::string& detail, bool software_tried) {
    std::fprintf(stderr, "Launcher: could not open its window (%s); the game was not started\n", detail.c_str());
    std::string text = detail + "\n\nThe game was not started.";
    if (!software_tried) {
        text += "\nTo open the launcher with software rendering, run this program with: --launcher --launcher-renderer software";
    }
    ShowNativeError(kPortTitle, text);
    return OSL_LAUNCHER_BLOCKED;
}

// Play without the launcher on screen: the same check, explained in a window of its own.
OslLauncherResult PlayOrExplain(const OslLauncherConfig& config) {
    char cause[320] = "", advice[320] = "";
    if (!config.check_graphics || config.check_graphics(cause, sizeof(cause), advice, sizeof(advice))) {
        return OSL_LAUNCHER_PLAY;
    }
    LauncherHost host;
    HostOptions options;
    options.renderer = RequestedRenderer(config);
    RecordRendererAttempts(options, config);
    options.title = kPortTitle;
    options.width = 640;
    options.height = 300;
    options.min_width = 360;
    options.min_height = 220;
    if (!host.Open(options)) {
        const std::string report = std::string("System: ") + cause + " " + advice;
        std::fprintf(stderr, "%s\n", report.c_str());
        ShowNativeError(kPortTitle, report);
        return OSL_LAUNCHER_BLOCKED;
    }
    const trg::Fonts fonts = trg::LoadSystemFonts(18.0f);
    const trg::Theme theme = LauncherTheme();
    ProblemDialog dialog;
    dialog.Show(cause, advice);
    host.BeginFrame();
    dialog.Draw(fonts, theme);
    host.EndFrame(theme.bg);
    host.Show();
    while (dialog.open() && host.WaitForFrame()) {
        host.BeginFrame();
        dialog.Draw(fonts, theme);
        host.EndFrame(theme.bg);
    }
    return OSL_LAUNCHER_BLOCKED;
}

} // namespace
} // namespace osl

extern "C" int osl_launcher_renderer_known(const char* value) {
#ifdef _WIN32
    constexpr bool kWindows = true;
#else
    constexpr bool kWindows = false;
#endif
    return value && osl::ParseLauncherRenderer(value, kWindows) ? 1 : 0;
}

extern "C" OslLauncherResult osl_launcher_run(const OslLauncherConfig* config) {
    using namespace osl;
    const GamePaths paths{PathFromUtf8(config->app0 ? config->app0 : ""), PathFromUtf8(config->image_dir ? config->image_dir : "")};
    LauncherSettings settings(SettingsPath(*config));
    UseTextLanguageOf(settings);
    trg::SetTranslator(&localization::TranslateLauncherText);
    const GameCheck check = CheckAndLog(paths);
    const bool ready = check.state == GameFileState::kValid;
    const bool show_setting = settings.GetBool(kShowLauncherKey, true);
    const bool shift = ShiftHeldAtStart() || config->force_show != 0;
    if (!LauncherWanted(ready, show_setting, shift, config->skip_once != 0)) {
        Log("skipped (show_launcher %s%s)", show_setting ? "on" : "off", config->skip_once ? ", skip requested" : "");
        if (check.build) {
            const TitleExitResult title = UpdateTitleExit(paths.app0, *check.build, TitleExitPatch());
            for (const std::string& line : title.unsupported) {
                Log("%s", line.c_str());
            }
            if (!title.detail.empty()) {
                Log("title menu: %s", title.detail.c_str());
            }
        }
        return PlayOrExplain(*config);
    }
    Log("settings file %s", Utf8(settings.file()).c_str());
    Log("opening: %s%s%s", ready ? "game ready" : "game files not ready", show_setting ? ", show_launcher on" : "",
        shift ? ", Shift held or --launcher" : "");

    LauncherApp app(*config, settings, paths, check);
    Outcome outcome = Outcome::kRunning;
    if (!app.Run(outcome)) {
        return ReportLauncherFailure(app.failure_text(), SoftwareRecovery(*config));
    }
    return outcome == Outcome::kPlay ? OSL_LAUNCHER_PLAY : OSL_LAUNCHER_QUIT;
}

extern "C" int osl_title_exit_assets_ready(const char* app0, const char* image_dir, char* detail, size_t detail_size) {
    std::string why;
    const bool ready = osl::TitleExitAssetsReady(app0, image_dir, osl::TitleExitPatch(), &why);
    if (!ready && detail && detail_size) {
        std::snprintf(detail, detail_size, "%s", why.c_str());
    }
    return ready ? 1 : 0;
}
