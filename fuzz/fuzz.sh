#!/bin/sh
# SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
#
# SPDX-License-Identifier: GPL-3.0-or-later

# Builds and runs KEMU's fuzzers; each step as docs/fuzzing.md describes it.
#
#   fuzz.sh list                  the targets, their project and what they fuzz
#   fuzz.sh build [TARGET…]       build the fuzzers and the seeds (default: all)
#   fuzz.sh run TARGET [SEC]      fuzz TARGET for SEC seconds (default 1800)
#   fuzz.sh merge TARGET          add what a run found anew to the corpus of TARGET
#   fuzz.sh minimize TARGET       rebuild the corpus of TARGET as a minimal set
#   fuzz.sh replay [TARGET…]      run targets once on their corpus and seeds
#   fuzz.sh coverage [TARGET…]    line coverage of the fuzzed code
#
# BUILD sets the build directory (default: build-fuzz in the source tree),
# which holds one directory per project; CXX the compiler (default: clang++).

set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
build=${BUILD:-$root/build-fuzz}
cxx=${CXX:-clang++}

# A project is a CMake project next to the code its targets fuzz.
projects="wireformat network ovf"

project_dir() {
    case $1 in
    wireformat) echo "$root/agent/fuzz" ;;
    network) echo "$root/fuzz/network" ;;
    ovf) echo "$root/fuzz/ovf" ;;
    esac
}

# As the project's FuzzTargets.cmake lists them.
project_targets() {
    case $1 in
    wireformat) echo "decodebody framereader roundtrip" ;;
    network) echo "netstack" ;;
    ovf) echo "ovfparse" ;;
    esac
}

# The code the coverage report shows.
project_sources() {
    case $1 in
    wireformat) echo "$root/agent/common/wireformat.cpp" ;;
    network) echo "$root/src/utils/dhcpserver.cpp $root/src/utils/dnsserver.cpp $root/src/utils/gatewayresponder.cpp $root/src/utils/ipv4frames.cpp" ;;
    ovf) echo "$root/src/utils/ovfparser.cpp" ;;
    esac
}

describe() {
    case $1 in
    decodebody) echo "decodeBody(), agent/common/wireformat.cpp" ;;
    framereader) echo "FrameReader, agent/common/wireformat.cpp" ;;
    roundtrip) echo "encodeFrame() and FrameReader, agent/common/wireformat.cpp" ;;
    netstack) echo "gateway responder, DHCP and DNS server, src/utils/" ;;
    ovfparse) echo "OvfParser, src/utils/ovfparser.cpp" ;;
    esac
}

max_len() {
    case $1 in
    roundtrip) echo 4096 ;;
    *) echo 8192 ;;
    esac
}

dict() {
    case $1 in
    decodebody | framereader) echo "-dict=$build/wireformat/seeds/agent.dict" ;;
    netstack) echo "-dict=$build/network/seeds/net.dict" ;;
    ovfparse) echo "-dict=$build/ovf/seeds/ovf.dict" ;;
    esac # roundtrip: its input is not CBOR
}

project_of() {
    for project in $projects; do
        case " $(project_targets "$project") " in
        *" $1 "*)
            echo "$project"
            return
            ;;
        esac
    done
    echo "unknown target '$1' (fuzz.sh list shows them)" >&2
    exit 2
}

