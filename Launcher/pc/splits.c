// SPDX-License-Identifier: GPL-2.0-or-later
#include "splits.h"
#include "replay-format.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int32_t first, last;
    const char *short_name;
} ChapterRange;

static const ChapterRange chapters[] = {
    {0, 6, "Negotiations"},      {7, 13, "Invasion"},     {14, 22, "Escape"},
    {23, 32, "Podrace"},         {33, 43, "Theed"},       {44, 50, "Darth Maul"},
    {52, 61, "Kamino"},          {62, 71, "Factory"},     {72, 75, "Jedi Battle"},
    {76, 78, "Gunship"},         {79, 83, "Dooku"},       {86, 87, "Coruscant"},
    {88, 97, "Chancellor"},      {98, 99, "Grievous"},    {100, 104, "Kashyyyk"},
    {105, 110, "Ruin"},          {111, 115, "Vader"},     {119, 122, "Bonus"},
};

static const ChapterRange *chapter_of(int32_t level) {
    for (size_t i = 0; i < sizeof(chapters) / sizeof(chapters[0]); ++i) {
        if (level >= chapters[i].first && level <= chapters[i].last)
            return &chapters[i];
    }
    return NULL;
}

static void default_room_name(int32_t level, char out[64]) {
    const ChapterRange *c = chapter_of(level);
    if (c) {
        if (c->first == 23)
            snprintf(out, 64, "Podrace \xc2\xb7 Lap 1");
        else
            snprintf(out, 64, "%s \xc2\xb7 Room 1", c->short_name);
        return;
    }
    if (level == 123)
        snprintf(out, 64, "Dexter's Diner");
    else if (level == 124)
        snprintf(out, 64, "Title");
    else if (level == 125)
        snprintf(out, 64, "Credits");
    else
        snprintf(out, 64, "Level %d", (int)level);
}

static int starts_with(const char *s, const char *prefix) {
    size_t n = strlen(prefix);
    return strncmp(s, prefix, n) == 0;
}

static void push_record(SplitTracker *t, uint32_t start, uint32_t end, int32_t level, uint8_t kind,
                        uint8_t flags, const char *name) {
    if (t->count == t->cap) {
        uint32_t next = t->cap ? t->cap * 2 : 64;
        SplitRecord *mem = realloc(t->records, next * sizeof(*mem));
        if (!mem)
            return;
        t->records = mem;
        t->cap = next;
    }
    SplitRecord *r = &t->records[t->count++];
    memset(r, 0, sizeof(*r));
    r->start_frame = start;
    r->end_frame = end;
    r->level = level;
    r->kind = kind;
    r->flags = flags;
    if (name)
        snprintf(r->name, sizeof(r->name), "%s", name);
}

static void close_active(SplitTracker *t, uint32_t frame, uint8_t kind) {
    if (t->active && frame > t->active_start && t->active_name[0]) {
        push_record(t, t->active_start, frame, t->active_level, kind, t->active_flags,
                    t->active_name);
    }
    t->active = 0;
    t->active_name[0] = '\0';
}

static void start_room(SplitTracker *t, uint32_t frame, int32_t level, uint8_t flags,
                       const char *name) {
    t->active = 1;
    t->active_start = frame;
    t->active_level = level;
    t->active_flags = flags;
    snprintf(t->active_name, sizeof(t->active_name), "%s", name ? name : "");
}

void splits_init(SplitTracker *t) { memset(t, 0, sizeof(*t)); }

void splits_free(SplitTracker *t) {
    free(t->records);
    memset(t, 0, sizeof(*t));
}

