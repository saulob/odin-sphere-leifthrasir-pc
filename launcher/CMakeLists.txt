# The launcher: TRG Launcher (fetched by tools\build.ps1, built from its copy patched with gpu/patches/trg-launcher)
# in a window of its own that is closed before the loader creates the game window.
set(TRG_DIR ${OSL_SOURCE_DIR_trg-launcher})
set(IMGUI_DIR ${PROJECT_SOURCE_DIR}/gpu/third_party/imgui)

# TRG's settings file, platform helpers and HTTPS downloads do not need Dear ImGui.
add_library(trg_core STATIC ${TRG_DIR}/src/settings.cpp ${TRG_DIR}/src/platform.cpp ${TRG_DIR}/src/download.cpp)
target_include_directories(trg_core PUBLIC ${TRG_DIR}/include)
target_compile_definitions(trg_core PRIVATE _CRT_SECURE_NO_WARNINGS)
if (WIN32)
    target_link_libraries(trg_core PRIVATE shell32 ole32 comdlg32 winhttp)
else()
    target_link_libraries(trg_core PRIVATE Threads::Threads)
endif()

# The launcher draws with the Dear ImGui compiled into the video core library.
add_library(trg_launcher STATIC ${TRG_DIR}/src/launcher.cpp ${TRG_DIR}/src/headers.cpp)
target_include_directories(trg_launcher PUBLIC ${IMGUI_DIR})
target_compile_definitions(trg_launcher PRIVATE _CRT_SECURE_NO_WARNINGS)
target_link_libraries(trg_launcher PUBLIC trg_core oslgpu)

# Written for C++17: in C++20 and later u8string() is a different type.
set_target_properties(trg_core trg_launcher PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)

add_library(osl_imgui_sdl STATIC ${IMGUI_DIR}/backends/imgui_impl_sdl3.cpp ${IMGUI_DIR}/backends/imgui_impl_sdlrenderer3.cpp)
target_include_directories(osl_imgui_sdl PUBLIC ${IMGUI_DIR})
target_link_libraries(osl_imgui_sdl PUBLIC SDL3::SDL3)

# Game files (check, PKG unpacking, install, boot image), the trophies (src/trophies), the settings file and the
# Display options: no window needed (tests link only this).
find_package(ZLIB REQUIRED)
add_library(osl_launcher_core STATIC bookshelf.c boot_image.cpp build_diagnostics.cpp build_scan.cpp controller_prompts.cpp cpk_patch.cpp file_browser.cpp game_files.cpp
    game_install.cpp game_profile.cpp game_source.cpp game_text.cpp game_translation.cpp header_art.cpp latin_font.cpp http_post.cpp incident_client.cpp incident_report.cpp json_lite.cpp log_scrubber.cpp options.cpp other_process.cpp
    prologue_translation.cpp
    localization/ui_text.cpp localization/pt_br_ui_text.cpp
    page_icons.cpp pad_capture.cpp paths.cpp pkg_extract.cpp prompt_layouts.cpp prompt_text.cpp report_history.cpp resolution.c settings.cpp skip_intro.c title_exit_assets.cpp title_menu_exit.c
    save_backup.cpp save_data.cpp save_discovery.cpp save_file_io.cpp save_import.cpp save_page_model.cpp save_sfo.cpp save_zip.cpp
    trophy_content.cpp ${PROJECT_SOURCE_DIR}/src/lzcnt_compat.c ${PROJECT_SOURCE_DIR}/src/cheats.c
    ${PROJECT_SOURCE_DIR}/src/button_config.c ${PROJECT_SOURCE_DIR}/src/shop_watch.c
    ${PROJECT_SOURCE_DIR}/src/trophies/trophy_data.cpp ${PROJECT_SOURCE_DIR}/src/trophies/trophy_key.cpp
    ${PROJECT_SOURCE_DIR}/src/trophies/trophy_pack.cpp ${PROJECT_SOURCE_DIR}/src/trophies/trophy_runtime.cpp
    ${PROJECT_SOURCE_DIR}/src/trophies/trophy_service.cpp ${PROJECT_SOURCE_DIR}/src/trophies/trophy_store.cpp
    ${PROJECT_SOURCE_DIR}/src/trophies/trophy_view.cpp ${PROJECT_SOURCE_DIR}/src/trophies/trp_archive.cpp)
