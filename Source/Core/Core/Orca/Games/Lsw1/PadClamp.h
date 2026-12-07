// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "Core/Orca/Session/Session.h"

// LEGO Star Wars: The Video Game (GameCube NTSC-U, GL5E4F) reads its pads with the SDK's PADRead
// and then PADClamp on the same buffer (fn_800340E0: bl PADRead at 0x800341B0, bl PADClamp at
// 0x800341B8, both on gInputState 0x802292C0), and only ever reads the clamped values. PADClamp
// zeroes each stick axis within 15 of centre and each trigger at 30 or under, and pulls the sticks
// in to an octagon. So many raw pads are one pad to the game: a resting stick wobbling by 1, a
// trigger brushed, a stick pushed past its rim.
//
// A link's prediction repeats the partner's last pad, and any byte that changes is a rollback.
// Sending one fixed pad for each clamped result drops the rollbacks the game could never see
// (36-58% of them in recorded play) and changes nothing the game plays on: the clamp gives the
// same values for the pad sent as for the pad read. The SDK's raw SI buffer still holds the sent
// bytes, and the clamp's path can take a few cycles less, so RAM is not bit for bit what the raw
// pad would have made; both machines run the pad sent, so they agree. The sessions keep the SDK's
// default origin (Dolphin reports a centred stick and zero triggers, and SI_DeviceGCController
// ignores the X+Y+Start recalibration in a session), so a wire byte is exactly what PADRead hands
// PADClamp.
namespace Orca::Lsw1
{
// The pad that clamps to what `pad` clamps to, with every value the clamp ignores at its fixed
// representative: an axis or trigger the clamp zeroes is 0, any other is its clamped value plus
// the dead zone. Buttons, the synced reset bit and an unplugged pad are unchanged.
Orca::Net::Pad CanonicalPad(const Orca::Net::Pad& pad);

// The SDK's PADClamp of one stick (min = dead zone, max = rim, xy = the octagon's corner) and one
// trigger, as LSW1 links it (src/dolphin/pad/Padclamp.c in the decomp). For tests.
void ClampStick(s8* x, s8* y, s8 max, s8 xy, s8 min);
u8 ClampTrigger(u8 trigger);

// PADClamp's region in LSW1's SDK.
inline constexpr s8 STICK_MIN = 15;
inline constexpr s8 STICK_MAX = 72;
inline constexpr s8 STICK_XY = 40;
inline constexpr s8 SUBSTICK_MIN = 15;
inline constexpr s8 SUBSTICK_MAX = 59;
inline constexpr s8 SUBSTICK_XY = 31;
inline constexpr u8 TRIGGER_MIN = 30;
inline constexpr u8 TRIGGER_MAX = 180;
}  // namespace Orca::Lsw1
