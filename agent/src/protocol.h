/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "wireformat.h"

// The agent's names for the wire format it shares with KEMU.
namespace Protocol = KemuAgentProtocol;

using KemuAgentProtocol::decodeBody;
using KemuAgentProtocol::encodeFrame;
using KemuAgentProtocol::Frame;
using KemuAgentProtocol::FrameReader;
namespace Fields = KemuAgentProtocol::Fields;
