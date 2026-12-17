# SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
#
# SPDX-License-Identifier: GPL-3.0-or-later

# The fuzz targets of the agent protocol's wire format (docs/fuzzing.md), for
# agent/fuzz/CMakeLists.txt and for the tests of KEMU and kemu-agent.

set(KEMU_FUZZ_DIR ${CMAKE_CURRENT_LIST_DIR})
set(KEMU_FUZZ_TARGETS decodebody framereader roundtrip)

# One test per target that runs it on its corpus and on the seeds, without
# libFuzzer. The seeds hold the edge cases, which a minimized corpus need not
# keep; a test before the others writes them.
function(kemu_add_fuzz_corpus_tests prefix)
    set(seeds ${CMAKE_CURRENT_BINARY_DIR}/${prefix}fuzzseeds)
    add_executable(${prefix}fuzzmakeseeds ${KEMU_FUZZ_DIR}/makeseeds.cpp ${KEMU_FUZZ_DIR}/../common/wireformat.cpp)
    target_include_directories(${prefix}fuzzmakeseeds PRIVATE ${KEMU_FUZZ_DIR}/../common)
    target_link_libraries(${prefix}fuzzmakeseeds PRIVATE Qt6::Core)
    add_test(NAME ${prefix}fuzzseedstest COMMAND ${prefix}fuzzmakeseeds ${seeds})
    set_tests_properties(${prefix}fuzzseedstest PROPERTIES FIXTURES_SETUP ${prefix}fuzzseeds)

    foreach(target IN LISTS KEMU_FUZZ_TARGETS)
        set(name ${prefix}fuzz${target}test)
        add_executable(${name}
                       ${KEMU_FUZZ_DIR}/${target}.cpp
                       ${KEMU_FUZZ_DIR}/replay.cpp
                       ${KEMU_FUZZ_DIR}/../common/wireformat.cpp)
        target_include_directories(${name} PRIVATE ${KEMU_FUZZ_DIR}/../common)
        target_link_libraries(${name} PRIVATE Qt6::Core)
        add_test(NAME ${name} COMMAND ${name} ${KEMU_FUZZ_DIR}/corpus/${target} ${seeds}/${target})
        set_tests_properties(${name} PROPERTIES FIXTURES_REQUIRED ${prefix}fuzzseeds)
    endforeach()
endfunction()
