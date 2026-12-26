// SPDX-License-Identifier: GPL-2.0-or-later
// coolestto's Nocuts Noships for the PC game, from the GameCube version in
// Launcher/podrace/assets/nocuts.s, which explains each rule at length.
#include "mod.h"

typedef struct {
    uint8_t seeded;        // Jedi_B's seed has been written since the Diner.
    uint8_t dooku_restart; // 1 when Dooku_C has been loaded, 2 once it runs, 0 after its restart.
} State;
MOD_KEEP(State, state);

enum {
    PODRACE_ARRIVAL = 0x17,
    PODRACE_STATUS = 0x20,
    JEDI_B = 0x49,
    GUNSHIP_A = 0x4c,
    GUNSHIP_STATUS = 0x4e,
    DOOKU_C = 0x51,
    DOOKU_OUTRO = 0x52,
    DOOKU_STATUS = 0x53,
    DOGFIGHT_A = 0x56,
    DOGFIGHT_STATUS = 0x57,
    DINER = 0x7b,
    MAP = 0x7c,
};
enum { PODRACE = 3, GUNSHIP = 10, DOGFIGHT = 13, CHAPTERS = 19, BONUS = 20 };

#define AREA MOD_VALUE(int, 0x772434)     // The room the game is in.
#define TARGET MOD_VALUE(int, 0x772438)   // The room to load next, or -1.
#define PREVIOUS MOD_VALUE(int, 0x77243c) // The room before this one.
#define NEXT MOD_VALUE(int, 0x772440)     // The room this one leads to, or -1.
#define CHAPTER MOD_VALUE(int, 0x7731a8)
#define DOOR MOD_VALUE(int, 0x76b028) // The door to restart the room from, or -1.
#define PAUSED MOD_VALUE(int, 0x78b348)
#define FREE_PLAY MOD_VALUE(int, 0x7992f8)
#define STUDS MOD_VALUE(int, 0x329c324)
#define TRUE_JEDI MOD_VALUE(uint8_t, 0x329c122) // In how many chapters.

static int among(int value, const uint8_t *list, unsigned count) {
    for (unsigned i = 0; i < count; i++)
        if (list[i] == value)
            return 1;
    return 0;
}

// --- Cutscenes --------------------------------------------------------------------------------------

// The cutscene update asks whether the scene that holds up the game has finished. The game can seek a scene
// to its end, with everyone where it leaves them, and then goes on as if it had been watched.
static int cutscene_finished(uint8_t *scene) {
    // Dooku_C's opening scene is skipped by restarting the room, in step().
    if (!(MOD_VALUE(uint32_t, scene + 0x84) & 0x1000) && AREA != DOOKU_C) {
        MOD_GAME(void, 0x4b0350, (void *))(scene);
        // Set while a scene waits for its music, and otherwise left to block the pause menu.
        MOD_VALUE(int, 0x32a0314) = 0;
        MOD_VALUE(int, 0x78b2f4) = 0;
    }
    return MOD_GAME(int, 0x4accc0, (void *))(scene);
}

// --- Progress ---------------------------------------------------------------------------------------

static void count_true_jedi(void) {
    int count = 0;
    for (int i = 0; i < CHAPTERS; i++)
        count += MOD_VALUE(uint8_t, 0x329c232 + 8 * i) == 1;
    TRUE_JEDI = count;
}

// Completes a vehicle chapter and gives the studs for it, the first time.
static void complete_vehicle(int chapter) {
    uint32_t record = 0x329c230 + 8 * chapter;
    if (MOD_VALUE(uint32_t, record) == 0x01010101)
        return;
    MOD_VALUE(uint32_t, record) = 0x01010101; // Open, completed, true Jedi and minikits.
    MOD_VALUE(uint8_t, record + 4) = 10;      // All its minikits.
    MOD_VALUE(uint8_t, record + 8) = 1;       // The next chapter is open.
    STUDS += chapter == PODRACE ? 75000 : 70000;
    count_true_jedi();
}

// --- From one room to the next ----------------------------------------------------------------------