void splits_step(SplitTracker *t, uint32_t frame, const SplitSample *cur) {
    if (!t->has_prev) {
        t->prev = *cur;
        t->has_prev = 1;
        if (cur->level >= 0 && cur->level < 123) {
            char name[64];
            default_room_name(cur->level, name);
            start_room(t, frame, cur->level, 0, name);
        }
        return;
    }

    SplitSample old = t->prev;
    t->prev = *cur;

    // Reset chapter-scoped latches on chapter exit (matching lsw1-pc/src/logic.rs).
    if (!starts_with(cur->levelpath, "levels\\episode_iii\\chapter_06\\"))
        t->ruin_inside_split = 0;
    if (!starts_with(cur->levelpath, "levels\\episode_i\\chapter_07\\"))
        t->maul_room3_split = 0;
    if (!starts_with(cur->levelpath, "levels\\episode_i\\chapter_04\\"))
        t->podrace_laps = 0;
    if (!starts_with(cur->levelpath, "levels\\episode_iii\\chapter_02\\"))
        memset(t->chan_splits, 0, sizeof(t->chan_splits));

    if (!strcmp(old.door, "door_3") && strcmp(cur->door, old.door))
        t->maul_ww_door_leeway = 30;
    else if (t->maul_ww_door_leeway > 0)
        --t->maul_ww_door_leeway;

    if (!strcmp(cur->levelpath, "levels\\episode_i\\chapter_07\\Maul_E") &&
        strcmp(old.levelpath, "levels\\episode_i\\chapter_07\\Maul_E"))
        t->maul_ww_path_leeway = 30;
    else if (t->maul_ww_path_leeway > 0)
        --t->maul_ww_path_leeway;

    // Exact New Game press (A on New Game on Title screen).
    if (cur->start > old.start && cur->title == 1 && cur->currscene == 124) {
        t->saw_new_game = 1;
        t->run_ended = 0;
        t->neg_hangar_split = 0;
        t->theed_bd_split = 0;
        t->theed_de_split = 0;
        t->kamino_10out_split = 0;
        t->factory_8out_split = 0;
        t->kashyyyk_forest_split = 0;
        push_record(t, frame, 0, 124, ROOM_KIND_NEW_GAME, ROOM_FLAG_ANY_PERCENT, "New Game");
    }

    // Continue from save: transitioned from Title (124) to Diner (123) without New Game.
    if (old.level == 124 && cur->level == 123 && !t->saw_new_game && !t->saw_continue) {
        t->saw_continue = 1;
        push_record(t, frame, 0, 123, ROOM_KIND_CONTINUE, 0, "Continue");
    }

    // End-of-run outros (Darth Maul Any% last hit before outro cutscene, Vader, ANH).
    if (!t->run_ended && !strcmp(cur->door, "door_8") && cur->cutscene == 1) {
        t->run_ended = 1;
        close_active(t, frame, ROOM_KIND_CHAPTER_END);
        push_record(t, frame, 0, cur->level, ROOM_KIND_RUN_END,
                    ROOM_FLAG_ANY_PERCENT | ROOM_FLAG_MAUL_END, "Darth Maul (Any% End)");
        return;
    }
    if (!t->run_ended && !strcmp(cur->door, "door_fight") && cur->cutscene == 1) {
        close_active(t, frame, ROOM_KIND_CHAPTER_END);
        push_record(t, frame, 0, cur->level, ROOM_KIND_RUN_END, 0, "Darth Vader (Outro)");
        return;
    }
    if (!t->run_ended && !strcmp(cur->door, "door_from_room2") && cur->cutscene == 1) {
        close_active(t, frame, ROOM_KIND_CHAPTER_END);
        push_record(t, frame, 0, cur->level, ROOM_KIND_RUN_END, 0, "A New Hope (Outro)");
        return;
    }

    // Generic chapter complete (status 0->18 or 5->18).
    if (cur->status == 18 && (old.status == 0 || old.status == 5)) {
        close_active(t, frame, ROOM_KIND_CHAPTER_END);
        return;
    }

    int door_changed = strcmp(cur->door, old.door) != 0;
    int path_changed = strcmp(cur->levelpath, old.levelpath) != 0;
    const char *next_room = NULL;

    // Exact lsw1-pc room split rules.
    if (door_changed && !strcmp(cur->door, "door_to_hangar") && !t->neg_hangar_split) {
        t->neg_hangar_split = 1;
        next_room = "Negotiations \xc2\xb7 Hangar";
    } else if (door_changed && !strcmp(cur->door, "door_into_ruins1")) {
        next_room = "Invasion \xc2\xb7 Ruins 1";
    } else if (door_changed && !strcmp(cur->door, "door_into_ruins2")) {
        next_room = "Invasion \xc2\xb7 Ruins 2";
    } else if (door_changed && !strcmp(old.door, "door_into_ruins2")) {
        next_room = "Invasion \xc2\xb7 Swamp";
    } else if (door_changed && !strcmp(cur->door, "door_swamp")) {
        next_room = "Invasion \xc2\xb7 Swamp";
    } else if (door_changed && !strcmp(cur->door, "RescueA_RescueB")) {
        next_room = "Escape \xc2\xb7 Room 2";
    } else if (door_changed && !strcmp(cur->door, "RescueB_RescueC")) {
        next_room = "Escape \xc2\xb7 Room 3";
    } else if (door_changed && !strcmp(cur->door, "RescueC_RescueE")) {
        next_room = "Escape \xc2\xb7 Room 4";
    } else if (door_changed && !strcmp(cur->door, "door_B") && t->podrace_laps < 2) {
        ++t->podrace_laps;
        next_room = t->podrace_laps == 1 ? "Podrace \xc2\xb7 Lap 2" : "Podrace \xc2\xb7 Lap 3";
    } else if (door_changed && !strcmp(cur->door, "retakeA_retakeB")) {
        next_room = "Theed \xc2\xb7 Room 2";
    } else if (door_changed && !strcmp(cur->door, "retakeB_retakeD") && !t->theed_bd_split) {
        t->theed_bd_split = 1;
        next_room = "Theed \xc2\xb7 Room 3";
    } else if (door_changed && !strcmp(cur->door, "retakeD_retakeE") && !t->theed_de_split) {
        t->theed_de_split = 1;
        next_room = "Theed \xc2\xb7 Room 4";
    } else if (door_changed && !strcmp(cur->door, "retakeE_retakeF")) {
        next_room = "Theed \xc2\xb7 Room 5";
    } else if (door_changed && !strcmp(cur->door, "Palace_Hangar")) {
        next_room = "Theed \xc2\xb7 Hangar";
    } else if (door_changed && !strcmp(cur->door, "door1in")) {
        next_room = "Kamino \xc2\xb7 Room 2";
    } else if (door_changed && !strcmp(cur->door, "door10out") && !t->kamino_10out_split) {
        t->kamino_10out_split = 1;
        next_room = "Kamino \xc2\xb7 Room 3";
    } else if (door_changed && !strcmp(old.door, "door10out")) {
        next_room = "Kamino \xc2\xb7 Room 4";
    } else if (door_changed && !strcmp(cur->door, "door2corr")) {
        next_room = "Kamino \xc2\xb7 Corridor";
    } else if (door_changed && !strcmp(cur->door, "door_bossout")) {
        next_room = "Kamino \xc2\xb7 Boss";
    } else if (door_changed && !strcmp(cur->door, "door_4")) {
        next_room = "Factory \xc2\xb7 Room 2";
    } else if (door_changed && !strcmp(cur->door, "door_3in")) {
        next_room = "Factory \xc2\xb7 Room 3";
    } else if (door_changed && !strcmp(cur->door, "door_5in")) {
        next_room = "Factory \xc2\xb7 Room 4";
    } else if (door_changed && !strcmp(cur->door, "door_6in")) {
        next_room = "Factory \xc2\xb7 Room 5";
    } else if (door_changed && !strcmp(cur->door, "door_8out") && !t->factory_8out_split) {
        t->factory_8out_split = 1;
        next_room = "Factory \xc2\xb7 Boss";
    } else if (door_changed && !strcmp(cur->door, "GunshipA_mid")) {
        next_room = "Gunship \xc2\xb7 Part 2";
    } else if (door_changed && !strcmp(cur->door, "GunshipA_B")) {
        next_room = "Gunship \xc2\xb7 Core";
    } else if (door_changed && !strcmp(cur->door, "door_main_in")) {
        next_room = "Dooku \xc2\xb7 Boss";
    } else if (door_changed && !strcmp(cur->door, "door_grev") && !t->chan_splits[0]) {
        t->chan_splits[0] = 1;
        next_room = "Chancellor \xc2\xb7 Grievous";
    } else if (path_changed && !strcmp(cur->levelpath, "levels\\episode_iii\\chapter_02\\Cruiser_B") &&
               !t->chan_splits[1]) {
        t->chan_splits[1] = 1;
        next_room = "Chancellor \xc2\xb7 Cruiser B";
    } else if (path_changed && !strcmp(cur->levelpath, "levels\\episode_iii\\chapter_02\\Cruiser_C") &&
               !t->chan_splits[2]) {
        t->chan_splits[2] = 1;
        next_room = "Chancellor \xc2\xb7 Cruiser C";
    } else if (path_changed && !strcmp(cur->levelpath, "levels\\episode_iii\\chapter_02\\Cruiser_D") &&
               !t->chan_splits[3]) {
        t->chan_splits[3] = 1;
        next_room = "Chancellor \xc2\xb7 Cruiser D";
    } else if (path_changed && !strcmp(cur->levelpath, "levels\\episode_iii\\chapter_02\\Cruiser_E") &&
               !t->chan_splits[4]) {
        t->chan_splits[4] = 1;
        next_room = "Chancellor \xc2\xb7 Cruiser E";
    } else if (path_changed && !strcmp(cur->levelpath, "levels\\episode_iii\\chapter_02\\Cruiser_F") &&
               !t->chan_splits[5]) {
        t->chan_splits[5] = 1;
        next_room = "Chancellor \xc2\xb7 Cruiser F";
    } else if (door_changed && !strcmp(cur->door, "door_to_beach")) {
        next_room = "Kashyyyk \xc2\xb7 Beach";
    } else if (door_changed && !strcmp(cur->door, "door_to_swamp")) {
        next_room = "Kashyyyk \xc2\xb7 Swamp";
    } else if (door_changed && !strcmp(cur->door, "door_to_forest") && !t->kashyyyk_forest_split) {
        t->kashyyyk_forest_split = 1;
        next_room = "Kashyyyk \xc2\xb7 Forest";
    } else if (door_changed && !strcmp(cur->door, "door_to_inside") && !t->ruin_inside_split) {
        t->ruin_inside_split = 1;
        next_room = "Ruin \xc2\xb7 Inside";
    } else if (path_changed && !strcmp(cur->levelpath, "levels\\episode_iii\\chapter_06\\Temple_C")) {
        next_room = "Ruin \xc2\xb7 Temple C";
    } else if (door_changed && !strcmp(cur->door, "door_to_control")) {
        next_room = "Ruin \xc2\xb7 Control";
    } else if (path_changed && !strcmp(cur->levelpath, "levels\\episode_iii\\chapter_07\\Vader_B")) {
        next_room = "Vader \xc2\xb7 Room 2";
    } else if (path_changed && !strcmp(cur->levelpath, "levels\\episode_iii\\chapter_07\\Vader_C")) {
        next_room = "Vader \xc2\xb7 Room 3";
    } else if (door_changed && !strcmp(cur->door, "door_fight")) {
        next_room = "Vader \xc2\xb7 Fight";
    } else if (door_changed && !strcmp(cur->door, "door_2")) {
        next_room = "Darth Maul \xc2\xb7 Room 2";
    } else if (door_changed && !strcmp(cur->door, "door_3") && !t->maul_room3_split) {
        t->maul_room3_split = 1;
        next_room = "Darth Maul \xc2\xb7 Room 3";
    } else if ((door_changed && !strcmp(old.door, "door_3") && t->maul_ww_path_leeway > 0) ||
               (path_changed && !strcmp(cur->levelpath, "levels\\episode_i\\chapter_07\\Maul_E") &&
                t->maul_ww_door_leeway > 0) ||
               (door_changed && !strcmp(cur->door, "door_17"))) {
        next_room = "Darth Maul \xc2\xb7 Room 4";
    } else if (door_changed && !strcmp(cur->door, "door_8")) {
        next_room = "Darth Maul \xc2\xb7 Boss";
    }

    if (next_room) {
        close_active(t, frame, ROOM_KIND_SPLIT);
        start_room(t, frame, cur->level, ROOM_FLAG_ANY_PERCENT, next_room);
        return;
    }

    // Chapter entry / exit fallback (covers every playable chapter and hubs cleanly).
    if (cur->level != old.level) {
        const ChapterRange *old_ch = chapter_of(old.level);
        const ChapterRange *cur_ch = chapter_of(cur->level);
        if (cur->level >= 0 && cur->level < 123 && cur_ch != old_ch) {
            char name[64];
            default_room_name(cur->level, name);
            close_active(t, frame, ROOM_KIND_SPLIT);
            start_room(t, frame, cur->level, ROOM_FLAG_ANY_PERCENT, name);
        } else if (cur->level >= 123 || cur->level < 0) {
            close_active(t, frame, ROOM_KIND_SPLIT);
        } else if (!t->active && cur->level >= 0 && cur->level < 123) {
            char name[64];
            default_room_name(cur->level, name);
            start_room(t, frame, cur->level, 0, name);
        }
    }
}

void splits_finish(SplitTracker *t, uint32_t frame) { close_active(t, frame, ROOM_KIND_SPLIT); }

uint32_t splits_encode(const SplitTracker *t, uint8_t **out) {
    *out = NULL;
    if (!t->count)
        return 0;
    size_t total = 0;
    for (uint32_t i = 0; i < t->count; ++i) {
        size_t n = strlen(t->records[i].name);
        if (n > 63)
            n = 63;
        total += 16 + n;
    }
    uint8_t *buf = malloc(total);
    if (!buf)
        return 0;
    size_t at = 0;
    for (uint32_t i = 0; i < t->count; ++i) {
        const SplitRecord *r = &t->records[i];
        size_t n = strlen(r->name);
        if (n > 63)
            n = 63;
        put_u32(buf + at, r->start_frame);
        put_u32(buf + at + 4, r->end_frame);
        put_u32(buf + at + 8, (uint32_t)r->level);
        buf[at + 12] = r->kind;
        buf[at + 13] = r->flags;
        buf[at + 14] = (uint8_t)n;
        buf[at + 15] = 0;
        if (n)
            memcpy(buf + at + 16, r->name, n);
        at += 16 + n;
    }
    *out = buf;
    return (uint32_t)at;
}
