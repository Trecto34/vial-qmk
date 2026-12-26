// Glue between QMK/Vial (Silakka54 ABNT2) and dual-language EN + PT-BR makes-sense S1 on RP2040 Core 1.
#pragma once
#include "quantum.h"

void ms_qmk_init(void);

// Call from process_record_user() for every key event.
// MO(1)+G toggles only the manual AI autocorrect bypass (G is swallowed).
// Custom keycodes:
//   kc_togg: cycle AUTO -> EN -> PT-BR -> OFF
//   kc_stat: print active language + 64-step RP2040 GRU benchmark
//   kc_en / kc_pt / kc_off: explicit non-cycling mode switches
//   kc_socd: cycle layer-gated SOCD (off -> neutral -> last-win -> off)
// Types an ending, an accented letter or a word: index into TEXTS in ms_qmk.c.
void ms_qmk_type_text(uint8_t index);
// Magic key: types a letter that depends on the letter before it.
void ms_qmk_magic(void);
// Accent key: changes the accent of the last typed letter.
void ms_qmk_accent(void);
bool ms_qmk_key(uint16_t keycode, keyrecord_t *record,
                uint16_t kc_togg, uint16_t kc_stat,
                uint16_t kc_en, uint16_t kc_pt, uint16_t kc_off, uint16_t kc_socd);

// Call from housekeeping_task_user().
void ms_qmk_work(void);

// True when autocorrect is enabled and the active language (auto or manual) is PT-BR.
bool ms_qmk_is_pt_active(void);

// True while any AI-bypass source is active: Fn+G, _GAME, host non-PROSE, or profile OFF.
bool ms_qmk_is_ai_bypassed(void);

// v4.1: call from layer_state_set_user()/keyboard_post_init_user() with IS_LAYER_ON(_GAME).
// Hard-freezes the autocorrect lattice while the game layer is on (no synthetic Backspaces).
void ms_qmk_game_layer(bool on);

