# Silakka54 – Vial + LED + KVM + On-Keyboard Autocorrect (`vial_led_kvm_ms`)

Built on top of `vial_led_kvm_exp` (Vial, 8 layers, per-layer RP2040-Zero LED, UGREEN 50744 KVM support), with zero host software required.

## v4 – Unified Bilingual Word-Level GRU + Viterbi Lattice

v4 replaces the two 169 KB character-level transformers (11.8 ms/step) with a **single unified bilingual word-level model** that fixes whole phrases:

- **MKG4 model (775 KB Flash, 38 KB SRAM, ~1.1 ms/word @ 240 MHz):**
  - **Zipf-split 24-dim int8 word embeddings** (16,384 top bilingual words incl. compound `por_que`/`por_quê` tokens) + **8,192 FastText-style char 3-gram buckets** (covers rare PT-BR inflections, slang, tech) — all in XIP Flash, 0 B SRAM.
  - **Self-normalized 96-dim GRU** in SRAM (Q14 fixed-point, LUT sigmoid/tanh) with a dedicated **96-MAC logZ calibration head** so lattice Viterbi scores are true log-probabilities across branches.
  - Trained (`makes-sense-ref/train_v4_gru.py`) with an explicit self-normalization penalty, Silakka54 motor-noise contrastive examples, 4-porquês, confusables, code-switching, and a do-no-harm KEEP objective.
- **< 2 ms MKW3/MKBF fast-path** (unchanged from v3.1) instantly fixes unambiguous typos and PT auto-accents; ambiguous words (`pq`, `mny`, `phase`, `esta`) defer into a **5-word pipelined Viterbi lattice** (beam 3) whose right-hand context resolves them at the next word or sentence boundary (`the phase ends → the phrase ends`, `mny friend → my friend`).
- **Retro-fix on language flip:** when AUTO mode switches EN ↔ PT-BR mid-sentence, the last committed unknown word is re-scanned with the new dictionary and fixed retroactively (`me uamig otudo be mcom voce? → meu amigo tudo bem com você?`).
- **Loanword guard:** ≥5-letter words valid in the *other* language are never blind-accented (`panic` defers to the bilingual GRU, which picks contextually).
- **Space-shift with 1-edit tails:** `reall ygreate → really great`, `me uamig → meu amigo` (tail word recovered via `kb_words_find_edit1`).
- **Non-blocking 5–7 ms/key KVM replay TX queue** on Core 0 (keeps the 1000 Hz matrix scan alive during fix playback) + minimal-diff HID (only backspaces to the first changed character).
- Memory: Flash 88.7% (236 KB free), SRAM statics 63 KB + 195 KB heap (the model is no longer heap-copied — ~170 KB more free heap than v3.1).

## v4.1 – Context-Awareness, Adaptive Learner & Gaming

### Syntax-Lock, Gaming Hard-Bypass & Host Mode Push
- **On-Keyboard Syntax-Lock:** `/ \ : = > < | & $ _ { } [ ] ~ ^ % # @ + *` (and camelCase/PascalCase identifiers, Ctrl/Alt/Esc/Tab/arrows) immediately freeze autocorrect and clear the 5-word lattice for the current line; **reset cleanly on Enter**. Your code and CLI are never mangled, with zero host software.
- **Gaming hard-bypass:** layer **`_GAME` (layer 6)** disables only autocorrection — no language detection, learner updates, GRU/Viterbi inference, or synthetic Backspaces; corrections already queued are purged on entry. The 240 MHz overclock, matrix scanning, SOCD, and adaptive response paths stay active. Sustained WASD/QWER chords (> 200 ms) lock it too via the existing chord detector.
- **Gaming toggle:** **`Fn+G`** (matched by the G key of the active layer, or `MS_TOGG`) toggles only the `_GAME` layer (6). Fn is `MO(1)`, or `MO(7)` on the gaming layer. The G press/release is swallowed.
- **Manual AI-bypass:** **`Fn+T`** (matrix row 1, column 5, on every layer) toggles only the autocorrect bypass, so the two switches never block each other. SOCD (when set with `MS_SOCD`) is active in both modes.
- **AI-off indicator:** while a bypass source is active (Fn+T, host non-PROSE, or profile OFF), **both halves** glow very dim red at **8/255**. `_GAME` shows dim green on the right half only. Caps Lock overrides both.
- **Vial Raw HID host mode push:** a 1-byte packet (`[0x5A, mode]`, modes `PROSE/CODE/TERM/GAME/SECRET`, `raw_hid_receive_kb`) lets a PC watcher govern the keyboard; `makes-sense-ref/host_mode_watcher.py` watches Hyprland's `activewindow` (kitty → TERM, nvim/code/burpsuite → CODE, Steam → GAME) and reconnects automatically across KVM switches. On hosts without the watcher, on-keyboard Syntax-Lock still covers you.

