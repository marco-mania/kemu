# SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
#
# SPDX-License-Identifier: GPL-3.0-or-later

include(ECMAddTests)

ecm_add_test(ovfparsertest.cpp ${CMAKE_SOURCE_DIR}/src/utils/ovfparser.cpp
             TEST_NAME ovfparsertest
             LINK_LIBRARIES Qt6::Core Qt6::Test)
target_include_directories(ovfparsertest PRIVATE ${CMAKE_SOURCE_DIR}/src)

# Free text written into OVF descriptors.
ecm_add_test(xmltexttest.cpp
             TEST_NAME xmltexttest
             LINK_LIBRARIES Qt6::Core Qt6::Test)
target_include_directories(xmltexttest PRIVATE ${CMAKE_SOURCE_DIR}/src)

ecm_add_test(templatestoretest.cpp ${CMAKE_SOURCE_DIR}/src/utils/templatestore.cpp
             TEST_NAME templatestoretest
             LINK_LIBRARIES Qt6::Core Qt6::Test KF6::I18n)
target_include_directories(templatestoretest PRIVATE ${CMAKE_SOURCE_DIR}/src)

ecm_add_test(templatepackagetest.cpp ${CMAKE_SOURCE_DIR}/src/utils/templatepackage.cpp ${CMAKE_SOURCE_DIR}/src/utils/templatestore.cpp
             TEST_NAME templatepackagetest
             LINK_LIBRARIES Qt6::Core Qt6::Test KF6::I18n LibArchive::LibArchive)
target_include_directories(templatepackagetest PRIVATE ${CMAKE_SOURCE_DIR}/src)

ecm_add_test(linkedclonestest.cpp ${CMAKE_SOURCE_DIR}/src/utils/linkedclones.cpp
             TEST_NAME linkedclonestest
             LINK_LIBRARIES Qt6::Core Qt6::Test)
target_include_directories(linkedclonestest PRIVATE ${CMAKE_SOURCE_DIR}/src)

ecm_add_test(diskimagechecktest.cpp ${CMAKE_SOURCE_DIR}/src/utils/diskimagecheck.cpp
             TEST_NAME diskimagechecktest
             LINK_LIBRARIES Qt6::Core Qt6::Test KF6::I18n KF6::CoreAddons)
target_include_directories(diskimagechecktest PRIVATE ${CMAKE_SOURCE_DIR}/src)

ecm_add_test(diskencryptiontest.cpp ${CMAKE_SOURCE_DIR}/src/utils/diskencryption.cpp
             TEST_NAME diskencryptiontest
             LINK_LIBRARIES Qt6::Core Qt6::Test)
target_include_directories(diskencryptiontest PRIVATE ${CMAKE_SOURCE_DIR}/src)

ecm_add_test(tpmstatetest.cpp ${CMAKE_SOURCE_DIR}/src/utils/tpmstate.cpp ${CMAKE_SOURCE_DIR}/src/utils/diskencryption.cpp
             TEST_NAME tpmstatetest
             LINK_LIBRARIES Qt6::Core Qt6::Test)
target_include_directories(tpmstatetest PRIVATE ${CMAKE_SOURCE_DIR}/src)

ecm_add_test(multiheadmousemappingtest.cpp
             ${CMAKE_SOURCE_DIR}/src/dbusdisplay/multiheadmousemapping.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/kemuagentprotocol.cpp
             ${CMAKE_SOURCE_DIR}/agent/common/wireformat.cpp
             TEST_NAME multiheadmousemappingtest
             LINK_LIBRARIES Qt6::Core Qt6::Test)
target_include_directories(multiheadmousemappingtest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/agent/common)

ecm_add_test(displayconsolestest.cpp
             ${CMAKE_SOURCE_DIR}/src/dbusdisplay/displayconsoles.cpp
             ${CMAKE_SOURCE_DIR}/src/dbusdisplay/controlconnection.cpp
             ${CMAKE_SOURCE_DIR}/src/dbusdisplay/glibeventbridge.cpp
             TEST_NAME displayconsolestest
             LINK_LIBRARIES Qt6::Core Qt6::Test PkgConfig::GIO)
