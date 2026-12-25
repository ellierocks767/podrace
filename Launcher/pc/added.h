// SPDX-License-Identifier: GPL-2.0-or-later
// Mods that a player added from a file, which aren't part of Podrace.
#pragma once
#include "mods.h"

// The mod that the launcher unpacked to the folder `name` ("moon-gravity@0123456789abcdef") in
// PODRACE_PC_MOD_FILES. NULL if it can't run, with `why` saying what to tell the player.
const ModEntry *added_load(const char *name, char *why, size_t size);