target_include_directories(osl_launcher_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/gpu/shim)
target_link_libraries(osl_launcher_core PUBLIC trg_core SDL3::SDL3 osl_keys PRIVATE ZLIB::ZLIB)
target_compile_definitions(osl_launcher_core PRIVATE OSL_PORT_VERSION="${OSL_PORT_VERSION}")
# Hashes and ciphers: CNG on Windows, OpenSSL's libcrypto elsewhere.
if (WIN32)
    target_sources(osl_launcher_core PRIVATE crypto_win.cpp)
    target_link_libraries(osl_launcher_core PRIVATE bcrypt winhttp)
    set(OSL_LOG_SOURCE ${PROJECT_SOURCE_DIR}/src/runtime_log.c)
else()
    find_package(OpenSSL REQUIRED COMPONENTS Crypto)
    target_sources(osl_launcher_core PRIVATE crypto_openssl.cpp)
    target_link_libraries(osl_launcher_core PRIVATE OpenSSL::Crypto)
    target_link_libraries(osl_launcher_core PUBLIC Threads::Threads)
    set(OSL_LOG_SOURCE ${PROJECT_SOURCE_DIR}/src/runtime_log_posix.c)
endif()
set(OSL_LOG_SOURCES ${OSL_LOG_SOURCE} ${PROJECT_SOURCE_DIR}/src/runtime_session_log.c)

