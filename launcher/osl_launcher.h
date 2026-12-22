/* The launcher, called by the loader before the guest and the game window exist. */
#ifndef OSL_LAUNCHER_H
#define OSL_LAUNCHER_H

#include <stddef.h>
#include <stdint.h>

#include "osl_resolution.h"
#include "osl_bookshelf.h"
#include "osl_skip_intro.h"
#include "osl_title_menu_exit.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 1 when the processor and graphics system can run the game. Otherwise 0, with what is wrong and what to do about it in
 * the buffers. */
typedef int (*OslGraphicsCheck)(char *cause, size_t cause_size, char *advice, size_t advice_size);

typedef struct {
    const char *app0;          /* prepared game folder (/app0) */
    const char *image_dir;     /* folder with boot.bin and image.json */
    const char *user_dir;      /* user data; osl.ini lives here unless settings_file is set */
    const char *settings_file; /* NULL: <user_dir>/osl.ini */
    const char *logs_dir;      /* NULL when unknown */
    int skip_once;             /* --osl-skip-launcher: do not show it unless the game files are not ready */
    int force_show;            /* --launcher: show it even when "Show this launcher" is off, like holding Shift */
    OslGraphicsCheck check_graphics; /* NULL: Play does not check; see osl_check_vulkan */
    const char *log_file;      /* this run's log, continued by the game; NULL or empty when there is none */
    const char *launcher_renderer; /* --launcher-renderer: the launcher window's own renderer; NULL is "auto" */
} OslLauncherConfig;

/* 1 when `value` is a --launcher-renderer value this system has. */
int osl_launcher_renderer_known(const char *value);

/* NULL asks for the default, which is relative to the executable (launcher/paths.h). */
typedef struct {
    const char *boot;
    const char *app0;
    const char *user_dir;
    const char *logs_dir;
} OslPathRequest;

typedef struct {
    char boot[4096];
    char app0[4096];
    char image_dir[4096];
    char user_dir[4096];
    char logs_dir[4096];
} OslPaths;

/* 0 when the executable's folder is unknown or a path does not fit. */
int osl_resolve_paths(const OslPathRequest *request, OslPaths *paths);

/* Index into osl_resolutions (osl_resolution.h) of the render_resolution in the settings file, among the resolutions
 * the build image_dir was built from: 0 (native) when the file or the value is missing or the build has no verified
 * render resolution sites. */
int osl_render_resolution(const char *settings_file, const char *image_dir);

/* Index into osl_aspect_ratios of the aspect_ratio in the settings file, among the shapes the build image_dir was
 * built from: 0 (16:9 Original) when the file or the value is missing or the build has no verified render resolution
 * sites. */
int osl_aspect_ratio(const char *settings_file, const char *image_dir);

/* The system language the game is told for the text_language in the settings file, among the languages of the build
 * image_dir was built from: the build's default (English when the build is unknown) when the file or the value is
 * missing or not one of them. */
int osl_text_language(const char* settings_file, const char* image_dir);

/* A game archive as the port's Menu & Subtitles language serves it: byte ranges in place of the archive's own bytes,
 * possibly past its end (runtime_file_overlay). */
typedef struct {
    uint64_t offset, size;
    const unsigned char *data;
} OslFilePatch;

typedef struct {
    const char *archive; /* file name in the game folder */
    uint64_t length;
    const OslFilePatch *patches;
    size_t count;
} OslArchiveOverlay;

/* The archive overlays of the saved Menu & Subtitles language (game_translation.h) and of the button prompts
 * (prompt_layouts.h); *count is 0 when nothing changes. The data stays valid for the life of the process. Logs a summary. */
const OslArchiveOverlay *osl_text_translation(const char *settings_file, const char *image_dir, const char *app0,
                                              size_t *count);

/* Localized visual entries of the last osl_text_translation whose first read the runtime reports (Portuguese (Brazil)
 * only): kind is a RUNTIME_WATCH_* value, offset/size as the game reads the archive, source the archive's language
 * slot ("ES") or "" when its name does not say. */
typedef struct {
    const char *archive, *entry, *source;
    uint64_t offset, size;
    int kind;
} OslVisualWatch;
const OslVisualWatch *osl_text_visual_watches(size_t *count);

/* Glyph records the loaded executable's fonts gain for the Portuguese (Brazil) slot: a copy of `template_code`'s record
 * drawing atlas `cell`, added to the descriptor at image offset `descriptor` whose 16-byte header is `header`; and
 * unassigned Shift-JIS codes given a letter in the decoder table at image offset `table`. From the last
 * osl_text_translation. */
typedef struct {
    uint64_t descriptor;
    uint8_t header[16];
    uint32_t code, template_code;
    uint16_t cell;
} OslGlyphPatch;

typedef struct {
    uint64_t table;
    uint8_t lead, trail;
    uint16_t code;
} OslSjisPatch;

