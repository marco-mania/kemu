# SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
#
# SPDX-License-Identifier: GPL-3.0-or-later

# The fuzz target of the OVF parser (docs/fuzzing.md), for
# fuzz/ovf/CMakeLists.txt and for KEMU's tests.

set(KEMU_OVF_FUZZ_DIR ${CMAKE_CURRENT_LIST_DIR})
set(KEMU_OVF_FUZZ_TARGETS ovfparse)
set(KEMU_OVF_FUZZ_SOURCES ${KEMU_OVF_FUZZ_DIR}/../../src/utils/ovfparser.cpp)
set(KEMU_OVF_FUZZ_INCLUDES
    ${KEMU_OVF_FUZZ_DIR}/../../src
    ${KEMU_OVF_FUZZ_DIR}/../../agent/fuzz)
# The parser's test descriptors and manifests are the seeds.
get_filename_component(KEMU_OVF_FUZZ_DATA ${KEMU_OVF_FUZZ_DIR}/../../autotests/data ABSOLUTE)

# Like kemu_add_fuzz_corpus_tests(): one test per target that runs it on its
# corpus and on the seeds, without libFuzzer.
function(kemu_add_ovf_fuzz_corpus_tests)
    set(seeds ${CMAKE_CURRENT_BINARY_DIR}/fuzzovfseeds)
    add_executable(fuzzovfmakeseeds ${KEMU_OVF_FUZZ_DIR}/makeseeds.cpp)
    target_compile_definitions(fuzzovfmakeseeds PRIVATE KEMU_OVF_FUZZ_DATA="${KEMU_OVF_FUZZ_DATA}")
    target_link_libraries(fuzzovfmakeseeds PRIVATE Qt6::Core)
    add_test(NAME fuzzovfseedstest COMMAND fuzzovfmakeseeds ${seeds})
    set_tests_properties(fuzzovfseedstest PROPERTIES FIXTURES_SETUP fuzzovfseeds)

    foreach(target IN LISTS KEMU_OVF_FUZZ_TARGETS)
        set(name fuzz${target}test)
        add_executable(${name} ${KEMU_OVF_FUZZ_DIR}/${target}.cpp ${KEMU_OVF_FUZZ_DIR}/../../agent/fuzz/replay.cpp ${KEMU_OVF_FUZZ_SOURCES})
        target_include_directories(${name} PRIVATE ${KEMU_OVF_FUZZ_INCLUDES})
        target_link_libraries(${name} PRIVATE Qt6::Core)
        add_test(NAME ${name} COMMAND ${name} ${KEMU_OVF_FUZZ_DIR}/corpus/${target} ${seeds}/${target})
        set_tests_properties(${name} PROPERTIES FIXTURES_REQUIRED fuzzovfseeds)
    endforeach()
endfunction()
