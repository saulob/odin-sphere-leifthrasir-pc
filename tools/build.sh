#!/usr/bin/env bash
# Builds odin_sphere_leifthrasir on Linux x86_64 incrementally (Clang, CMake + Ninja): the Linux counterpart of
# tools/build.ps1. Development builds are RelWithDebInfo; --release builds CMake's Release configuration in its own
# folder, the one tools/package-linux.sh packages.
#
#   tools/build.sh             build build/cmake/linux/bin/odin_sphere_leifthrasir
#   tools/build.sh --release   build build/cmake/linux-release/bin/odin_sphere_leifthrasir (Release)
#   tools/build.sh --clean     delete the configuration's build folder first
#   tools/build.sh --test      also build and run the focused and feature tests (headless)
#   tools/build.sh --configure-only
#                              fetch the pinned sources and configure, build nothing (tools\test.ps1 -Linux)
#
# Missing tools or libraries are listed; packaging/linux/ci-deps.sh installs them on Ubuntu 20.04 (the release baseline).
set -euo pipefail
[[ -z ${UB_RUN_ID:-} && -x /opt/ubuntu-build/bin/ub-run ]] && exec /opt/ubuntu-build/bin/ub-run --project osl --config dev -- bash "$0" "$@"
root=$(cd -- "$(dirname -- "$0")/.." && pwd)
build_dir=$root/build/cmake/linux
config=RelWithDebInfo
clean=0 test=0 configure_only=0
while (($#)); do
    case $1 in
        --release) build_dir=$root/build/cmake/linux-release config=Release ;;
        --clean) clean=1 ;;
        --test) test=1 ;;
        --configure-only) configure_only=1 ;;
        -h|--help) sed -n '2,13p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
    shift
done

step() { printf '\n==> %s\n' "$*"; }
die() { echo "ERROR: $*" >&2; exit 1; }

[[ $(uname -s) == Linux && $(uname -m) == x86_64 ]] || die 'This script builds for Linux x86_64 only (Windows: tools\build.ps1).'

cc=${CC:-clang} cxx=${CXX:-clang++}
missing=()
for tool in "$cc" "$cxx" cmake ninja pkg-config git; do
    command -v "$tool" >/dev/null || missing+=("$tool")
done
command -v glslang >/dev/null || command -v glslangValidator >/dev/null || missing+=(glslang)
if command -v pkg-config >/dev/null; then
    for module in sdl3 freetype2 libpng zlib openssl libxxhash vulkan; do
        pkg-config --exists "$module" || missing+=("pkg-config:$module")
    done
fi
if ((${#missing[@]})); then
    echo "Missing: ${missing[*]}" >&2
    echo 'packaging/linux/ci-deps.sh prepares the Ubuntu 20.04 release build environment (docs/LINUX.md).' >&2
    exit 1
fi

step "Toolchain $($cc --version | head -1), $config"

# As tools\build.ps1: a fetched dependency stays the pristine checkout of its pinned commit, recorded in .osl_commit;
# CMake builds the patched copies (cmake/OslPinnedSources.cmake).
step 'Pinned sources (gpu/deps.txt)'
while read -r path url commit; do
    [[ -z ${path:-} || $path == \#* ]] && continue
    dir=$root/gpu/$path
    [[ -f $dir/.osl_commit && $(<"$dir/.osl_commit") == "$commit" ]] && continue
    echo "Fetching $path (${commit:0:7})"
    rm -rf "$dir"
    mkdir -p "$dir"
    git -C "$dir" init --quiet
    git -C "$dir" fetch --quiet --depth 1 "$url" "$commit"
    git -C "$dir" -c advice.detachedHead=false checkout --quiet FETCH_HEAD
    [[ -f $dir/.gitmodules ]] && git -C "$dir" submodule update --quiet --init --recursive --depth 1
    printf '%s' "$commit" > "$dir/.osl_commit"
done < "$root/gpu/deps.txt"

((clean)) && { step "Cleaning ${build_dir#"$root"/}"; rm -rf "$build_dir"; }
if ! grep -qs "CMAKE_BUILD_TYPE:STRING=$config" "$build_dir/CMakeCache.txt" || [[ ! -f $build_dir/build.ninja ]]; then
    step 'Configuring'
    cmake -S "$root" -B "$build_dir" -G Ninja -DCMAKE_BUILD_TYPE=$config \
        -DCMAKE_C_COMPILER="$cc" -DCMAKE_CXX_COMPILER="$cxx"
fi
((configure_only)) && exit 0
step 'Building'
targets=(odin_sphere_leifthrasir)
feature_tests=(osl-cheats-tests osl-text-tests osl-ui-text-tests osl-bug-report-tests osl-build-diagnostics-tests
               osl-runtime-stability-tests osl-runtime-overlay-tests osl-launcher-asset-tests osl-frame-pacing-tests
               osl-renderer-selection-tests osl-buffer-arena-tests osl-update-network-tests osl-opengl-backend-tests
               osl-opengl-perf-tests osl-savedata-tests osl-save-page-tests osl-shop-tests osl-key-door-tests
               osl-launcher-frame-tests)
((test)) && targets+=(osl-tests osl-log-tests osl-trophy-tests osl-window-tests osl-cursor-tests osl-runtime-tests
                      osl-tiling-tests osl-update-tests osl-isa-tests osl-notice-tests "${feature_tests[@]}")
ninja -C "$build_dir" "${targets[@]}"
loader=$build_dir/bin/odin_sphere_leifthrasir
[[ -x $loader ]] || die "Missing $loader"

if ((test)); then
    step 'Running the patch workflow tests'
    cmake "-DOSL_TEST_DIR=$build_dir/patch-workflow-tests" -P "$root/tests/patch_workflow_tests.cmake"
    for test_program in osl-tests osl-log-tests osl-trophy-tests osl-window-tests osl-cursor-tests osl-notice-tests \
                        osl-runtime-tests osl-tiling-tests osl-update-tests osl-isa-tests "${feature_tests[@]}"; do
        step "Running $test_program"
        if [[ $test_program == osl-tests ]]; then
            game_tests=$("$build_dir/bin/$test_program") || { printf '%s\n' "$game_tests"; exit 1; }
            printf '%s\n' "$game_tests"
            for label in 'CUSA05083 1.00 USA' 'CUSA05083 1.01 USA' 'CUSA01290 1.00 Japan' 'CUSA01290 1.02 Japan' \
                         'CUSA05262 1.00 Europe' 'CUSA05262 1.01 Europe' 'CUSA03873 1.00 HK' 'CUSA03873 1.00 Asia'; do
                grep -qxE "  $label +PASS" <<<"$game_tests" || die "Build parity has no PASS row for $label"
            done
            "$build_dir/bin/$test_program" --controls
        else
            "$build_dir/bin/$test_program"
        fi
    done
fi
printf '\nBuilt %s\n' "$loader"
