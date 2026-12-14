# Silakka54 – Vial + LED + KVM + On-Keyboard Transformer Autocorrect (`vial_led_kvm_ms`)

Built on top of `vial_led_kvm_exp` (Vial, 8 layers, per-layer RP2040-Zero LED, UGREEN 50744 KVM support), this keymap runs **two 169K-parameter character-level Llama transformers** directly on the RP2040-Zero MCU — **English (`S1`)** and **Brazilian Portuguese (`S1`, PT-BR)** — with zero host software required.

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
| MS Stat | Type live Core 1 Q15 vs float benchmark & status |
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