target_include_directories(displayconsolestest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR})
ecm_qt_declare_logging_category(displayconsolestest
                                HEADER "kemu_dbusdisplay_debug.h"
                                IDENTIFIER "KEMU_DBUSDISPLAY"
                                CATEGORY_NAME "org.kde.kemu.dbusdisplay")

# Viewer window and guest display of the same size; needs no display.
ecm_add_test(sizematchertest.cpp
             ${CMAKE_SOURCE_DIR}/src/dbusdisplay/sizematcher.cpp
             TEST_NAME sizematchertest
             LINK_LIBRARIES Qt6::Core Qt6::Test)
target_include_directories(sizematchertest PRIVATE ${CMAKE_SOURCE_DIR}/src)

# D-Bus display protocol tests use a local peer connection and no QEMU process.
ecm_add_test(dbusdisplaytest.cpp
             ${CMAKE_SOURCE_DIR}/src/dbusdisplay/listener.cpp
             ${CMAKE_SOURCE_DIR}/src/dbusdisplay/glibeventbridge.cpp
             TEST_NAME dbusdisplaytest
             LINK_LIBRARIES Qt6::Core Qt6::Gui Qt6::Test PkgConfig::GIO)
target_include_directories(dbusdisplaytest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR})
ecm_qt_declare_logging_category(dbusdisplaytest
                                HEADER "kemu_dbusdisplay_debug.h"
                                IDENTIFIER "KEMU_DBUSDISPLAY"
                                CATEGORY_NAME "org.kde.kemu.dbusdisplay")

ecm_add_test(glibeventbridgetest.cpp
             ${CMAKE_SOURCE_DIR}/src/dbusdisplay/glibeventbridge.cpp
             TEST_NAME glibeventbridgetest
             LINK_LIBRARIES Qt6::Core Qt6::Test PkgConfig::GIO)
target_include_directories(glibeventbridgetest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR})
ecm_qt_declare_logging_category(glibeventbridgetest
                                HEADER "kemu_dbusdisplay_debug.h"
                                IDENTIFIER "KEMU_DBUSDISPLAY"
                                CATEGORY_NAME "org.kde.kemu.dbusdisplay")

# DISPLAY_LAYOUT and GRAPHICS_INFO as KEMU reads them.
ecm_add_test(kemuagentprotocoltest.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/kemuagentprotocol.cpp
             ${CMAKE_SOURCE_DIR}/agent/common/wireformat.cpp
             TEST_NAME kemuagentprotocoltest
             LINK_LIBRARIES Qt6::Core Qt6::Test)
target_include_directories(kemuagentprotocoltest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/agent/common)

# What the viewer makes of the guest's graphics report.
ecm_add_test(graphicsstatustest.cpp
             ${CMAKE_SOURCE_DIR}/src/dbusdisplay/graphicsstatus.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/kemuagentprotocol.cpp
             ${CMAKE_SOURCE_DIR}/agent/common/wireformat.cpp
             TEST_NAME graphicsstatustest
             LINK_LIBRARIES Qt6::Core Qt6::Test)
target_include_directories(graphicsstatustest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/agent/common)

# Host end of the agent channel against a scripted agent on a socketpair.
ecm_add_test(kemuagentclienttest.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/kemuagentclient.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/kemuagentprotocol.cpp
             ${CMAKE_SOURCE_DIR}/agent/common/wireformat.cpp
             TEST_NAME kemuagentclienttest
             LINK_LIBRARIES Qt6::Core Qt6::Network Qt6::Test)
target_include_directories(kemuagentclienttest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/agent/common ${CMAKE_CURRENT_BINARY_DIR})
ecm_qt_declare_logging_category(kemuagentclienttest
                                HEADER "kemu_debug.h"
                                IDENTIFIER "KEMU"
                                CATEGORY_NAME "org.kde.kemu")

# Host end of the qemu-guest-agent channel against a scripted agent.
ecm_add_test(guestagentclienttest.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/guestagentclient.cpp
             TEST_NAME guestagentclienttest
             LINK_LIBRARIES Qt6::Core Qt6::Network Qt6::Test KF6::I18n)
