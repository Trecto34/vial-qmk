# Silakka54 v4.1.1 capacity test suite (596 cases, T1 EASY -> T4 HUMAN-LEVEL)

- `gen_v41_suite.py`   - deterministic generator (seeded) for the 596-case suite
- `test_v41_suite_data.h` - generated C table: {typed, expected, tier, lang, tag}
- `test_v41_suite.c`  - PC runner harness (exact engine simulation: 1 kHz kb_work pump,
  70 ms/char typing, lang_auto flipping, Vial-style screen buffer, trailing trigger)
- `test_v4_pc.c`      - 37-test unit/regression suite (Syntax-Lock, learner, SOCD, etc.)
- `repack_dicts.py`   - standalone MKW3 Tier-1 repack (day plurals, junk removal)
- `rebuild_blooms.py` - standalone Tier-2 MKBF rebuild (uint64-exact hash, junk-free)

## Build & run (PC, no hardware)

```
MS=../ms
gcc -O2 -w -I$MS $MS/keyboard.c $MS/gru_v4.c $MS/words.c $MS/lang_auto.c $MS/learner.c \
    $MS/gaming.c $MS/ms_v4_model_data.c $MS/ms_words_en_data.c $MS/ms_words_pt_data.c \
    $MS/ms_bigrams_en_data.c $MS/ms_bigrams_pt_data.c $MS/ms_bloom_en_data.c \
    $MS/ms_bloom_pt_data.c test_v41_suite.c -lm -o /tmp/test_suite
/tmp/test_suite            # all 596, per-tier pass rates
/tmp/test_suite 1          # only tier 1
/tmp/test_suite 1 "en-1op" # tier 1 + tag substring filter
```

Current baseline (v4.1.1 engine): T1 90.3% | T2 89.4% | T3 85.4% | T4 61.9% | TOTAL 83.7%.
T4 contains deliberate human-level challenges (real-word swaps, 1->2 word splits, mangled
multi-word bursts) - the honest frontier of the 169K model. Remaining T1/T2 misses are
candidate-ranking limits queued for the v4.2 GRU retrain (train_v4_gru.py is ready).
