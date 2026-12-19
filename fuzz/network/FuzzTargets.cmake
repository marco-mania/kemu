# SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
#
# SPDX-License-Identifier: GPL-3.0-or-later

# The fuzz target of the virtual networks' services (docs/fuzzing.md), for
# fuzz/network/CMakeLists.txt and for KEMU's tests.

set(KEMU_NET_FUZZ_DIR ${CMAKE_CURRENT_LIST_DIR})
set(KEMU_NET_FUZZ_TARGETS netstack)
set(KEMU_NET_FUZZ_SOURCES
    ${KEMU_NET_FUZZ_DIR}/../../src/utils/dhcpserver.cpp
    ${KEMU_NET_FUZZ_DIR}/../../src/utils/dnsserver.cpp
    ${KEMU_NET_FUZZ_DIR}/../../src/utils/gatewayresponder.cpp
    ${KEMU_NET_FUZZ_DIR}/../../src/utils/virtualswitch.cpp)
set(KEMU_NET_FUZZ_INCLUDES
    ${KEMU_NET_FUZZ_DIR}
    ${KEMU_NET_FUZZ_DIR}/../../src
    ${KEMU_NET_FUZZ_DIR}/../../agent/fuzz
    ${KEMU_NET_FUZZ_DIR}/../../autotests)

# Like kemu_add_fuzz_corpus_tests(): one test per target that runs it on its
# corpus and on the seeds, without libFuzzer.
function(kemu_add_net_fuzz_corpus_tests)
    set(seeds ${CMAKE_CURRENT_BINARY_DIR}/fuzznetseeds)
    add_executable(fuzznetmakeseeds ${KEMU_NET_FUZZ_DIR}/makeseeds.cpp)
    target_include_directories(fuzznetmakeseeds PRIVATE ${KEMU_NET_FUZZ_INCLUDES})
    target_link_libraries(fuzznetmakeseeds PRIVATE Qt6::Core)
    add_test(NAME fuzznetseedstest COMMAND fuzznetmakeseeds ${seeds})
    set_tests_properties(fuzznetseedstest PROPERTIES FIXTURES_SETUP fuzznetseeds)

    foreach(target IN LISTS KEMU_NET_FUZZ_TARGETS)
        set(name fuzz${target}test)
        add_executable(${name} ${KEMU_NET_FUZZ_DIR}/${target}.cpp ${KEMU_NET_FUZZ_DIR}/../../agent/fuzz/replay.cpp ${KEMU_NET_FUZZ_SOURCES})
        target_include_directories(${name} PRIVATE ${KEMU_NET_FUZZ_INCLUDES} ${CMAKE_CURRENT_BINARY_DIR})
        target_link_libraries(${name} PRIVATE Qt6::Core Qt6::Network)
        ecm_qt_declare_logging_category(${name}
                                        HEADER "kemu_debug.h"
                                        IDENTIFIER "KEMU"
                                        CATEGORY_NAME "org.kde.kemu")
        # Git keeps no empty directory: the corpus comes with the first run.
        set(inputs ${seeds}/${target})
        if(EXISTS ${KEMU_NET_FUZZ_DIR}/corpus/${target})
            list(PREPEND inputs ${KEMU_NET_FUZZ_DIR}/corpus/${target})
        endif()
        add_test(NAME ${name} COMMAND ${name} ${inputs})
        set_tests_properties(${name} PROPERTIES FIXTURES_REQUIRED fuzznetseeds)
    endforeach()
endfunction()