target_include_directories(guestagentclienttest PRIVATE ${CMAKE_SOURCE_DIR}/src)

# Framing, CBOR bodies and field access of the agent protocol. The test is
# kemu-agent's, as is the code.
ecm_add_test(${CMAKE_SOURCE_DIR}/agent/autotests/agentwireformattest.cpp
             ${CMAKE_SOURCE_DIR}/agent/common/wireformat.cpp
             TEST_NAME wireformattest
             LINK_LIBRARIES Qt6::Core Qt6::Test)
target_include_directories(wireformattest PRIVATE ${CMAKE_SOURCE_DIR}/agent/common)

# The fuzzers' corpora and seeds of the wire format, run once as regression
# tests without libFuzzer (docs/fuzzing.md).
include(${CMAKE_SOURCE_DIR}/agent/fuzz/FuzzTargets.cmake)
kemu_add_fuzz_corpus_tests("")

# The same for the services of the virtual networks.
include(${CMAKE_SOURCE_DIR}/fuzz/network/FuzzTargets.cmake)
kemu_add_net_fuzz_corpus_tests()

# And for the OVF parser.
include(${CMAKE_SOURCE_DIR}/fuzz/ovf/FuzzTargets.cmake)
kemu_add_ovf_fuzz_corpus_tests()

# Files on the clipboard: listing, reads, receiver and staging. The test is
# kemu-agent's, as is the code.
ecm_add_test(${CMAKE_SOURCE_DIR}/agent/autotests/agentclipboardfilestest.cpp
             ${CMAKE_SOURCE_DIR}/agent/common/clipboardfiles.cpp
             TEST_NAME clipboardfilestest
             LINK_LIBRARIES Qt6::Core Qt6::Test)
target_include_directories(clipboardfilestest PRIVATE ${CMAKE_SOURCE_DIR}/agent/common)

# Which clipboard types cross the port. The test is kemu-agent's, as is the
# code.
ecm_add_test(${CMAKE_SOURCE_DIR}/agent/autotests/agentmimerulestest.cpp
             ${CMAKE_SOURCE_DIR}/agent/common/mimerules.cpp
             TEST_NAME mimerulestest
             LINK_LIBRARIES Qt6::Core Qt6::Test)
target_include_directories(mimerulestest PRIVATE ${CMAKE_SOURCE_DIR}/agent/common)

# Clipboard sharing through kemu-agent, against a scripted agent.
ecm_add_test(clipboardtest.cpp
             ${CMAKE_SOURCE_DIR}/src/dbusdisplay/clipboard.cpp
             ${CMAKE_SOURCE_DIR}/agent/common/clipboardfiles.cpp
             ${CMAKE_SOURCE_DIR}/agent/common/mimerules.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/kemuagentclient.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/kemuagentprotocol.cpp
             ${CMAKE_SOURCE_DIR}/agent/common/wireformat.cpp
             TEST_NAME clipboardtest
             LINK_LIBRARIES Qt6::Core Qt6::Gui Qt6::Network Qt6::Test)
target_include_directories(clipboardtest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/agent/common ${CMAKE_CURRENT_BINARY_DIR})
ecm_qt_declare_logging_category(clipboardtest
                                HEADER "kemu_dbusdisplay_debug.h"
                                IDENTIFIER "KEMU_DBUSDISPLAY"
                                CATEGORY_NAME "org.kde.kemu.dbusdisplay")
ecm_qt_declare_logging_category(clipboardtest
                                HEADER "kemu_debug.h"
                                IDENTIFIER "KEMU"
                                CATEGORY_NAME "org.kde.kemu")

# Losing QEMU reaches the GUI thread, and nothing after the listener is gone.
ecm_add_test(audiolistenertest.cpp
             ${CMAKE_SOURCE_DIR}/src/dbusdisplay/audiolistener.cpp
             ${CMAKE_SOURCE_DIR}/src/dbusdisplay/audioinlistener.cpp
             ${CMAKE_SOURCE_DIR}/src/dbusdisplay/audiojitterbuffer.cpp
             ${CMAKE_SOURCE_DIR}/src/dbusdisplay/glibeventbridge.cpp
             TEST_NAME audiolistenertest
             LINK_LIBRARIES Qt6::Multimedia Qt6::Test PkgConfig::GIO)