// Runs the status screen of a chapter at once: its progress, its rewards, and Continue Story.
// Returns 0 if the game finds fewer than two players and has no screen to show.
static int run_status(int chapter) {
    MOD_GAME(void, 0x48f300, (int, int))(chapter, 0);
    if (MOD_VALUE(uint8_t, 0x79b070) != 2)
        return 0;
    for (const int8_t *kind = (const int8_t *)0x79b0a0; *kind != 10 && *kind != -1; kind++) {
        if (*kind == 3) { // The players' studs.
            STUDS += MOD_VALUE(int, 0x79b088) + MOD_VALUE(int, 0x79b08c);
            MOD_VALUE(int, 0x79b088) = MOD_VALUE(int, 0x79b08c) = 0;
        } else if (*kind == 4) { // All the minikits.
            if (MOD_VALUE(uint8_t, 0x79b0c3))
                STUDS += 50000;
        } else if (*kind == 5) { // New characters.
            for (int i = 0; i < 8 && MOD_VALUE(uint8_t, 0x79ad78 + i) != 0xff; i++)
                MOD_GAME(int, 0x418270, (int))(MOD_VALUE(uint8_t, 0x79ad78 + i));
        }
    }
    MOD_GAME(void, 0x492ba0, (int))(0); // To status_exit.
    return 1;
}

// Goes past status screens, the outros before them and vehicle chapters, until there is a room to play.
static void skip_to_next_chapter(void) {
    // Every status screen but the bonus level's.
    static const uint8_t statuses[] = {0x06, 0x0d, 0x16, 0x20, 0x2b, 0x32, 0x3d, 0x47, 0x4b,
                                       0x4e, 0x53, 0x57, 0x61, 0x63, 0x68, 0x6e, 0x73};
    static const uint8_t outros[] = {0x05, 0x0c, 0x15, 0x1e, 0x1f, 0x2a, 0x3b, 0x3c, 0x4a, 0x52, 0x5f, 0x60};
    for (;;) {
        int chapter = CHAPTER;
        if (TARGET == PODRACE_ARRIVAL)
            complete_vehicle(chapter = PODRACE);
        else if (TARGET == GUNSHIP_A)
            complete_vehicle(chapter = GUNSHIP);
        else if (TARGET == DOGFIGHT_A)
            complete_vehicle(chapter = DOGFIGHT);
        else if (!among(TARGET, statuses, sizeof(statuses)) && !among(TARGET, outros, sizeof(outros)))
            return;
        // The game only gets here from a room of a chapter. The diner has no record to write.
        if (chapter < 0 || chapter >= CHAPTERS || !run_status(chapter))
            return;
        // It still names the screen that was skipped, and a room without its own would go back there.
        NEXT = -1;
        if (TARGET == DINER) {
            CHAPTER = -1; // To start in front of the doors, as after loading a save.
            return;
        }
    }
}

// The level switch, just before it reads which room to load.
static void before_switch(void *level) {
    // Loaded, played instead: the opening crawl and the intros.
    static const uint8_t intros[][2] = {{0x00, 0x02}, {0x07, 0x08}, {0x0e, 0x11}, {0x21, 0x24}, {0x2c, 0x2d},
                                        {0x34, 0x36}, {0x3e, 0x41}, {0x48, 0x49}, {0x4f, 0x50}, {0x69, 0x6b},
                                        {0x6f, 0x70}, {0x77, 0x78}, {0x17, 0x1f}, {0x4c, 0x4d}};
    MOD_GAME(void, 0x450bc0, (void *))(level);
    // A new game in Free Play sets the second pair, and the first only later in the switch.
    if (!FREE_PLAY && !(MOD_VALUE(int, 0x79a038) && MOD_VALUE(int, 0x7992fc)))
        skip_to_next_chapter();
    for (unsigned i = 0; i < sizeof(intros) / sizeof(*intros); i++)
        if (TARGET == intros[i][0]) {
            TARGET = intros[i][1];
            break;
        }
    state->dooku_restart = TARGET == DOOKU_C;
}