### Bilingual Collision & Retro-Fix Fixes
- **Short-word homographs** (`so`, `no`, `do`, `as`, `a`, `e` — valid in both languages) are never blind-accented; they defer to the GRU lattice, which needs real PT context (`eu so quero café → eu só quero café`, while `so i think` stays `so`).
- **`e ↔ é` routing:** 1–2 letter confusables skip the immediate ctx-fix and resolve in the **5-word Viterbi lattice with right-hand context** (`meu amigo não e você? → não é você?`, while `eu e você` stays).
- **2-slot retro-fix:** a mid-sentence EN↔PT flip now re-evaluates the last **two** committed unknown words, and Tier-2 Bloom collisions no longer block it (a word is only protected if it is a real **Tier-1** word of the old language).
- **Static tech/dev loanword list (~50 words):** `panic, cache, stack, heap, shader, branch, commit, proxy, socket, token, flash, quant, kernel, debug, nmap, ffuf, burp, sudo, ...` stay **verbatim** in PT sentences (`o kernel deu panic`), while `panico → pânico` still auto-accents.
- Backspace counts are UTF-8 **character** based (internal 1-byte accents = 1 backspace): `nao sei por que → não sei por que` replays exactly.

### Gboard-Style Adaptive Learner (~22 KB SRAM + 32 KB Flash ring)
- **Backspace edit-intent classifier** (`ms/learner.c`): autocorrect-undo (penalize fix, boost the raw word in the dynamic user dictionary — auto-promotes after 2–3 undos), manual typo fix (extracts the physical edit op: opposite-hand transposition with < 40 ms flight time gets boosted in the motor table), contextual/grammar fix (personal bigram cache boost), and phrase/mind-change (Ctrl+Backspace, > 1.5 words, > 3 s pause, low similarity — ignored completely).
- **Online motor adaptation:** decayed 26×26 transposition table, per-key slip/drop EMAs — all feeding candidate log-probs.
- **Personal caches:** 256-slot dynamic user dictionary + 512-slot bigram cache (LRU + frequency decay) added directly to Viterbi scores; **adaptive `τ`** tracks the rolling 50-fix undo rate (CLI bursts tighten, clean prose relaxes).
- **Stall-free Flash persistence:** a 32 KB wear-leveled ring at the top of Flash (below the Vial EEPROM region) gets a 256-byte snapshot page only after **~50 s of keyboard idle**, with Core 1 parked and interrupts masked — XIP never stalls typing.

### Adaptive Gaming & Input Shaping
- **Dwell-APM-adaptive `TAPPING_TERM`** (~185 ms → 125 ms in fast bursts, 135–145 ms floor for home-row mod-taps with an opposite-hand key held) via the new `vial_user_tapping_term()` weak hook in `quantum/vial.c` — no duplicate-symbol conflict with `VIAL_TAP_DANCE_ENABLE`.
- **Layer-gated hardware SOCD** on `_GAME`: `OFF / NEUTRAL` (A+D = neither, CS2 anti-cheat safe) `/ LAST_WIN`, cycled with the new **MS SOCD** keycode and persisted in the Flash ring.
- **Gaming-only fast debounce:** in gaming mode (`_GAME` or Fn+T) the left half uses `asym_eager_defer_pk` (press sent at the first edge, release filtered 5 ms). Normal typing keeps the QMK default `sym_defer_g` 5 ms, because eager debounce doubled letters. The right half always uses the 5 ms default.
- **Key-state re-send:** every settled HID key state is sent again 20 ms and 120 ms after it changed, so a key-up lost by the KVM or the host cannot leave a key auto-repeating.
- **Watchdog in USB suspend:** the watchdog is also fed in the USB-suspend loop, so a KVM switch or host sleep longer than 4 s no longer reboots the keyboard.

## v3.1 – previous architecture (superseded)

## Highlights