const OslGlyphPatch *osl_text_glyph_patches(size_t *count, const OslSjisPatch **sjis, size_t *sjis_count);

/* The verb the executable's button prompts take for the last osl_text_translation's language, or NULL to keep the
 * game's. */
const char *osl_text_prompt_word(void);

/* Prints into the run log the Gameplay choices the loader applies, starting with the menus-and-subtitles language. */
void osl_log_gameplay_settings(const char* settings_file, const char* image_dir);

/* 1 when the settings file turns Skip intro on (skip_intro; 0 by default). */
int osl_skip_intro(const char *settings_file);

/* 1 when the settings file turns Unlock Bookshelf on (unlock_bookshelf; 0 by default). */
int osl_unlock_bookshelf(const char *settings_file);

/* The cheats the settings file turns on, as a mask of osl_cheat_bit (osl_cheats.h); 0 by default. Anything but 1 is
 * off. */
unsigned osl_cheats_enabled(const char *settings_file);

/* The saved Experience Multiplier: 1 (Off), 2, 5, 10 or 100. */
int osl_experience_multiplier_saved(const char *settings_file);

/* 1 when the settings file keeps the logs of normal sessions (detailed_logging; 1 by default). */
int osl_detailed_logging(const char *settings_file);

/* The folder holding this run's log: the log_file's parent when one is given, else logs_dir. 0 when
 * neither yields a path. */
int osl_logs_directory(const char *logs_dir, const char *log_file, char *out, size_t size);

/* Fills `names` with the distinct names of the Vulkan devices the renderer can use and returns how many (none without a
 * usable Vulkan); enumerates only, no device is created, and never aborts on a system whose Vulkan is missing or too old. */
int osl_gpu_names(char (*names)[256], int max);

/* An OslGraphicsCheck: 1 when Vulkan can run the renderer. Otherwise logs why and returns 0. It asks again on every call
 * until it succeeds, so a driver installed meanwhile is found. */
int osl_check_vulkan(char *cause, size_t cause_size, char *advice, size_t advice_size);

/* osl_check_vulkan as far as the renderer saved in settings_file needs Vulkan: OpenGL does not, and Auto can do without. */
int osl_check_renderer(const char *settings_file, char *cause, size_t cause_size, char *advice, size_t advice_size);

/* Builds boot.bin and image.json in `out` from the prepared game folder `app0` (UTF-8 paths). 0 on success; otherwise 1
 * and the reason in `error`. */
int osl_build_boot_image(const char *app0, const char *out, char *error, size_t error_size);

typedef struct {
    const char *label;
    const OslResolutionSite *resolution_sites;
    size_t resolution_site_count;
    uint32_t snapshot_scale_site;
    const OslSkipIntroSites *skip_intro; /* NULL: not available for the build */
    const OslBookshelfSites *bookshelf;  /* NULL: not available for the build */
    const uint32_t *lzcnt_offsets;       /* LZCNT_RANGE_COUNT offsets of a scanned build; NULL: the loader's table */
} OslGameBuild;

/* The supported game build a boot image folder was built from (its image.json); 0 when it is not one. */
int osl_game_build(const char *image_dir, OslGameBuild *build);

/* 1 when every title menu file of the build image_dir was built from carries the Exit Game art (title_exit_assets.h),
 * so the title menu code may show the Exit Game row; otherwise 0 and the reason in `detail`. */
int osl_title_exit_assets_ready(const char *app0, const char *image_dir, char *detail, size_t detail_size);

/* The one readiness check (launcher/game_files.h): 1 when the prepared game and its boot image are a supported,
 * complete installation; otherwise 0 and the reason in `detail`. */
int osl_check_game(const char *app0, const char *image_dir, char *detail, size_t detail_size);

/* Developer/diagnostic CLI: installs `package` into the folders of `app0` and `image_dir` (the same installer the
 * launcher runs). 0 on success; otherwise 1 and a message in `detail`. */
int osl_install_game(const char *package, const char *app0, const char *image_dir, char *detail, size_t detail_size);

typedef enum { OSL_LAUNCHER_PLAY = 0, OSL_LAUNCHER_QUIT = 1, OSL_LAUNCHER_BLOCKED = 2 } OslLauncherResult;

/* Shows the launcher when its rules say so (game files not ready, "Show this launcher" on, or Shift held) and returns
 * once the player pressed Play or quit. Returns OSL_LAUNCHER_PLAY at once when it is not shown.
 * While check_graphics fails, Play is refused: the launcher says why and stays open. A launcher that is not shown
 * explains in a window of its own and returns OSL_LAUNCHER_BLOCKED, as does one whose window cannot open. */
OslLauncherResult osl_launcher_run(const OslLauncherConfig *config);

#ifdef __cplusplus
}
#endif

#endif