// Leaving a status screen. The endings and the credits, which the stock game loads next, only have scenes.
MOD_ORIGINAL(void, status_exit_original, (int to_diner));
static void status_exit(int to_diner) {
    int bonus = MOD_VALUE(uint8_t, 0x79b075) == BONUS, next = MOD_VALUE(int8_t, 0x79b076);
    int credits[2] = {MOD_VALUE(int, 0x799590), MOD_VALUE(int, 0x799594)};
    status_exit_original(to_diner);
    if (bonus) {
        TARGET = DINER;
        MOD_VALUE(int, 0x799590) = credits[0];
        MOD_VALUE(int, 0x799594) = credits[1];
    } else if (next != -1 && MOD_VALUE(uint8_t, 0x7728ea + 0x68 * next) & 4) {
        TARGET = DINER;
    }
}

// --- Each step --------------------------------------------------------------------------------------

static void step(const ModStep *now) {
    // Rooms that only lead to a status screen, and the screens themselves.
    static const uint8_t endings[] = {0x06, 0x0d, 0x16, 0x20, 0x2b, 0x3c, 0x3d, 0x4b, 0x4e, 0x60, 0x61};
    const unsigned to_map = MOD_PAUSE | MOD_JUMP | MOD_ATTACK | MOD_SPECIAL;

    MOD_VALUE(int, 0x79a050) = 0; // The wipe after leaving a chapter for the Diner.

    if (!FREE_PLAY && among(NEXT, endings, sizeof(endings)))
        TARGET = NEXT;
    if ((now->pads[0].buttons & to_map) == to_map)
        TARGET = MAP;

    // The vehicle chapters in Free Play, or if skip_to_next_chapter() found one player.
    if (AREA == DOGFIGHT_A)
        TARGET = DOGFIGHT_STATUS;
    if (TARGET == PODRACE_STATUS)
        complete_vehicle(PODRACE);
    else if (TARGET == GUNSHIP_STATUS)
        complete_vehicle(GUNSHIP);
    else if (TARGET == DOGFIGHT_STATUS)
        complete_vehicle(DOGFIGHT);

    // The game's own "Loading" text, in the rooms that load the next one as you walk.
    MOD_VALUE(int, 0x799624) = AREA == 0x04 || AREA == 0x0a || AREA == 0x2f || AREA == 0x5c || AREA == 0x6c ||
                               (AREA == 0x59 && NEXT != 0x5c) || (PREVIOUS == 0x59 && NEXT != 0x58);

    if (AREA == JEDI_B && !state->seeded) {
        MOD_VALUE(uint32_t, 0x77a0ec) = 0x0bd22dc6; // The game's random numbers.
        state->seeded = 1;
    }
    // Restarting skips the opening scene, and leaves Dooku without the phases of his fight. It has to
    // come one step after the game has set NEXT: any earlier, and the scene plays after the restart.
    if (AREA == DOOKU_C && state->dooku_restart == 2) {
        state->dooku_restart = 0;
        PAUSED = 1;
        NEXT = DOOKU_STATUS;
        DOOR = 0;
    } else if (AREA == DOOKU_C && state->dooku_restart && NEXT == DOOKU_OUTRO) {
        state->dooku_restart = 2;
    }
    if (AREA == DOOKU_OUTRO)
        TARGET = DOOKU_STATUS;
    if (AREA == DINER) {
        count_true_jedi();
        state->seeded = 0;
    }
}

static const ModChange changes[] = {
    MOD_CALL(0x41d35c, 0x4accc0, cutscene_finished),
    MOD_CALL(0x458c8b, 0x450bc0, before_switch),
    MOD_WRAP(0x492ba0, status_exit, &status_exit_original, 0x0f, 0xbf, 0x05, 0x7e, 0xb0, 0x79, 0x00),
    // Status screens that still show go by as if Jump was held: a jump over the checks for it.
    MOD_BYTES(0x492e0a, (0x74, 0x08), (0xeb, 0x34)),
    // The save menu after one opens at once: a wait of 0 seconds, not 1.
    MOD_BYTES(0x493c37, (0xc7, 0x05, 0xb8, 0xb0, 0x79, 0x00, 0x00, 0x00, 0x80, 0x3f),
              (0xc7, 0x05, 0xb8, 0xb0, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00)),
};

const Mod mod = {.made_for = MOD_INTERFACE, MOD_CHANGES(changes), MOD_MEMORY(state), .step = step};