target_include_directories(audiolistenertest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR})
ecm_qt_declare_logging_category(audiolistenertest
                                HEADER "kemu_dbusdisplay_debug.h"
                                IDENTIFIER "KEMU_DBUSDISPLAY"
                                CATEGORY_NAME "org.kde.kemu.dbusdisplay")

ecm_add_test(controlconnectiontest.cpp
             ${CMAKE_SOURCE_DIR}/src/dbusdisplay/controlconnection.cpp
             ${CMAKE_SOURCE_DIR}/src/dbusdisplay/glibeventbridge.cpp
             TEST_NAME controlconnectiontest
             LINK_LIBRARIES Qt6::Core Qt6::Test PkgConfig::GIO)
target_include_directories(controlconnectiontest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR})
ecm_qt_declare_logging_category(controlconnectiontest
                                HEADER "kemu_dbusdisplay_debug.h"
                                IDENTIFIER "KEMU_DBUSDISPLAY"
                                CATEGORY_NAME "org.kde.kemu.dbusdisplay")

# VMConfig and what it needs.
set(KEMU_VMCONFIG_SOURCES
    ${CMAKE_SOURCE_DIR}/src/utils/vmconfig.cpp
    ${CMAKE_SOURCE_DIR}/src/utils/utils.cpp
    ${CMAKE_SOURCE_DIR}/src/utils/uefifirmware.cpp
    ${CMAKE_SOURCE_DIR}/src/utils/externaltools.cpp
    ${CMAKE_SOURCE_DIR}/src/utils/qemucapabilities.cpp
    ${CMAKE_SOURCE_DIR}/src/utils/sandboxcapabilities.cpp
    ${CMAKE_SOURCE_DIR}/src/utils/sessionguard.cpp
    ${CMAKE_SOURCE_DIR}/src/utils/diskencryption.cpp
    ${CMAKE_SOURCE_DIR}/src/utils/tpmstate.cpp
    ${CMAKE_SOURCE_DIR}/src/utils/3rdparty/crypt_sha512.c)

ecm_add_test(qemucommandbuildertest.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/qemucommandbuilder.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/discardoverlays.cpp
             ${KEMU_VMCONFIG_SOURCES}
             TEST_NAME qemucommandbuildertest
             LINK_LIBRARIES Qt6::Core Qt6::Gui Qt6::Widgets Qt6::DBus Qt6::Test
                            KF6::CoreAddons KF6::I18n KF6::ConfigCore)
target_include_directories(qemucommandbuildertest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR})
ecm_qt_declare_logging_category(qemucommandbuildertest
                                HEADER "kemu_debug.h"
                                IDENTIFIER "KEMU"
                                CATEGORY_NAME "org.kde.kemu")

# The files of a VM's configuration, also when they cannot be written.
ecm_add_test(vmconfigfilestest.cpp
             ${KEMU_VMCONFIG_SOURCES}
             TEST_NAME vmconfigfilestest
             LINK_LIBRARIES Qt6::Core Qt6::Gui Qt6::Widgets Qt6::DBus Qt6::Test
                            KF6::CoreAddons KF6::I18n KF6::ConfigCore)
target_include_directories(vmconfigfilestest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR})
ecm_qt_declare_logging_category(vmconfigfilestest
                                HEADER "kemu_debug.h"
                                IDENTIFIER "KEMU"
                                CATEGORY_NAME "org.kde.kemu")

# VM names and entry paths taken from imported archives.
ecm_add_test(archivepathstest.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/archivepaths.cpp
             ${KEMU_VMCONFIG_SOURCES}
             TEST_NAME archivepathstest
             LINK_LIBRARIES Qt6::Core Qt6::Gui Qt6::Widgets Qt6::DBus Qt6::Test
                            KF6::CoreAddons KF6::I18n KF6::ConfigCore)
