# Silakka54 – Vial + LED + KVM + On-Keyboard Transformer Autocorrect (`vial_led_kvm_ms`)

Built on top of `vial_led_kvm_exp` (Vial, 8 layers, per-layer RP2040-Zero LED, UGREEN 50744 KVM support), this keymap runs **two 169K-parameter character-level Llama transformers** directly on the RP2040-Zero MCU — **English (`S1`)** and **Brazilian Portuguese (`S1`, PT-BR)** — with zero host software required.

## Highlights

- **Bilingual EN + PT-BR on-device autocorrect:**
  - **English (`S1`, 169 KB):** adapted from [`makes-sense/keyboard-36kb`](https://huggingface.co/makes-sense/keyboard-36kb) (`variants/curve-S1`), 43-symbol vocab, 15,000-word MKW2 wordlist.
  - **Brazilian Portuguese (`S1`, 169 KB):** trained from scratch on 40M chars of PT-BR (`val_bpc = 1.508`), 55-symbol vocab (including `ç á à â ã é ê í ó ô õ ú`), 20,000-word clean PT-BR wordlist, and automatic **ABNT2 dead-key accenting** (type `voce tambem` → `você também`, `informacao,` → `informação,`). Model weights & training script: [`Trecto/keyboard-169kb-pt-br`](https://huggingface.co/Trecto/keyboard-169kb-pt-br).
- **Zero typing lag (Core 1 offload + 240 MHz + Q15 SRAM engine):**
  - Pure fixed-point Q15 / block-int16 inference with `int8` KV cache, active model weights copied into SRAM, and an SRAM-resident 32-bit word-packed matmul kernel running on **RP2040 Core 1** via ChibiOS (`RP_CORE1_START`).
  - Core 0 handles USB/matrix scanning with `0.00 ms` stall; Core 1 parks safely in SRAM during Vial EEPROM flash writes.
  - **11.8 ms/step** (`758 ms` for 64 steps @ 240 MHz, 1.15V VREG — ~56× faster than stock soft-float on RP2040).
  - Retroactive 14-char splicing lets you keep typing while Core 1 finishes scoring the previous word.
- **Contextual & multi-edit fixes:**
  - Punctuation-triggered fixes (`. , ! ? ; :`) in addition to Space.
  - Edit-distance-2 fallback for words ≥ 5 chars when 1-edit has no match.
  - Contextual confusable tables for common EN (`tough/though/thought/through`, `area/are`, `form/from`, `then/than`, …) and PT-BR (`mas/mais`, `esta/está`, `a/há/à`, `e/é`, …) real-word swaps.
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
| MS Tgl  | Cycle autocorrect: **EN → PT-BR → Off** |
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
