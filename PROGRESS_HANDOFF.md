# TotK Recomp 0.5.1 (Game 1.2.1) — Custom Build Complete

- Standalone custom install: `D:\TOTK RECOMP Custom` (1.2.1 + ZGW 103 hooks + Cheats + DLSS/FSR + user `totk.ini`)
- Original `D:\TOTK RECOMP` and `C:\Users\Ryan\Downloads\TotK-Setup-0.5.1-windows`: **100% UNTOUCHED**
- Implemented & visually verified:
  1. Live **Cel shading** toggle in **Settings (F1) → Screen** (`TOTK_CEL_SHADING` / `cel_shading` in `[display]`, default `1`), powered by `runtime/shaders/cel_off.frag` + `runtime/vk_cel.c`.
  2. **Free camera** support on game **1.2.1** (`recomp/patches-v121.txt` site `main+0xcb42ac`, `runtime/freecam.c`, `runtime/ui/menu.cpp`, `runtime/ui_text.c`).
- Full details and fast ~2.5s relink notes are in `C:\Users\Ryan\.gemini\antigravity\brain\5b74bceb-0442-41ee-86e1-75fe24432893\progress_handoff.md`.