# The targets given, or all.
targets() {
    if [ $# -eq 0 ]; then
        for project in $projects; do
            project_targets "$project"
        done
        return
    fi
    for target; do
        project_of "$target" >/dev/null
        echo "$target"
    done
}

# Of the targets given (or all), those of the project.
targets_in() {
    project=$1
    shift
    for target in $(targets "$@"); do
        [ "$(project_of "$target")" = "$project" ] && echo "$target"
    done
    true
}

corpus() {
    echo "$(project_dir "$(project_of "$1")")/corpus/$1"
}

# Runs program on the target's corpus and its seeds.
on_inputs() { # target, program and its options
    target=$1
    shift
    "$@" "$(corpus "$target")" "$build/$(project_of "$target")/seeds/$target"
}

configure() { # project, directory, extra cmake arguments
    source=$(project_dir "$1")
    dir=$2
    shift 2
    cmake -S "$source" -B "$dir" -G Ninja -DCMAKE_CXX_COMPILER="$cxx" -DCMAKE_BUILD_TYPE=RelWithDebInfo "$@"
    cmake --build "$dir"
}

case ${1:-} in
list)
    for project in $projects; do
        for target in $(project_targets "$project"); do
            dir=$(project_dir "$project")
            printf '%-12s %-11s %-13s %s\n' "$target" "$project" "${dir#"$root"/}" "$(describe "$target")"
        done
    done
    ;;
build)
    shift
    for project in $projects; do
        [ -n "$(targets_in "$project" "$@")" ] || continue
        configure "$project" "$build/$project"
        rm -rf "$build/$project/seeds"
        "$build/$project/fuzz_makeseeds" "$build/$project/seeds"
    done
    ;;
run)
    target=${2:?target}
    dir="$build/$(project_of "$target")"
    mkdir -p "$dir/work/$target" "$dir/artifacts" "$(corpus "$target")"
    # New inputs go to the work directory; the tree's corpus stays as it is.
    # shellcheck disable=SC2046
    "$dir/fuzz_$target" $(dict "$target") -max_len="$(max_len "$target")" \
        -max_total_time="${3:-1800}" -print_final_stats=1 \
        -artifact_prefix="$dir/artifacts/$target-" \
        "$dir/work/$target" "$(corpus "$target")" "$dir/seeds/$target"
    ;;
merge)
    target=${2:?target}
    dir="$build/$(project_of "$target")"
    mkdir -p "$(corpus "$target")" "$dir/work/$target"
    # Into the corpus as target directory: only inputs with new coverage are
    # added, nothing is removed.
    "$dir/fuzz_$target" -merge=1 -max_len="$(max_len "$target")" \
        "$(corpus "$target")" "$dir/work/$target" "$dir/seeds/$target"
    ;;
minimize)
    target=${2:?target}
    dir="$build/$(project_of "$target")"
    merged="$dir/merged/$target"
    rm -rf "$merged"
    mkdir -p "$merged" "$(corpus "$target")" "$dir/work/$target"
    "$dir/fuzz_$target" -merge=1 -max_len="$(max_len "$target")" \
        "$merged" "$(corpus "$target")" "$dir/work/$target" "$dir/seeds/$target"
    rm -rf "$(corpus "$target")"
    mv "$merged" "$(corpus "$target")"
    ;;
replay)
    shift
    for target in $(targets "$@"); do
        on_inputs "$target" "$build/$(project_of "$target")/fuzz_$target" -runs=0
    done
    ;;
coverage)
    shift
    for project in $projects; do
        selected=$(targets_in "$project" "$@")
        [ -n "$selected" ] || continue
        dir="$build/$project/coverage"
        configure "$project" "$dir" -DKEMU_FUZZ_COVERAGE=ON
        rm -f "$dir/"*.profraw
        # The first program comes as is, the others after -object.
        objects=
        for target in $selected; do
            on_inputs "$target" env LLVM_PROFILE_FILE="$dir/$target.profraw" "$dir/fuzz_$target"
            objects="${objects:+$objects -object }$dir/fuzz_$target"
        done
        llvm-profdata merge -o "$dir/all.profdata" "$dir/"*.profraw
        # shellcheck disable=SC2046,SC2086
        llvm-cov report -instr-profile="$dir/all.profdata" $objects $(project_sources "$project")
        # shellcheck disable=SC2046,SC2086
        llvm-cov show -instr-profile="$dir/all.profdata" $objects -format=html \
            -output-dir="$dir/html" $(project_sources "$project")
        echo "Annotated source: $dir/html/index.html"
    done
    ;;
*)
    sed -n '8,17p' "$0" | sed 's/^# \{0,1\}//'
    exit 2
    ;;
esac
