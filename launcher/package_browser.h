// The launcher's own chooser window: a modal list of folders and files, usable with the mouse, the keyboard and a
// controller. It stands in for the desktop's chooser where there is none.
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <imgui.h>

#include "file_browser.h"
#include "trg/launcher.h"

namespace osl {

class PackageBrowser {
public:
    // Starts at the folder that holds a .pkg (the program's folder, Downloads, a drive...), else the program's folder.
    void Open(const std::filesystem::path& program_folder);
    // One file with one of `extensions`, or one folder, starting in `start`. The titles are English, drawn through Tr.
    void OpenFiles(const std::filesystem::path& start, std::vector<std::string> extensions, std::string title);
    void OpenFolders(const std::filesystem::path& start, std::string title);
    bool active() const { return active_; }

    // Draws the window while it is open; returns the file or the folder once the player chose one. `font` is nullptr
    // for the current font.
    std::optional<std::filesystem::path> Draw(ImFont* font, float font_size, const trg::Theme& theme);

private:
    void Go(const std::filesystem::path& folder);
    void Begin(std::vector<Place> places, std::vector<std::string> extensions, bool folders, std::string title);

    bool active_ = false;
    bool popup_open_ = false;
    bool focus_list_ = false;
    bool show_all_ = false;
    bool folders_ = false; // the choice is a folder; its files are shown but cannot be chosen
    std::vector<std::string> extensions_;
    std::string title_;
    std::filesystem::path folder_;
    std::vector<Place> places_;
    FolderListing listing_;
};

} // namespace osl