target_include_directories(archivepathstest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR})
ecm_qt_declare_logging_category(archivepathstest
                                HEADER "kemu_debug.h"
                                IDENTIFIER "KEMU"
                                CATEGORY_NAME "org.kde.kemu")

# Clones get a folder of their own and remove nothing else.
ecm_add_test(clonejobtest.cpp
             ${CMAKE_SOURCE_DIR}/src/jobs/clonejob.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/qemuimgprocess.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/linkedclones.cpp
             ${KEMU_VMCONFIG_SOURCES}
             TEST_NAME clonejobtest
             LINK_LIBRARIES Qt6::Core Qt6::Gui Qt6::Widgets Qt6::DBus Qt6::Test
                            KF6::CoreAddons KF6::I18n KF6::ConfigCore)
target_include_directories(clonejobtest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR})
ecm_qt_declare_logging_category(clonejobtest
                                HEADER "kemu_debug.h"
                                IDENTIFIER "KEMU"
                                CATEGORY_NAME "org.kde.kemu")

# Which directories may be removed as a whole.
ecm_add_test(vmstorepathstest.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/vmstorepaths.cpp
             TEST_NAME vmstorepathstest
             LINK_LIBRARIES Qt6::Core Qt6::Test)
target_include_directories(vmstorepathstest PRIVATE ${CMAKE_SOURCE_DIR}/src)

# Overlays and copies for runs that discard their changes.
ecm_add_test(discardoverlaystest.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/discardoverlays.cpp
             TEST_NAME discardoverlaystest
             LINK_LIBRARIES Qt6::Core Qt6::Test KF6::I18n)
target_include_directories(discardoverlaystest PRIVATE ${CMAKE_SOURCE_DIR}/src)

# What the KRunner plugin finds; needs no KRunner.
ecm_add_test(vmquerytest.cpp
             ${CMAKE_SOURCE_DIR}/src/krunner/vmquery.cpp
             TEST_NAME vmquerytest
             LINK_LIBRARIES Qt6::Core Qt6::Test KF6::I18n)
target_include_directories(vmquerytest PRIVATE ${CMAKE_SOURCE_DIR}/src/krunner)

ecm_add_test(framecapturetest.cpp
             ${CMAKE_SOURCE_DIR}/src/dbusdisplay/framecapture.cpp
             TEST_NAME framecapturetest
             LINK_LIBRARIES Qt6::Gui Qt6::OpenGL Qt6::Test)
target_include_directories(framecapturetest PRIVATE ${CMAKE_SOURCE_DIR}/src)

# The GPU the viewer draws with; asks the EGL devices of this machine.
ecm_add_test(rendernodetest.cpp
             ${CMAKE_SOURCE_DIR}/src/dbusdisplay/rendernode.cpp
             TEST_NAME rendernodetest
             LINK_LIBRARIES Qt6::Gui Qt6::Test PkgConfig::EGL)
target_include_directories(rendernodetest PRIVATE ${CMAKE_SOURCE_DIR}/src)

ecm_add_test(screenshottest.cpp
             ${CMAKE_SOURCE_DIR}/src/dbusdisplay/screenshot.cpp
             TEST_NAME screenshottest
             LINK_LIBRARIES Qt6::Widgets Qt6::Test KF6::I18n)
target_include_directories(screenshottest PRIVATE ${CMAKE_SOURCE_DIR}/src)

# KEMU quitting while a dialog is open.
ecm_add_test(modaldialogtest.cpp
             TEST_NAME modaldialogtest
             LINK_LIBRARIES Qt6::Widgets Qt6::Test)
target_include_directories(modaldialogtest PRIVATE ${CMAKE_SOURCE_DIR}/src)

# Telling a main window the user opened from one that started minimized.
ecm_add_test(windowopenedtest.cpp
             TEST_NAME windowopenedtest
             LINK_LIBRARIES Qt6::Widgets Qt6::GuiPrivate Qt6::Test)
target_include_directories(windowopenedtest PRIVATE ${CMAKE_SOURCE_DIR}/src)

# The messages of KEMU's dialogs while a dialog is resized.
ecm_add_test(inlinemessagetest.cpp
             ${CMAKE_SOURCE_DIR}/src/widgets/inlinemessage.cpp
             TEST_NAME inlinemessagetest
             LINK_LIBRARIES Qt6::Widgets Qt6::Test KF6::WidgetsAddons)
