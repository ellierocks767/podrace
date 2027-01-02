// SPDX-License-Identifier: GPL-2.0-or-later
// Moments of a replay, kept in a file so that watching can go to any of them at once. One game adds them as
// it plays the replay through, usually unseen (PODRACE_PC_REPLAY_PREPARE), and others read along. Only this
// program writes that file, and nothing is ever taken from a replay for it.
#pragma once
#include "replay-graphics.h"
#include <windows.h>

enum { REPLAY_CACHE_EVERY = 120 };
// How many of the steps before one that is shown are drawn at most, for what shines in it.
enum { REPLAY_REFLECTED = 4 };
// A game that makes a video only goes to the moment that its part starts after. It adds nothing to the file, and plays
// from the start if there is none or it doesn't fit.
typedef enum { CACHE_WATCH, CACHE_PREPARE, CACHE_FILM } CacheUse;

// Each part of the run, in order, with the file for it or NULL. This game plays `part` as it starts, and can go
// on to another once that one's file has something in it.
BOOL replay_cache_add(const WCHAR *path, unsigned frames);
BOOL replay_cache_install(unsigned part, CacheUse use);
BOOL replay_cache_has(unsigned part);
BOOL replay_cache_waiting(unsigned part); // It may have soon, as this game has only just started.
BOOL replay_cache_part(unsigned part); // From here on, everything is about that one.
unsigned replay_cache_nearest_in(unsigned part, unsigned target); // Or its first one, before that.
// At each step where saving works. Adds the moment if it's this game's job and it's due, or `needed`. `hash`: of the
// game's state, or 0 if that isn't as recorded.
void replay_cache_step(unsigned frame, int flag, uint32_t hash, BOOL needed);
BOOL replay_cache_due(unsigned frame); // Whether it will, needed or not.
// What another game has added since. Cheap enough for each step.
void replay_cache_poll(void);
unsigned replay_cache_nearest(unsigned target); // The last kept frame up to this one, or 0.
unsigned replay_cache_last(void);
unsigned replay_cache_first(void);
uint32_t replay_cache_hash(unsigned frame); // The one that a moment was added with. 0 if there is no moment.
BOOL replay_cache_alone(void);              // Only this game adds any.
BOOL replay_cache_load(unsigned frame, int *flag);
BOOL replay_cache_whole(unsigned frame); // Nothing of it is damaged. Loading has no way back if something is.
// What was playing at the moment that was loaded last. Lasts until the next call.
BOOL replay_cache_sound(GraphicsContent *content);
// What the game froze at a step to show from then on, for a pause or a wipe. Lasts until the next call.
void replay_cache_freeze(unsigned step, const GraphicsContent *content);
BOOL replay_cache_frozen(unsigned step, GraphicsContent *content);
// A packed file has no picture of it. Then the game makes it again on the way to a place that shows it.
unsigned replay_cache_lacks(unsigned part, unsigned step); // The step that froze what has to be made for this one, or 0.
void replay_cache_made(unsigned step, const GraphicsContent *content); // NULL if that can't be.
BOOL replay_cache_starts(unsigned part, unsigned after, unsigned until); // A room, or something put right.
// The last step before `from` at which it did, if it may show that at any step from there to `until`. 0 if not.
unsigned replay_cache_shows(unsigned from, unsigned until);
// What replay_graphics_exposures() had at the first moment from this step on, or at the last one.
BOOL replay_cache_exposures(unsigned step, GraphicsContent *content);
void replay_cache_shiny(unsigned step, BOOL *before, BOOL *after); // Something was in view at the moments around it.
// Spends this long on getting ready to go elsewhere. FALSE once there is nothing more to do.
BOOL replay_cache_ahead(double ms);
void replay_cache_undone(void);                 // snapshot.c has gone back.
// What a moment has of the game that snapshot.c doesn't, for going back a few steps. Returns its size.
unsigned replay_cache_rest(BYTE *kept, BOOL put_back);
void replay_cache_device_reset(BOOL done);      // Around the game's reset of a lost device.
BOOL replay_cache_complete(void);
void replay_cache_finish(void);                 // The replay has been played to its end.