# The sidebar's page icons (assets/launcher/icons/*.svg) as a table of byte arrays, page_icons.cpp.
file(GLOB OSL_PAGE_ICONS CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/assets/launcher/icons/*.svg)
list(SORT OSL_PAGE_ICONS)
set(OSL_PAGE_ICON_LIST ${CMAKE_BINARY_DIR}/generated/page_icons.txt)
file(CONFIGURE OUTPUT ${OSL_PAGE_ICON_LIST} CONTENT "${OSL_PAGE_ICONS}")
set(OSL_PAGE_ICON_SOURCE ${CMAKE_BINARY_DIR}/generated/page_icon_data.cpp)
add_custom_command(OUTPUT ${OSL_PAGE_ICON_SOURCE}
    COMMAND ${CMAKE_COMMAND} -DINPUT_LIST=${OSL_PAGE_ICON_LIST} -DOUTPUT=${OSL_PAGE_ICON_SOURCE} -DSYMBOL=kPageIconFiles
            -P ${CMAKE_CURRENT_SOURCE_DIR}/embed_files.cmake
    DEPENDS ${OSL_PAGE_ICON_LIST} ${OSL_PAGE_ICONS} ${CMAKE_CURRENT_SOURCE_DIR}/embed_files.cmake
    COMMENT "Embedding the page icons")
target_sources(osl_launcher_core PRIVATE ${OSL_PAGE_ICON_SOURCE})

# The port's Menu & Subtitles text (localization/en, localization/pt-BR, localization/ko) as a table of byte arrays, game_translation.h.
file(GLOB OSL_LOCALIZATION_FILES CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/localization/en/sheets/*.json
    ${PROJECT_SOURCE_DIR}/localization/en/sources/*.json ${PROJECT_SOURCE_DIR}/localization/pt-BR/sheets/*.json
    ${PROJECT_SOURCE_DIR}/localization/pt-BR/font/*.json ${PROJECT_SOURCE_DIR}/localization/pt-BR/visual/*.dcpx
    ${PROJECT_SOURCE_DIR}/localization/pt-BR/visual/*.oslv ${PROJECT_SOURCE_DIR}/localization/pt-BR/visual/untranslated.json
    ${PROJECT_SOURCE_DIR}/localization/ko/sheets/*.json ${PROJECT_SOURCE_DIR}/localization/ko/font/*.json
    ${PROJECT_SOURCE_DIR}/localization/ko/font/*.z ${PROJECT_SOURCE_DIR}/localization/ko/visual/*.oslv)
list(FILTER OSL_LOCALIZATION_FILES EXCLUDE REGEX "/en/sources/US\.json$")
list(SORT OSL_LOCALIZATION_FILES)
set(OSL_LOCALIZATION_LIST ${CMAKE_BINARY_DIR}/generated/localization_files.txt)
file(CONFIGURE OUTPUT ${OSL_LOCALIZATION_LIST} CONTENT "${OSL_LOCALIZATION_FILES}")
set(OSL_LOCALIZATION_SOURCE ${CMAKE_BINARY_DIR}/generated/localization_data.cpp)
add_custom_command(OUTPUT ${OSL_LOCALIZATION_SOURCE}
    COMMAND ${CMAKE_COMMAND} -DINPUT_LIST=${OSL_LOCALIZATION_LIST} -DOUTPUT=${OSL_LOCALIZATION_SOURCE} -DSYMBOL=kLocalizationFiles
            -DBASE_DIR=${PROJECT_SOURCE_DIR}/localization -P ${CMAKE_CURRENT_SOURCE_DIR}/embed_files.cmake
    DEPENDS ${OSL_LOCALIZATION_LIST} ${OSL_LOCALIZATION_FILES} ${CMAKE_CURRENT_SOURCE_DIR}/embed_files.cmake
    COMMENT "Embedding the Menu & Subtitles translations")
target_sources(osl_launcher_core PRIVATE ${OSL_LOCALIZATION_SOURCE})

# The Trophies page's Portuguese (Brazil) text (localization/pt-BR/trophies.tsv), trophy_translation.h.
set(OSL_TROPHY_TEXT ${PROJECT_SOURCE_DIR}/localization/pt-BR/trophies.tsv)
set(OSL_TROPHY_TEXT_LIST ${CMAKE_BINARY_DIR}/generated/trophy_text_files.txt)
file(CONFIGURE OUTPUT ${OSL_TROPHY_TEXT_LIST} CONTENT "${OSL_TROPHY_TEXT}")
set(OSL_TROPHY_TEXT_SOURCE ${CMAKE_BINARY_DIR}/generated/trophy_text_data.cpp)
add_custom_command(OUTPUT ${OSL_TROPHY_TEXT_SOURCE}
    COMMAND ${CMAKE_COMMAND} -DINPUT_LIST=${OSL_TROPHY_TEXT_LIST} -DOUTPUT=${OSL_TROPHY_TEXT_SOURCE} -DSYMBOL=kTrophyTextFiles
            -P ${CMAKE_CURRENT_SOURCE_DIR}/embed_files.cmake
    DEPENDS ${OSL_TROPHY_TEXT_LIST} ${OSL_TROPHY_TEXT} ${CMAKE_CURRENT_SOURCE_DIR}/embed_files.cmake
    COMMENT "Embedding the Portuguese (Brazil) trophy text")
target_sources(osl_launcher_core PRIVATE trophy_translation.cpp ${OSL_TROPHY_TEXT_SOURCE})

# The Controller prompts patch (prompts/xbox-prompts.dcpx) as a byte array, prompts_patch.h.
set(OSL_PROMPTS_PATCH ${CMAKE_CURRENT_SOURCE_DIR}/prompts/xbox-prompts.dcpx)
set(OSL_PROMPTS_PATCH_SOURCE ${CMAKE_BINARY_DIR}/generated/prompts_patch_data.cpp)
add_custom_command(OUTPUT ${OSL_PROMPTS_PATCH_SOURCE}
    COMMAND ${CMAKE_COMMAND} -DINPUT=${OSL_PROMPTS_PATCH} -DOUTPUT=${OSL_PROMPTS_PATCH_SOURCE} -DSYMBOL=kXboxPromptsPatch
            -P ${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake
    DEPENDS ${OSL_PROMPTS_PATCH} ${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake
    COMMENT "Embedding prompts/xbox-prompts.dcpx")

# The title menu patch (title/title-exit.dcpx) as a byte array, title_patch.h.
set(OSL_TITLE_PATCH ${CMAKE_CURRENT_SOURCE_DIR}/title/title-exit.dcpx)
set(OSL_TITLE_PATCH_SOURCE ${CMAKE_BINARY_DIR}/generated/title_patch_data.cpp)
add_custom_command(OUTPUT ${OSL_TITLE_PATCH_SOURCE}
    COMMAND ${CMAKE_COMMAND} -DINPUT=${OSL_TITLE_PATCH} -DOUTPUT=${OSL_TITLE_PATCH_SOURCE} -DSYMBOL=kTitleExitPatch
            -P ${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake
    DEPENDS ${OSL_TITLE_PATCH} ${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake
    COMMENT "Embedding title/title-exit.dcpx")

# The launcher's self-update from GitHub releases (update_config.cpp, updater/).
set(OSL_UPDATER_SOURCES updater/github_release.cpp updater/json.cpp updater/sha256.cpp updater/update_controller.cpp
    updater/update_job.cpp updater/update_paths.cpp updater/update_platform.cpp updater/update_zip.cpp updater/version.cpp)

add_library(osl_launcher STATIC host.cpp incident_page.cpp launcher.cpp my_reports_page.cpp package_browser.cpp problem_dialog.cpp save_page.cpp shift_key.cpp
    trophy_page.cpp
    update_config.cpp ${OSL_UPDATER_SOURCES} updater/update_ui.cpp ${OSL_PROMPTS_PATCH_SOURCE}
    ${OSL_TITLE_PATCH_SOURCE})
target_compile_definitions(osl_launcher PRIVATE OSL_PORT_VERSION="${OSL_PORT_VERSION}")
target_include_directories(osl_launcher PRIVATE ${PROJECT_SOURCE_DIR}/gpu/shim)
target_link_libraries(osl_launcher PUBLIC osl_launcher_core trg_launcher osl_imgui_sdl miniz ${CMAKE_DL_LIBS})

# Windows: the helper that replaces the program after the launcher exits. It runs alone from a temporary folder,
# so it is linked statically and imports only Windows' own DLLs (checked by tools\package.ps1 and the helper tests).
# Release packages ship tools\build-updater.ps1's build of these sources instead of this target.
if (WIN32)
    set(OSL_UPDATER_HELPER_SOURCES updater/helper_main.cpp updater/install_transaction.cpp updater/sha256.cpp
        updater/update_job.cpp updater/update_paths.cpp updater/update_platform.cpp)
    set_source_files_properties(updater/trg-updater.rc PROPERTIES OBJECT_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/updater/trg-updater.manifest")
    add_executable(trg-updater WIN32 ${OSL_UPDATER_HELPER_SOURCES} updater/trg-updater.rc)
    target_include_directories(trg-updater PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(trg-updater PRIVATE OSL_UPDATER_HELPER_BUILD=1)
    target_compile_options(trg-updater PRIVATE -Wall -Wextra)
    target_link_libraries(trg-updater PRIVATE shell32 user32)
    target_link_options(trg-updater PRIVATE -static)
    set_target_properties(trg-updater PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
endif()

set_target_properties(osl_launcher_core osl_launcher PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(osl_launcher_core PRIVATE -Wall -Wextra)
target_compile_options(osl_launcher PRIVATE -Wall -Wextra)

# Focused updater tests (tools\test.ps1): versions, release JSON, checksums, ZIP safety, protected paths, the install
# transaction, rollback and the update configuration; no network. Not part of the default build.
add_executable(osl-update-tests EXCLUDE_FROM_ALL ../tests/update_tests.cpp update_config.cpp ${OSL_UPDATER_SOURCES}
    updater/install_transaction.cpp)
target_compile_definitions(osl-update-tests PRIVATE OSL_UPDATER_HELPER_BUILD=1 OSL_PORT_VERSION="${OSL_PORT_VERSION}"
    OSL_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_link_libraries(osl-update-tests PRIVATE osl_launcher_core miniz)
set_target_properties(osl-update-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(osl-update-tests PRIVATE -Wall -Wextra)

# Update failures against a scripted loopback HTTP server: 404, 500, 504, dropped connections, stalls, cancellation,
# redirects and retries; no Internet.
add_executable(osl-update-network-tests EXCLUDE_FROM_ALL ../tests/update_network_tests.cpp ${OSL_UPDATER_SOURCES})
target_compile_definitions(osl-update-network-tests PRIVATE OSL_PORT_VERSION="${OSL_PORT_VERSION}")
target_include_directories(osl-update-network-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(osl-update-network-tests PRIVATE osl_launcher_core miniz)
if (WIN32)
    target_link_libraries(osl-update-network-tests PRIVATE ws2_32)
endif()
set_target_properties(osl-update-network-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(osl-update-network-tests PRIVATE -Wall -Wextra)

# The real trg-updater.exe run alone from a temporary folder: imports, parent wait, replacement, restart quoting,
# test variable removal and rollback. The marker stands in for the launcher it waits for and restarts.
if (WIN32)
    add_executable(osl-update-restart-marker EXCLUDE_FROM_ALL WIN32 ../tests/update_restart_marker.cpp)
    target_link_libraries(osl-update-restart-marker PRIVATE shell32)
    target_link_options(osl-update-restart-marker PRIVATE -static)
    set_target_properties(osl-update-restart-marker PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF)
    target_compile_options(osl-update-restart-marker PRIVATE -Wall -Wextra)

    add_executable(osl-update-helper-tests EXCLUDE_FROM_ALL ../tests/update_helper_tests.cpp)
    target_compile_definitions(osl-update-helper-tests PRIVATE OSL_UPDATER_EXE="$<TARGET_FILE:trg-updater>"
        OSL_MARKER_EXE="$<TARGET_FILE:osl-update-restart-marker>")
    target_link_libraries(osl-update-helper-tests PRIVATE shell32)
    add_dependencies(osl-update-helper-tests trg-updater osl-update-restart-marker)

    # A program that requires elevation: CreateProcess fails with error 740 without showing a prompt.
    add_executable(osl-update-elevated-marker EXCLUDE_FROM_ALL WIN32 ../tests/update_restart_marker.cpp
        ../tests/update_elevated_marker.rc)
    set_source_files_properties(../tests/update_elevated_marker.rc PROPERTIES OBJECT_DEPENDS
        "${PROJECT_SOURCE_DIR}/tests/update_elevated_marker.manifest")
    target_link_libraries(osl-update-elevated-marker PRIVATE shell32)
    target_link_options(osl-update-elevated-marker PRIVATE -static)
    set_target_properties(osl-update-elevated-marker PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF)
    target_compile_options(osl-update-elevated-marker PRIVATE -Wall -Wextra)

    # asInvoker manifests keep Windows' elevation heuristics away from test programs that provoke error 740.
    foreach (test osl-update-tests osl-update-network-tests osl-update-helper-tests)
        target_sources(${test} PRIVATE updater/trg-updater.rc)
        target_compile_definitions(${test} PRIVATE OSL_ELEVATED_EXE="$<TARGET_FILE:osl-update-elevated-marker>")
        add_dependencies(${test} osl-update-elevated-marker)
    endforeach()
    target_compile_definitions(osl-update-tests PRIVATE OSL_MARKER_EXE="$<TARGET_FILE:osl-update-restart-marker>")
    target_compile_definitions(osl-update-network-tests PRIVATE OSL_MARKER_EXE="$<TARGET_FILE:osl-update-restart-marker>")
    add_dependencies(osl-update-tests osl-update-restart-marker)
    add_dependencies(osl-update-network-tests osl-update-restart-marker)
    target_link_libraries(osl-update-network-tests PRIVATE advapi32)
    set_target_properties(osl-update-helper-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_compile_options(osl-update-helper-tests PRIVATE -Wall -Wextra)
endif()

# The launcher window's renderer selection, fallback, frame pacing and telemetry; no window.
add_executable(osl-launcher-frame-tests EXCLUDE_FROM_ALL ../tests/launcher_frame_tests.cpp)
target_compile_definitions(osl-launcher-frame-tests PRIVATE OSL_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_link_libraries(osl-launcher-frame-tests PRIVATE osl_launcher_core)
set_target_properties(osl-launcher-frame-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(osl-launcher-frame-tests PRIVATE -Wall -Wextra -Werror)

# The Bug Report page's logic against a stand-in transport and synthetic logs: no window, no network (tools\test.ps1).
add_executable(osl-bug-report-tests EXCLUDE_FROM_ALL ../tests/bug_report_tests.cpp)
target_compile_definitions(osl-bug-report-tests PRIVATE OSL_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_link_libraries(osl-bug-report-tests PRIVATE osl_launcher_core)
set_target_properties(osl-bug-report-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(osl-bug-report-tests PRIVATE -Wall -Wextra)

# Unsupported-build diagnostics on synthetic data, plus the local game folders and packages when present; no window.
add_executable(osl-build-diagnostics-tests EXCLUDE_FROM_ALL ../tests/build_diagnostics_tests.cpp)
target_compile_definitions(osl-build-diagnostics-tests PRIVATE OSL_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_include_directories(osl-build-diagnostics-tests PRIVATE ${PROJECT_SOURCE_DIR}/tests)
target_link_libraries(osl-build-diagnostics-tests PRIVATE osl_launcher_core ZLIB::ZLIB)
set_target_properties(osl-build-diagnostics-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(osl-build-diagnostics-tests PRIVATE -Wall -Wextra -Werror)

# The cheats: table, settings, Cheats page, signature locator and patch, the Issue #20 reference bytes, the local
# prepared builds, coexistence with the other image patches and the diagnostics; no window.
add_executable(osl-cheats-tests EXCLUDE_FROM_ALL ../tests/cheats_tests.cpp ../tests/cheats_menu_tests.cpp
    ../tests/experience_tests.cpp ../tests/cheats_classic_tests.cpp ../src/runtime_cheats.cpp)
target_compile_definitions(osl-cheats-tests PRIVATE OSL_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_include_directories(osl-cheats-tests PRIVATE ${PROJECT_SOURCE_DIR}/tests)
target_link_libraries(osl-cheats-tests PRIVATE osl_launcher_core)
set_target_properties(osl-cheats-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(osl-cheats-tests PRIVATE -Wall -Wextra -Werror)

# Refined's shop sale: the local prepared builds' own routines run in memory, and the sale watch; no window, no game.
add_executable(osl-shop-tests EXCLUDE_FROM_ALL ../tests/shop_sale_tests.cpp)
target_compile_definitions(osl-shop-tests PRIVATE OSL_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_link_libraries(osl-shop-tests PRIVATE osl_launcher_core)
set_target_properties(osl-shop-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(osl-shop-tests PRIVATE -Wall -Wextra -Werror)

# The key door prompt: the local prepared builds' own routine and C library over the text served; no window, no game.
add_executable(osl-key-door-tests EXCLUDE_FROM_ALL ../tests/key_door_tests.cpp)
target_compile_definitions(osl-key-door-tests PRIVATE OSL_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_link_libraries(osl-key-door-tests PRIVATE osl_launcher_core)
set_target_properties(osl-key-door-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(osl-key-door-tests PRIVATE -Wall -Wextra -Werror)

# The Saves page's logic on synthetic saves in a temporary folder; no window, no game (tools\test.ps1).
add_executable(osl-save-page-tests EXCLUDE_FROM_ALL ../tests/save_page_tests.cpp)
target_compile_definitions(osl-save-page-tests PRIVATE OSL_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_link_libraries(osl-save-page-tests PRIVATE osl_launcher_core ZLIB::ZLIB)
set_target_properties(osl-save-page-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(osl-save-page-tests PRIVATE -Wall -Wextra -Werror)

# The sidebar's page icons and the header art: lookup, rasterizing, placement and scaling; no window.
add_executable(osl-launcher-asset-tests EXCLUDE_FROM_ALL ../tests/launcher_asset_tests.cpp)
target_compile_definitions(osl-launcher-asset-tests PRIVATE OSL_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_link_libraries(osl-launcher-asset-tests PRIVATE osl_launcher_core)
set_target_properties(osl-launcher-asset-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(osl-launcher-asset-tests PRIVATE -Wall -Wextra)

# Focused tests of the local trophies (tools\test.ps1); not part of the default build.
find_package(PNG REQUIRED)
add_executable(osl-trophy-tests EXCLUDE_FROM_ALL ../tests/trophy_tests.cpp ${OSL_LOG_SOURCES} ../gpu/shim/osl_png.cpp)
target_link_libraries(osl-trophy-tests PRIVATE osl_launcher_core PNG::PNG)
target_include_directories(osl-trophy-tests PRIVATE ${PROJECT_SOURCE_DIR}/gpu/shim)
target_compile_definitions(osl-trophy-tests PRIVATE OSL_TROPHY_SOURCE_DIR="${PROJECT_SOURCE_DIR}/src/trophies")
set_target_properties(osl-trophy-tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(osl-trophy-tests PRIVATE -Wall -Wextra)
