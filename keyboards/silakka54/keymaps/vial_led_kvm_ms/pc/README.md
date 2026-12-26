# Silakka54 PC tools

- `silakka-trainer/`: Rust project with two programs.
  - `silakka-trainer`: typing trainer for the active layout and all its layers.
  - `silakka-panel`: key map and live WPM panel (Wayland layer shell). It shows only the active layer; the firmware reports it (`LAYER_REPORT` in `keymap.c`).
  - `src/keys.rs`: the picture of the keyboard that both programs draw.
- `layouts/`: Vial layouts, Lontra (from zero for EN + PT-BR, `O` on a thumb, one accent key), Capivara (Enthium tuned for EN + PT-BR), Enthium (EN + PT-BR) and Colemak-DH. `.vil` is for Vial, `.json` is for the scripts and the Rust programs.
- `scripts/silakka-layout lontra|capivara|enthium|colemak`: writes a layout to the keyboard and verifies it (direct USB port only).
- `scripts/watch-flash-apply-colemak.py`: writes the active layout again after a firmware flash.
- `systemd/`: user services that start the panel (Hyprland and niri).

The host layout must be `br` (ABNT2). The programs read the layouts from `~/Projects/silakka54-firmware/`
and the active layout name (for example `KEYBOARD = "capivara"`) from `~/.config/hypr/config/variables.lua`.

    cd silakka-trainer
    cargo test --release
    cargo build --release
    install -m755 target/release/silakka-{trainer,panel} ~/.local/bin/
    install -Dm644 desktop/silakka-trainer.desktop -t ~/.local/share/applications/
    install -Dm644 desktop/silakka-trainer.svg -t ~/.local/share/icons/hicolor/scalable/apps/

Word counts (`assets/en.txt`, `assets/pt.txt`) come from public text sets, English from OASST2.
The font is Space Grotesk, SIL Open Font License (`assets/OFL.txt`).
