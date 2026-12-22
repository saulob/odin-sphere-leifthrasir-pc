// What the Display page offers and how it labels it.
#pragma once

#include <string>
#include <vector>

#include "osl_displays.h"
#include "osl_keys.h"
#include "osl_pad.h"
#include "osl_resolution.h"
#include "trg/settings.h"

namespace osl {

struct WindowSize {
    int width = 0;
    int height = 0;
    bool operator==(const WindowSize&) const = default;
};

// In pixels. The game's own picture is 1920 x 1080.
inline constexpr int kWindowHeights[] = {720, 900, 1080, 1440, 2160};
inline constexpr WindowSize kGamePictureSize{1920, 1080};

WindowSize WindowSizeOf(int height, const OslAspectRatio& aspect);

std::vector<WindowSize> WindowSizesFor(const OslAspectRatio& aspect);

enum class PageId { kPlay, kDisplay, kGraphics, kGameplay, kSaves, kCheats, kControls, kTrophies, kBugReport, kAbout };

inline constexpr PageId kPageOrder[] = {PageId::kPlay,     PageId::kDisplay,  PageId::kGraphics,
                                        PageId::kGameplay, PageId::kSaves,    PageId::kCheats,
                                        PageId::kControls, PageId::kTrophies, PageId::kBugReport,
                                        PageId::kAbout};

const char* PageName(PageId page);

// The window a requested size becomes on this display: unchanged when it fits, else shrunk to fit, keeping its shape.
WindowSize FitGameWindow(WindowSize requested, const Display& display);

// Whether the size fits the display, so the game window is not larger than the screen.
bool WindowSizeFits(WindowSize size, const Display& display);

// "Native (1080p) — 1920 × 1080".
std::string ResolutionLabel(const OslResolution& resolution);

// "1920 × 1080", with a note on the game's own picture size.
std::string WindowSizeLabel(WindowSize size);

// "Display 2 (primary)   2560 × 1440   Name". Monitor settings are 1-based.
std::string MonitorLabel(int monitor, const std::vector<Display>& displays);

// The Controls page's bindings, stored one key name per action in the settings (osl_keys.h).
// "Space", "Left Shift", "Enter", "F10".
std::string KeyDisplayName(int scancode);
// The saved key of an action; the default when the setting is missing or names no usable key.
int SavedKey(const trg::SettingsStore& settings, OslKeyAction action);
void SetKey(trg::SettingsStore& settings, OslKeyAction action, int scancode);
// Puts every keyboard control and port hotkey back to its default and nothing else.
void ResetKeys(trg::SettingsStore& settings);

// The Controls page's controller bindings, stored one SDL gamepad name per PS4 button in the settings (osl_pad.h).
// The saved source of a PS4 button; the default when the setting is missing or names no bindable button or trigger.
int SavedPadSource(const trg::SettingsStore& settings, OslPadAction action);
void SetPadSource(trg::SettingsStore& settings, OslPadAction action, int source);
// Whether another row is bound to the same controller button.
bool PadSourceShared(const trg::SettingsStore& settings, OslPadAction action);
// Puts every controller binding back to its default and nothing else.
void ResetPads(trg::SettingsStore& settings);

} // namespace osl
