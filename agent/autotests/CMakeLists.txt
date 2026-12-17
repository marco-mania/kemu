# SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
#
# SPDX-License-Identifier: GPL-3.0-or-later

include(ECMAddTests)

# The names are prefixed because KEMU's own tests live in the same build tree
# with BUILD_TESTING (clipboardfilestest, mimerulestest and wireformattest
# exist on both sides).

ecm_add_tests(
    agentclipboardchoicetest.cpp
    agentclipboardfilestest.cpp
    agentgraphicstest.cpp
    agentsessiontest.cpp
    agentclipboardsynctest.cpp
    agentlayouttest.cpp
    agentmimerulestest.cpp
    agentportconnectiontest.cpp
    agentwireformattest.cpp
    LINK_LIBRARIES kemuagent_core Qt6::Test)

# The fuzzers' corpora and seeds of the wire format, run once as regression
# tests without libFuzzer (docs/fuzzing.md).
include(${CMAKE_CURRENT_SOURCE_DIR}/../fuzz/FuzzTargets.cmake)
kemu_add_fuzz_corpus_tests(agent)
