#!/bin/sh
# SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
#
# SPDX-License-Identifier: GPL-3.0-or-later

# Builds and runs the fuzzers of the agent protocol's wire format; each step
# as docs/fuzzing.md describes it.
#
#   fuzz.sh build             build the fuzzers and the seeds
#   fuzz.sh run TARGET [SEC]  fuzz TARGET for SEC seconds (default 1800)
#   fuzz.sh merge TARGET      add what a run found anew to the corpus of TARGET
#   fuzz.sh minimize TARGET   rebuild the corpus of TARGET as a minimal set
#   fuzz.sh replay            run every target once on its corpus
#   fuzz.sh coverage          line coverage of wireformat.cpp by the corpus
#
# BUILD sets the build directory (default: build-fuzz in the source tree),
# CXX the compiler (default: clang++).

set -eu

here=$(cd "$(dirname "$0")" && pwd)
build=${BUILD:-$here/../../build-fuzz}
cxx=${CXX:-clang++}
targets="decodebody framereader roundtrip"

max_len() {
    case $1 in
    roundtrip) echo 4096 ;;
    *) echo 8192 ;;
    esac
}

dict() {
    case $1 in
    roundtrip) ;; # its input is not CBOR
    *) echo "-dict=$build/seeds/agent.dict" ;;
    esac
}

check_target() {
    case " $targets " in
    *" $1 "*) ;;
    *) echo "unknown target '$1' (one of: $targets)" >&2; exit 2 ;;
    esac
}

configure() { # directory, extra cmake arguments
    dir=$1
    shift
    cmake -S "$here" -B "$dir" -G Ninja -DCMAKE_CXX_COMPILER="$cxx" -DCMAKE_BUILD_TYPE=RelWithDebInfo "$@"
    cmake --build "$dir"
}

case ${1:-} in
build)
    configure "$build"
    rm -rf "$build/seeds"
    "$build/fuzz_makeseeds" "$build/seeds"
    ;;
run)
    target=${2:?target}
    check_target "$target"
    mkdir -p "$build/work/$target" "$build/artifacts"
    # New inputs go to the work directory; the tree's corpus stays as it is.
    # shellcheck disable=SC2046
    "$build/fuzz_$target" $(dict "$target") -max_len="$(max_len "$target")" \
        -max_total_time="${3:-1800}" -print_final_stats=1 \
        -artifact_prefix="$build/artifacts/$target-" \
        "$build/work/$target" "$here/corpus/$target" "$build/seeds/$target"
    ;;
merge)
    target=${2:?target}
    check_target "$target"
    mkdir -p "$here/corpus/$target" "$build/work/$target"
    # Into the corpus as target directory: only inputs with new coverage are
    # added, nothing is removed.
    "$build/fuzz_$target" -merge=1 -max_len="$(max_len "$target")" \
        "$here/corpus/$target" "$build/work/$target" "$build/seeds/$target"
    ;;
minimize)
    target=${2:?target}
    check_target "$target"
    merged="$build/merged/$target"
    rm -rf "$merged"
    mkdir -p "$merged" "$here/corpus/$target" "$build/work/$target"
    "$build/fuzz_$target" -merge=1 -max_len="$(max_len "$target")" \
        "$merged" "$here/corpus/$target" "$build/work/$target" "$build/seeds/$target"
    rm -rf "$here/corpus/$target"
    mv "$merged" "$here/corpus/$target"
    ;;
replay)
    for target in $targets; do
        "$build/fuzz_$target" -runs=0 "$here/corpus/$target"
    done
    ;;
coverage)
    configure "$build/coverage" -DKEMU_FUZZ_COVERAGE=ON
    rm -f "$build/coverage/"*.profraw
    for target in $targets; do
        LLVM_PROFILE_FILE="$build/coverage/$target.profraw" "$build/coverage/fuzz_$target" "$here/corpus/$target"
    done
    llvm-profdata merge -o "$build/coverage/all.profdata" "$build/coverage/"*.profraw
    # The first program comes as is, the others after -object.
    objects="$build/coverage/fuzz_decodebody"
    for target in $targets; do
        [ "$target" = decodebody ] || objects="$objects -object $build/coverage/fuzz_$target"
    done
    # shellcheck disable=SC2086
    llvm-cov report -instr-profile="$build/coverage/all.profdata" $objects "$here/../common/wireformat.cpp"
    # shellcheck disable=SC2086
    llvm-cov show -instr-profile="$build/coverage/all.profdata" $objects -format=html \
        -output-dir="$build/coverage/html" "$here/../common/wireformat.cpp"
    echo "Annotated source: $build/coverage/html/index.html"
    ;;
*)
    sed -n '9,17p' "$0" | sed 's/^# \{0,1\}//'
    exit 2
    ;;
esac
