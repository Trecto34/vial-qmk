// Upstream sym_defer_g (QMK default, 5 ms), renamed so ms_qmk.c can select it at runtime.
#define debounce ms_debounce_normal
#define debounce_init ms_debounce_normal_init
#define debounce_free ms_debounce_normal_free
#include "debounce/sym_defer_g.c"
