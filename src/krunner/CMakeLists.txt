# SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
#
# SPDX-License-Identifier: GPL-3.0-or-later

# The KRunner plugin: finds KEMU's VMs by name and starts them with
# kemu --start.
kcoreaddons_add_plugin(krunner_kemu SOURCES kemurunner.cpp vmquery.cpp ../utils/vmstorepaths.cpp INSTALL_NAMESPACE "kf6/krunner")
target_include_directories(krunner_kemu PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_definitions(krunner_kemu PRIVATE KEMU_EXECUTABLE="${KDE_INSTALL_FULL_BINDIR}/kemu")
target_link_libraries(krunner_kemu PRIVATE KF6::Runner KF6::ConfigCore KF6::I18n KF6::KIOGui)
