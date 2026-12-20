# SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
#
# SPDX-License-Identifier: GPL-3.0-or-later

# Fuzzers for KEMU's OVF parser, a project of its own: it needs Clang with
# libFuzzer and Qt Core, none of KEMU's other dependencies. See
# docs/fuzzing.md.

cmake_minimum_required(VERSION 3.22)
project(kemu-ovf-fuzz LANGUAGES CXX)

if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "The fuzzers need Clang with libFuzzer (docs/fuzzing.md).")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.5.0 REQUIRED COMPONENTS Core)

# Qt's definitions as KDECompilerSettings sets them for KEMU and kemu-agent,
# so the fuzzed code compiles as it ships.
add_compile_definitions(
    QT_NO_CAST_FROM_ASCII
    QT_NO_CAST_FROM_BYTEARRAY
    QT_NO_CAST_TO_ASCII
    QT_NO_FOREACH
    QT_NO_KEYWORDS
    QT_NO_NARROWING_CONVERSIONS_IN_CONNECT
    QT_NO_URL_CAST_FROM_STRING
    QT_STRICT_ITERATORS
    QT_USE_QSTRINGBUILDER
)

include(FuzzTargets.cmake)

# With coverage, the targets run their inputs from files for llvm-cov
# instead of fuzzing.
option(KEMU_FUZZ_COVERAGE "Build for a coverage report instead of fuzzing" OFF)

if(KEMU_FUZZ_COVERAGE)
    set(flags -fprofile-instr-generate -fcoverage-mapping)
    set(main ${KEMU_OVF_FUZZ_DIR}/../../agent/fuzz/replay.cpp)
else()
    # Every sanitizer finding aborts, so that libFuzzer records it; references
    # into frames that have returned count too.
    set(flags -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all -fsanitize-address-use-after-return=always)
    set(main)
endif()

foreach(target IN LISTS KEMU_OVF_FUZZ_TARGETS)
    add_executable(fuzz_${target} ${target}.cpp ${main} ${KEMU_OVF_FUZZ_SOURCES})
    target_include_directories(fuzz_${target} PRIVATE ${KEMU_OVF_FUZZ_INCLUDES})
    target_compile_options(fuzz_${target} PRIVATE ${flags} -g)
    target_link_options(fuzz_${target} PRIVATE ${flags})
    target_link_libraries(fuzz_${target} PRIVATE Qt6::Core)
endforeach()

add_executable(fuzz_makeseeds makeseeds.cpp)
target_compile_definitions(fuzz_makeseeds PRIVATE KEMU_OVF_FUZZ_DATA="${KEMU_OVF_FUZZ_DATA}")
target_link_libraries(fuzz_makeseeds PRIVATE Qt6::Core)
# The seed generator is sanitized the same way, without libFuzzer.
set(seedflags -fsanitize=address,undefined -fno-sanitize-recover=all -fsanitize-address-use-after-return=always)
target_compile_options(fuzz_makeseeds PRIVATE ${seedflags} -g)
target_link_options(fuzz_makeseeds PRIVATE ${seedflags})
