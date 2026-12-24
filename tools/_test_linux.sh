#!/usr/bin/env bash
# The Linux side of tools/test.ps1 -Linux: builds the targets of a plan and runs its steps, reporting on stdout
#   @@B|name   @@O|name|line   @@E|name|exit|milliseconds   @@S|name|status|reason   @@DONE
# Plan lines are tab separated: "env NAME VALUE" or "step NAME TARGET SECONDS DIRECTORY COMMAND..." (TARGET - for none).
#
#   tools/_test_linux.sh <plan> [jobs]
set -uo pipefail

root=$(cd -- "$(dirname -- "$0")/.." && pwd)
plan=${1:?usage: _test_linux.sh <plan> [jobs]}
jobs=${2:-1}
[[ -r $plan ]] || { echo "ERROR: cannot read the test plan $plan" >&2; exit 2; }
build_dir=$root/build/cmake/linux

names=() targets=() limits=() directories=() commands=() wanted=()
declare -A seen=() stale=()
while IFS=$'\t' read -r -a field || ((${#field[@]})); do
    case ${field[0]:-} in
        env) export "${field[1]}=${field[2]:-}" ;;
        step)
            names+=("${field[1]}") targets+=("${field[2]}") limits+=("${field[3]}") directories+=("${field[4]}")
            commands+=("$(printf '%s\x1f' "${field[@]:5}")")
            if [[ ${field[2]} != - && -z ${seen[${field[2]}]:-} ]]; then
                seen[${field[2]}]=1
                wanted+=("${field[2]}")
            fi ;;
    esac
done < "$plan"

# The dev configuration owns build/cmake/linux (tools/build.sh), so its lock keeps the two apart.
if ((${#wanted[@]})) && [[ -z ${UB_RUN_ID:-} && -x /opt/ubuntu-build/bin/ub-run ]]; then
    exec /opt/ubuntu-build/bin/ub-run --project osl --config dev -- bash "$0" "$@"
fi

scratch=$(mktemp -d) || exit 2
trap 'rm -rf -- "$scratch"' EXIT
if ! command -v cc >/dev/null && command -v clang >/dev/null; then
    ln -s "$(command -v clang)" "$scratch/cc"
    PATH=$PATH:$scratch
fi

now_ms() { echo $(($(date +%s%N) / 1000000)); }

run_step() { # name seconds directory command...
    local name=$1 limit=$2 directory=$3 begin code line temporary
    shift 3
    printf '@@B|%s\n' "$name"
    begin=$(now_ms)
    temporary=$(mktemp -d -p "$scratch")
    (cd -- "$directory" && TMPDIR=$temporary exec timeout --kill-after=10 "$limit" stdbuf -oL -eL "$@") </dev/null 2>&1 |
        while IFS= read -r line || [[ -n $line ]]; do printf '@@O|%s|%s\n' "$name" "$line"; done
    code=${PIPESTATUS[0]}
    rm -rf -- "$temporary"
    printf '@@E|%s|%s|%s\n' "$name" "$code" $(($(now_ms) - begin))
    return "$code"
}

if ((${#wanted[@]})); then
    if ! run_step linux-environment 1800 "$root" bash "$root/tools/build.sh" --configure-only; then
        printf '@@S|build-tests|blocked|the Linux build environment could not be prepared\n'
        for name in "${names[@]}"; do
            printf '@@S|%s|blocked|the Linux build environment could not be prepared\n' "$name"
        done
        echo '@@DONE'
        exit 0
    fi
    code=0
    run_step build-tests 5400 "$root" ninja -C "$build_dir" -k 0 "${wanted[@]}" || code=$?
    if ((code)); then
        for target in "${wanted[@]}"; do
            if ((code != 124)) && ninja -C "$build_dir" "$target" >/dev/null 2>&1; then
                echo "$target: built, up to date"
            else
                stale[$target]=1
                echo "$target: NOT BUILT, its old program will not run"
            fi
        done
    fi
fi

for index in "${!names[@]}"; do
    name=${names[index]} target=${targets[index]}
    if [[ $target != - && -n ${stale[$target]:-} ]]; then
        printf '@@S|%s|blocked|%s did not build (see build.log), so the old program was not run\n' "$name" "$target"
        continue
    fi
    IFS=$'\x1f' read -r -a command <<<"${commands[index]}"
    while (($(jobs -rp | wc -l) >= jobs)); do wait -n || true; done
    if ((jobs > 1)); then
        run_step "$name" "${limits[index]}" "${directories[index]}" "${command[@]}" &
    else
        run_step "$name" "${limits[index]}" "${directories[index]}" "${command[@]}"
    fi
done
wait
echo '@@DONE'