target_include_directories(inlinemessagetest PRIVATE ${CMAKE_SOURCE_DIR}/src)

# What the settings of a virtual network accept, and when they complain.
ecm_add_test(networkdialogtest.cpp
             ${CMAKE_SOURCE_DIR}/src/dialogs/networkdialog.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/uefifirmware.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/utils.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/virtualnetwork.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/3rdparty/crypt_sha512.c
             ${CMAKE_SOURCE_DIR}/src/widgets/contextualhelp.cpp
             ${CMAKE_SOURCE_DIR}/src/widgets/inlinemessage.cpp
             TEST_NAME networkdialogtest
             LINK_LIBRARIES Qt6::Widgets Qt6::Network Qt6::Test KF6::ColorScheme KF6::ConfigCore KF6::CoreAddons KF6::I18n KF6::WidgetsAddons)
target_include_directories(networkdialogtest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR})
ecm_qt_declare_logging_category(networkdialogtest
                                HEADER "kemu_debug.h"
                                IDENTIFIER "KEMU"
                                CATEGORY_NAME "org.kde.kemu")

# VM start orchestration and process exit decisions, without launching QEMU.
ecm_add_test(startupchaintest.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/startupchain.cpp
             TEST_NAME startupchaintest
             LINK_LIBRARIES Qt6::Core Qt6::Test)
target_include_directories(startupchaintest PRIVATE ${CMAKE_SOURCE_DIR}/src)

ecm_add_test(vmexitoutcometest.cpp
             TEST_NAME vmexitoutcometest
             LINK_LIBRARIES Qt6::Core Qt6::Gui Qt6::Network Qt6::Test KF6::CoreAddons KF6::I18n)
target_include_directories(vmexitoutcometest PRIVATE ${CMAKE_SOURCE_DIR}/src)

# Stand-in helpers exercise the real KProcess/socket-readiness lifecycle.
ecm_add_test(asynchelperprocesstest.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/asynchelperprocess.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/utils.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/uefifirmware.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/diskencryption.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/3rdparty/crypt_sha512.c
             TEST_NAME asynchelperprocesstest
             LINK_LIBRARIES Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Test KF6::CoreAddons KF6::I18n KF6::ConfigCore)
target_include_directories(asynchelperprocesstest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR})
ecm_qt_declare_logging_category(asynchelperprocesstest
                                HEADER "kemu_debug.h"
                                IDENTIFIER "KEMU"
                                CATEGORY_NAME "org.kde.kemu")

# In-memory Ethernet framing, MAC binding, and isolation between networks.
ecm_add_test(virtualswitchtest.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/virtualswitch.cpp
             TEST_NAME virtualswitchtest
             LINK_LIBRARIES Qt6::Core Qt6::Network Qt6::Test)
target_include_directories(virtualswitchtest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR})
ecm_qt_declare_logging_category(virtualswitchtest
                                HEADER "kemu_debug.h"
                                IDENTIFIER "KEMU"
                                CATEGORY_NAME "org.kde.kemu")

# The frames the services of virtual networks receive and send.
ecm_add_test(ipv4framestest.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/ipv4frames.cpp
             TEST_NAME ipv4framestest
             LINK_LIBRARIES Qt6::Core Qt6::Test)
target_include_directories(ipv4framestest PRIVATE ${CMAKE_SOURCE_DIR}/src)

# The gateway of virtual networks without NAT: ARP and ping.
ecm_add_test(gatewayrespondertest.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/gatewayresponder.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/ipv4frames.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/virtualswitch.cpp
             TEST_NAME gatewayrespondertest
             LINK_LIBRARIES Qt6::Core Qt6::Network Qt6::Test)
target_include_directories(gatewayrespondertest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR})
ecm_qt_declare_logging_category(gatewayrespondertest
                                HEADER "kemu_debug.h"
                                IDENTIFIER "KEMU"
                                CATEGORY_NAME "org.kde.kemu")

