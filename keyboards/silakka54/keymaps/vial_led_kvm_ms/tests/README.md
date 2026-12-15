# Silakka54 v4.2 capacity test suite (594 cases, T1 EASY -> T4 HUMAN-LEVEL)

- `gen_v41_suite.py`   - deterministic generator (seeded) for the 594-case suite
  (v4.2 re-curation: removed 2 ambiguous T4 swaps, fixed PT swap expectations)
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
/tmp/test_suite            # all 594, per-tier pass rates
/tmp/test_suite 1          # only tier 1
/tmp/test_suite 1 "en-1op" # tier 1 + tag substring filter
```

Current baseline (v4.2 engine, dropout-free retrain + subject-verb agreement rules):
T1 91.8% | T2 87.9% | T3 84.1% | T4 69.9% | TOTAL 85.0% (505/594); regression suite 36/37.

v4.2 measurement log (per-case diff vs v4.1.1 on the re-curated 594 suite):
- v4.1 baseline: 500/594 (T4 64.1%)
- geometry-aware slip weights (near-key -2.5, multi-edit adjacent-key softening): 0 net effect
  on the suite (kept: physically correct cost model)
- v4.2 retrain WITH 17% word-ID dropout: 495/594 (-5 net; dropout flattened log-prob
  discrimination: junk 1-edit candidates beat 2-edit real words, e->e-accent confusable
  margins fell below tau). REJECTED.
- v4.2.1 retrain, dropout=0, 15% tech mix kept: 502/594 (+2 net)
- + Step 1.2 closed-class subject-verb agreement rules (he dose->does, hace->have after
  I/we/you/they, has/have/had + ben->been; GRU do-no-harm guard): 505/594 (+3, zero regressions)
Known v4.2.1 trade-off: "cafe"->"cafe-accent" auto-accent margin regressed (1 regression-suite
case); +5 suite net vs v4.1 is dominated by T4 human-level wins (swap-1 tough->thought,
swap-12 e->e-accent + massa DNH, rrain->train, en-3opB-2, lattice-4/7/11, dnh-9, mixed-11).
