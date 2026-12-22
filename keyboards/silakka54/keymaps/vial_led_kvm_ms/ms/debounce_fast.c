// Upstream asym_eager_defer_pk (press at the first edge, release deferred 5 ms),
// renamed so ms_qmk.c can select it at runtime in gaming mode.
#define debounce ms_debounce_fast
#define debounce_init ms_debounce_fast_init
#define debounce_free ms_debounce_fast_free
#include "debounce/asym_eager_defer_pk.c"
