// SPDX-License-Identifier: GPL-2.0-or-later
// Where each chapter's rooms begin, as the GameCube autosplitter has them. The PC mod and the GameCube
// code (Tools/podrace/lsw1-codes) both use this list, so a change here changes both.
//
// CHAPTER(first level, last level). The last is its status screen, except where a chapter has none.
#define CHAPTERS(CHAPTER)                                                                              \
    CHAPTER(0, 6)     /* Negotiations */                                                               \
    CHAPTER(7, 13)    /* Invasion of Naboo */                                                          \
    CHAPTER(14, 22)   /* Escape from Naboo */                                                          \
    CHAPTER(23, 32)   /* Mos Espa Podrace */                                                           \
    CHAPTER(33, 43)   /* Retake Theed Palace */                                                        \
    CHAPTER(44, 50)   /* Darth Maul */                                                                 \
    CHAPTER(52, 61)   /* Discovery on Kamino */                                                        \
    CHAPTER(62, 71)   /* Droid Factory */                                                              \
    CHAPTER(72, 75)   /* Jedi Battle */                                                                \
    CHAPTER(76, 78)   /* Gunship Cavalry */                                                            \
    CHAPTER(79, 83)   /* Count Dooku */                                                                \
    CHAPTER(86, 87)   /* Battle over Coruscant */                                                      \
    CHAPTER(88, 97)   /* Chancellor in Peril */                                                        \
    CHAPTER(98, 99)   /* General Grievous */                                                           \
    CHAPTER(100, 104) /* Defense of Kashyyyk */                                                        \
    CHAPTER(105, 110) /* Ruin of the Jedi */                                                           \
    CHAPTER(111, 115) /* Darth Vader */                                                                \
    CHAPTER(119, 122) /* A New Hope */

// The scenes after a chapter. Asking for one of these or for a status screen ends the chapter.
#define OUTROS(OUTRO)                                                                                  \
    OUTRO(5) OUTRO(12) OUTRO(21) OUTRO(30) OUTRO(31) OUTRO(42) OUTRO(59) OUTRO(60) OUTRO(74) OUTRO(82) \
    OUTRO(95) OUTRO(96)

// A room begins once per chapter: when the door passed last becomes DOOR, when it stops being DOOR, or
// when LEVEL is the one loaded. The first number is the chapter's first level.
#define ROOMS(ENTER, LEAVE, LEVEL)                                                                     \
    ENTER(0, "door_to_hangar")                                                                         \
    ENTER(7, "door_into_ruins1")                                                                       \
    ENTER(7, "door_into_ruins2")                                                                       \
    LEAVE(7, "door_into_ruins2") /* wrong warp */                                                      \
    ENTER(7, "door_swamp")                                                                             \
    ENTER(14, "RescueA_RescueB")                                                                       \
    ENTER(14, "RescueB_RescueC")                                                                       \
    ENTER(14, "RescueC_RescueE")                                                                       \
    ENTER(33, "retakeA_retakeB")                                                                       \
    ENTER(33, "retakeB_retakeD")                                                                       \
    ENTER(33, "retakeD_retakeE")                                                                       \
    ENTER(33, "retakeE_retakeF")                                                                       \
    ENTER(33, "Palace_Hangar")                                                                         \
    ENTER(52, "door1in")                                                                               \
    ENTER(52, "door10out")                                                                             \
    LEAVE(52, "door10out")                                                                             \
    ENTER(52, "door2corr")                                                                             \
    ENTER(52, "door_bossout")                                                                          \
    ENTER(62, "door_4")                                                                                \
    ENTER(62, "door_3in")                                                                              \
    ENTER(62, "door_5in")                                                                              \
    ENTER(62, "door_6in")                                                                              \
    ENTER(62, "door_8out")                                                                             \
    ENTER(76, "GunshipA_mid")                                                                          \
    ENTER(76, "GunshipA_B")                                                                            \
    ENTER(79, "door_main_in")                                                                          \
    ENTER(88, "door_grev")                                                                             \
    LEVEL(88, 89)                                                                                      \
    LEVEL(88, 90)                                                                                      \
    LEVEL(88, 91)                                                                                      \
    LEVEL(88, 92)                                                                                      \
    LEVEL(88, 93)                                                                                      \
    ENTER(100, "door_to_beach")                                                                        \
    ENTER(100, "door_to_swamp")                                                                        \
    ENTER(100, "door_to_forest")                                                                       \
    ENTER(105, "door_to_inside")                                                                       \
    LEVEL(105, 109)                                                                                    \
    ENTER(105, "door_to_control")                                                                      \
    LEVEL(111, 113)                                                                                    \
    LEVEL(111, 114)                                                                                    \
    ENTER(111, "door_fight")                                                                           \
    ENTER(44, "door_2")                                                                                \
    ENTER(44, "door_3")                                                                                \
    LEVEL(44, 48)                                                                                      \
    ENTER(44, "door_8")

// The podrace's laps: this door, the first two times in the chapter.
#define LAP_CHAPTER 23
#define LAP_DOOR "door_B"
#define LAPS_TIMED 2

// The last hit of these chapters: a scene with music starts and the door passed last is DOOR.
#define END_SCENES(SCENE) SCENE(44, "door_8") SCENE(111, "door_fight") SCENE(119, "door_from_room2")