# The DHCP and DNS servers of virtual networks, fed with frames as a guest sends them.
ecm_add_test(dhcpservertest.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/dhcpserver.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/ipv4frames.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/virtualswitch.cpp
             TEST_NAME dhcpservertest
             LINK_LIBRARIES Qt6::Core Qt6::Network Qt6::Test)
target_include_directories(dhcpservertest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR})
ecm_qt_declare_logging_category(dhcpservertest
                                HEADER "kemu_debug.h"
                                IDENTIFIER "KEMU"
                                CATEGORY_NAME "org.kde.kemu")

ecm_add_test(dnsservertest.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/dnsserver.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/dhcpserver.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/ipv4frames.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/virtualswitch.cpp
             TEST_NAME dnsservertest
             LINK_LIBRARIES Qt6::Core Qt6::Network Qt6::Test)
target_include_directories(dnsservertest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR})
ecm_qt_declare_logging_category(dnsservertest
                                HEADER "kemu_debug.h"
                                IDENTIFIER "KEMU"
                                CATEGORY_NAME "org.kde.kemu")

# User-mode networking with ports of the host that are free or taken.
ecm_add_test(usermodenetworktest.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/networkthread.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/slirpuplink.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/usermodenetwork.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/virtualswitch.cpp
             TEST_NAME usermodenetworktest
             LINK_LIBRARIES Qt6::Widgets Qt6::Network Qt6::Test KF6::ConfigCore KF6::CoreAddons KF6::I18n PkgConfig::SLIRP)
target_include_directories(usermodenetworktest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR})
ecm_qt_declare_logging_category(usermodenetworktest
                                HEADER "kemu_debug.h"
                                IDENTIFIER "KEMU"
                                CATEGORY_NAME "org.kde.kemu")

# A VM's UEFI variable store against its Secure Boot setting, and resetting it.
ecm_add_test(ovmfvarstest.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/utils.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/uefifirmware.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/diskencryption.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/3rdparty/crypt_sha512.c
             TEST_NAME ovmfvarstest
             LINK_LIBRARIES Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test KF6::CoreAddons KF6::I18n KF6::ConfigCore)
target_include_directories(ovmfvarstest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR})
ecm_qt_declare_logging_category(ovmfvarstest
                                HEADER "kemu_debug.h"
                                IDENTIFIER "KEMU"
                                CATEGORY_NAME "org.kde.kemu")

# QEMU firmware descriptors and the file names distributions use for OVMF.
ecm_add_test(uefifirmwaretest.cpp ${CMAKE_SOURCE_DIR}/src/utils/uefifirmware.cpp
             TEST_NAME uefifirmwaretest
             LINK_LIBRARIES Qt6::Core Qt6::Test)
target_include_directories(uefifirmwaretest PRIVATE ${CMAKE_SOURCE_DIR}/src)

# The in-process ISO writer, read back with libisofs.
ecm_add_test(isoimagebuildertest.cpp ${CMAKE_SOURCE_DIR}/src/utils/isoimagebuilder.cpp
             TEST_NAME isoimagebuildertest
             LINK_LIBRARIES Qt6::Core Qt6::Test KF6::I18n PkgConfig::ISOFS)
target_include_directories(isoimagebuildertest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR})
ecm_qt_declare_logging_category(isoimagebuildertest
                                HEADER "kemu_debug.h"
                                IDENTIFIER "KEMU"
                                CATEGORY_NAME "org.kde.kemu")

# The kemu-agent medium: bundles in directories and tarballs, the image, and
# the medium's install.sh (run with sh).
ecm_add_test(guestagentmediumtest.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/guestagentmedium.cpp
             ${CMAKE_SOURCE_DIR}/src/utils/isoimagebuilder.cpp
             TEST_NAME guestagentmediumtest
             LINK_LIBRARIES Qt6::Core Qt6::Test KF6::I18n PkgConfig::ISOFS LibArchive::LibArchive)
target_include_directories(guestagentmediumtest PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR})
ecm_qt_declare_logging_category(guestagentmediumtest
                                HEADER "kemu_debug.h"
                                IDENTIFIER "KEMU"
                                CATEGORY_NAME "org.kde.kemu")