- **Hands-free Automatic EN ↔ PT-BR Language Detection + Tech Vocabulary:**
  - Starts in **AUTO** mode at boot: automatically detects English vs Brazilian Portuguese on word 1 using both Flash wordlists + accent/stopword/1-edit cues, swaps the 169 KB active model in SRAM in `~4 ms`, and corrects/accents immediately with zero manual switching.
  - Phrase hysteresis keeps mid-sentence tech loanwords (*"vou dar push no github do firmware"*) from causing false flips.
  - **English (`S1 v2 distilled`, 169 KB):** distilled from a 6.8M-param char-level Llama teacher (`val_bpc = 1.696`, down from `1.897`), 43-symbol vocab, 30,000-word EN+tech MKW2 wordlist.
  - **Brazilian Portuguese (`S1 v2 distilled`, 169 KB):** distilled from a 6.8M-param PT-BR char-level Llama teacher (`val_bpc = 1.551`), 55-symbol vocab (`ç á à â ã é ê í ó ô õ ú`), 20,670-word clean PT-BR+tech wordlist, automatic **ABNT2 dead-key accenting**, and smart **`pq` → 4 *porquês*** (`por que`, `porque`, `por quê`, `porquê`). Model weights & script: [`Trecto/keyboard-169kb-pt-br`](https://huggingface.co/Trecto/keyboard-169kb-pt-br).
- **Split RP2040-Zero LEDs (`RGBLED_SPLIT { 1, 1 }`):**
  - General layer & Caps Lock brightness reduced to a soft glow (`28/255`).
  - **Right half LED only (`28/255` dim green)** lights up whenever the Portuguese model is active (auto-detected or manually locked), synced over TRRS.
- **Zero typing lag (Core 1 offload + 240 MHz + Q15 SRAM engine):**
  - Pure fixed-point Q15 / block-int16 inference with `int8` KV cache, active model weights copied into SRAM, and an SRAM-resident 32-bit word-packed matmul kernel running on **RP2040 Core 1** via ChibiOS (`RP_CORE1_START`).
  - Core 0 handles USB/matrix scanning with `0.00 ms` stall; Core 1 parks safely in SRAM during Vial EEPROM flash writes.
  - **11.8 ms/step** (`758 ms` for 64 steps @ 240 MHz, 1.15V VREG — ~56× faster than stock soft-float on RP2040).
  - Retroactive 14-char splicing lets you keep typing while Core 1 finishes scoring the previous word.
- **Contextual, Space-Shift, 2-Word Lookback & Auto-Cap Fixes (EN + PT-BR):**
  - Punctuation-triggered fixes (`. , ! ? ; :`) in addition to Space.
  - **Space-shift & merge fixer:** repairs early/late spaces (`als o → also`, `finishe d → finished`, `reall ygreat → really great`, `me uamigo → meu amigo`, `tud obem → tudo bem`).
  - **2-word bidirectional lookback:** re-scores ambiguous previous words once the next word lands (`mny friend → my friend`).
  - **Portuguese 4 *porquês*:** `pq` expands contextually to `por que`, `porque`, `por quê`, or `porquê`.
  - **Auto-capitalization (`0 ms`):** proper nouns/pronouns (`i → I`, `english → English`, `portuguese → Portuguese`, `brazil`/`brasil`, `github → GitHub`, days/months) + sentence-start capitals after `. ! ?`.
  - Edit-distance-2 fallback for words ≥ 5 chars and curated EN + PT-BR confusable tables.
- **Gaming-safe without a gaming layer:**
  - Automatically drops held keys (> 220 ms) and multi-key chords (> 90 ms) so WASD / gaming inputs never trigger autocorrect.
- **KVM compatibility:**
  - Retains all `vial_led_kvm_exp` USB descriptor options and adds a 2 ms inter-key delay on fix playback for clean HID delivery through KVM switches.

## Vial Custom Keycodes (*User* tab)

| Key     | Action |
|---------|--------|
| KVM Tgl | Alternate between KVM channel 1 and 2 |
| KVM 1   | Switch to KVM channel 1 |
| KVM 2   | Switch to KVM channel 2 |
| MS Tgl  | Cycle autocorrect: **AUTO → EN → PT-BR → Off** (starts in AUTO) |
| MS Stat | Type live Core 1 GRU benchmark & status |
| MS SOCD | Cycle game-layer SOCD: off → neutral → last-win (persisted) |
| MS EN   | Switch autocorrect directly to **English** |
| MS PT   | Switch autocorrect directly to **Brazilian Portuguese** |
| MS Off  | Disable autocorrect |

## Memory Footprint (RP2040-Zero, 2 MB Flash / 264 KB SRAM)

- **Flash:** ~626 KB / 2,088 KB (30.0%) — holds QMK + Vial + both EN & PT-BR S1 weights + both MKW2 wordlists
- **RAM:** ~252 KB / 270 KB (93.2%) — holds active 169 KB model in SRAM + Core 1 stack + ChibiOS

## Build

```bash
# USB plugged into left half (recommended)
make silakka54:vial_led_kvm_ms EXTRAFLAGS=-DMASTER_LEFT

# USB plugged into right half
make silakka54:vial_led_kvm_ms EXTRAFLAGS=-DMASTER_RIGHT
```

Run `make clean` between `MASTER_LEFT` and `MASTER_RIGHT` builds. Flash the resulting `.uf2` to **both** halves (RP2040 bootloader → `RPI-RP2`), then restore your `.vil` layout in Vial.

## Credits

- Upstream keyboard & LED base: [Squalius-cephalus/silakka54](https://github.com/Squalius-cephalus/silakka54)
- On-keyboard transformer architecture & English `S1` model: [makes-sense/keyboard-36kb](https://huggingface.co/makes-sense/keyboard-36kb) / [narasim-teja/halo](https://github.com/narasim-teja/halo)

## v4.2 capacity test suite (tests/)
594 generated cases across 4 tiers (T1 EASY -> T4 HUMAN-LEVEL) + the 41-test regression
suite, run on the exact firmware C engine on PC. See tests/README.md. Current baseline
(v4.2.1 dropout-free GRU retrain + subject-verb agreement rules):
T1 91.8% | T2 87.9% | T3 84.1% | T4 69.9% | 40/41 regressions (cafe-accent margin).
The suite hunt fixed 15+ real engine bugs: uint32 overflow that killed both Tier-2 Blooms,
lattice anchor drift after the 5-slot window shift, spurious EN<->PT flips on shared
homographs (so/ate/era), space-shift hijacks (tenso/trocara/pao-tipo), de-accenting
"fixes", retro merge bypass, and contraction-shaped junk words in the Tier-1/2 data.
