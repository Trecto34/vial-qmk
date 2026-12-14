// Glue between QMK/Vial (Silakka54 ABNT2) and dual-language EN + PT-BR makes-sense S1 on RP2040 Core 1.
#pragma once
#include "quantum.h"

void ms_qmk_init(void);

// Call from process_record_user() for every key event.
// Custom keycodes:
//   kc_togg: cycle EN -> PT-BR -> OFF
//   kc_stat: print active language + 64-step RP2040 Q15 benchmark
//   kc_en / kc_pt / kc_off: explicit non-cycling mode switches
bool ms_qmk_key(uint16_t keycode, keyrecord_t *record,
                uint16_t kc_togg, uint16_t kc_stat,
                uint16_t kc_en, uint16_t kc_pt, uint16_t kc_off);

// Call from housekeeping_task_user().
void ms_qmk_work(void);

// True when autocorrect is enabled and the active language (auto or manual) is PT-BR.
bool ms_qmk_is_pt_active(void);
