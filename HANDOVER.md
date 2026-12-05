# Handover — SLOPPY ADDITIONS (TotK PC recomp fork)

**Written:** 2026-12-05 14:50 CET by DSH (deepseek-flash)
**Supersedes:** none
**Stale after:** the next feature batch ships or the plan changes
**Project root:** `C:\Users\Ryan\.gemini\antigravity\scratch\totk-pc-recomp`

## Mission

Extend the `totk-pc-recomp` fork ("SLOPPY ADDITIONS") with the additions in the plan: gameplay/QOL features (M-series),
UltraCam-parity instruments (U-series) and scheduled RT work, without breaking the upstream 0.5.2-rc2 base. Deliverable:
each feature committable, gate-passing (in-game verified) and off by default, released as versions on GitHub. Finished =
every in-scope plan item done or explicitly deferred/withdrawn, the RT known issue documented.

Not in scope: upstream `dev` chasing, M6, M8, ♯47, U4, SHARC/ReSTIR, the full path tracer.

## Read this first

1. `C:\Users\Ryan\Downloads\gemini thoughts\PLAN-ADDITIONS.md` — the full plan: per-feature state, partial solutions,
   M11 mechanics, phases, decisions, first actions.
2. `C:\Users\Ryan\Downloads\gemini thoughts\M1-M10-PROGRESS.md` — the durability/overlay and shield-surf findings.
3. `README.md` at the repo root — what ships, the v1.3/one-line facts, the RT known issue.
4. `recomp/patches-v121.txt` / `patches-v143.txt` — the patch sets; `runtime/m1_wear.c` — the newest probe example.

## State

### Done (verified)

- **v1.3 released** — tag `v1.3` = `227a804`; `SLOPPY-ADDITIONS-1.3-windows.zip` 170,423,302 bytes; `--prove v2/v3`
  passed; installed on `F:\TOTK RECOMP 1.4.3` (`1.3-custom+227a804`) and the Gemini 1.2.1. — Verified
- **M12/M5** — `fbe893d` (1.4.3 cheats, 16 toggles 0 errors), `f3250be` (14 switches, 13 sets, selectors). — Verified
- **U8 Link coordinates** — `bbbeb69`; user confirmed the toggle works. — Verified
- **U9 Texture LOD bias** — `9fe579e` + `8e1e1b5`: live 9-value dropdown, clamped sampler bias; user confirmed. — Verified
- **U12 shape-fallback toast** — `928f84f`: `menu_toast(UI_RES_FALLBACK)` beside the log. Built and installed; the toast
  was not observed on the 16:9 install. — Claimed
- **Right-pane selector** — `8e1e1b5`: multi-value lists open in the description pane; user confirmed. — Verified
- **Gates** — `tests/settings_doc_check.py` 499 names / 0 problems; `tools/menu_map.py --check` matches. — Verified

### In flight

- **M1 durability numbers** — probe (`runtime/m1_wear.c`), read cache, overlay (`m1_durability_draw`), QOL row,
  cfg tables all built; **the 1.2.1 `ScreenMgr` scan is a false positive** (`sm 0x70041da238`, `n=462612`,
  `arr=0x7000070104`), so the strip query bails and nothing draws. Stopped at the scan. Remaining: the real 1.2.1 slot
  or a tighter signature, or the 1.4.3 test (the slot is known there), then the name-pane/slot matching and the gate.
  — Verified (the log)
- **M10 shield surfing** — the probe-only surf run logged 405 reads, **0 wear events**: the surf's shield drain is not
  `main+0x1B73A14`, so `native_durability` does **not** cover surf wear. Stopped at the wear half; the drag is untouched.
  — Verified
- **M11 Descend** — mechanics researched (Ultimate Ascend: a static exefs patch of the game's Ascend; L3 toggles
  Descend; red→green marker; A travels; exit preview A drop/B return; Depths prompt). Primitives: `player_pos` at
  `+0x2b4`, `rt_call`. No code yet; the downward target-search probe is the next step. — Verified
- **v1.3.1 not cut** — the done quick wins (U8/U9/U12, dropdown, selector) are committed on `main` (`8e1e1b5`) but not
  released. — Verified

### Open

- M1's 1.2.1 `ScreenMgr` slot — closes when `m1 strip`/`m1 draw` log a sensible slot/count under the item name.
- M10's surf drain site — closes when a watchpoint on the shield's count catches the decrement during a surf.
- M11's target search — closes when a downward probe log agrees with the mod (flat exit → full green; no cavity → Depths).
- U12's toast — closes when observed on a non-16:9 shape (or `output_res` 3440x1440) with the log's line.
- RT — the 1.3 tracer is the documented broken state; P0 re-baseline first.

## Guardrails

- Never write `D:\TOTK RECOMP` (`Test-Path 'D:\TOTK RECOMP'` — if it exists, treat it as read-only); `D:\` root is not
  writable — zips/work go under `D:\totk-*-work` or `D:\TotK-Setup-*`.
- Test on `D:\TOTK RECOMP Gemini` (1.2.1) and `F:\TOTK RECOMP 1.4.3`; never rebuild those in place.
- Push only to `sloppy`; never force-push `main`. Docs live in `C:\Users\Ryan\Downloads\gemini thoughts`.
- Locked: the one-line base (0.5.2-rc2 merge); `VERSION` = 1.3; every feature off by default; one commit per item.
- No secrets/keys/credentials in this file, commands or the kickoff.

## Next actions

1. **Cut v1.3.1** with the done quick wins — Done when: the release asset exists and `--prove v2`/`v3` pass — Files:
   `tools/make_custom_setup.py`, `VERSION`, the release notes.
2. **M1 finish** — Done when: the log shows `m1 strip`/`m1 draw` with the selected slot's count under the name, the
   count drains, and off restores the stock strip — Files: `runtime/menu_cursor.c`, `runtime/ui/menu.cpp`.
3. **M10 wear hunt** — Done when: a watchpoint on the shield's count (from the `m1 read` cache) catches the drain site,
   then the gate (no wear while surfing, off takes it) — Files: `runtime/m1_wear.c`, the patch sets.
4. **M11 target search** — Done when: a downward probe logs the target and the full-green condition without moving the
   player, matching the mod — Files: new `runtime/descend*.c`, the patch set.
5. **Phase 3 rest** — U5, U6, U1/U3, U13 — Done when: each ships with its gate (U5 three-for-three, U6 re-attach,
   U1 time moves, U3 scheduled moon suppressed, U13 per-channel A/B) — Files: the plan's Phase 3.
6. **Phase 2** — M13, U14/U10/U7, the long play session, the RecompLauncher pass — Done when: M13's eight cheats
   toggled on/off with 0 validation errors, and the long session and the launcher pass are recorded — Files: the plan's
   Phase 2.

## Traps and rejected paths

- `m1 wear: 0` during a surf → the surf drain is not the weapon wear site → find the shield's own drain; the
  `native_durability` set and the `m1_wear` probe share sites, so the cheat overrides the probe (run the probe alone).
- `m1 strip scan: n=462612 arr=0x7000070104` → the 1.2.1 `screen_mgr` scan found a lookalike (any object with a main
  vtable + readable BoxMgr) → tighten the signature or use the known 1.4.3 slot; do not trust the scan's first hit.
- `FATAL: cfg: TOTK_DURABILITY_NUMBERS has no row in the settings table` → a new key read via `cfg_bool` before its
  `known[]`/`metas[]`/`sections[]` rows exist → add all three rows (and prefer `cfg_get` for early reads).
- `resolution.c: use of undeclared identifier 'UI_RES_FALLBACK'` → the C file included the C++ `menu.h` → include
  `ui_text.h` and declare `menu_toast` in `host.h`.
- Build stops on a stale `D:\TotK-Setup-*` (VERSION `a1371fa`, `--make-runtime-lib` exit 1) → delete the setup and the
  work dir, rebuild clean.
- The M1's wear site is the **weapon** wear path; the surf's shield uses another one — do not assume one durability hook.
- Rejected: the 1.4.3-only `screen_mgr` on 1.2.1 (returns 0); the host-side teleport for M11 (the mod's own shape is a
  static code patch of the game's Ascend — retry only if the search cannot be patched).
- The `opt_slider` → `opt_choice_list` change removed the free slider; the LOD bias is a 9-value list now.

## Commands

```powershell
# orientation
cd C:\Users\Ryan\.gemini\antigravity\scratch\totk-pc-recomp
git log --oneline -5; git status --short; Get-Content VERSION
Get-Content 'C:\Users\Ryan\Downloads\gemini thoughts\PLAN-ADDITIONS.md'

# verification
& 'D:\TotK-Setup-merged\python\python.exe' tests\settings_doc_check.py
& 'D:\TotK-Setup-merged\python\python.exe' tools\menu_map.py --check docs\settings-menu.md
Get-Content 'D:\TOTK RECOMP Gemini\totk-install.json' | Select-String release

# run / test (1.2.1)
& 'D:\TotK-Setup-merged\python\python.exe' recomp\gen.py --exefs 'D:\TOTK RECOMP Gemini\exefs' --out 'D:\totk-052-work\gen-m1-v121' --patches recomp\patches-v121.txt
& 'D:\TotK-Setup-merged\python\python.exe' tools\make_custom_setup.py --base 'D:\TotK-Setup-0.5.2-rc2\TotK-Setup-0.5.2-rc2-windows' --out 'D:\TotK-Setup-<name>' --gen 'D:\totk-052-work\gen-m1-v121' --version-tag v121 --work 'D:\totk-<name>-work'
cd 'D:\TotK-Setup-<name>'; & '.\python\python.exe' -m installer --dest 'D:\TOTK RECOMP Gemini'
cd 'D:\TOTK RECOMP Gemini'; $env:TOTK_M1_WEAR='1'; $env:TOTK_M1_DURABILITY_LOG='1'; Start-Process .\totk.exe
```

## Kickoff message

```text
Continue the SLOPPY ADDITIONS plan for the TotK PC recomp fork.
Read C:\Users\Ryan\.gemini\antigravity\scratch\totk-pc-recomp\HANDOVER.md first, then
C:\Users\Ryan\Downloads\gemini thoughts\PLAN-ADDITIONS.md and M1-M10-PROGRESS.md.
State: v1.3 released; U8/U9/U12 done; M1 paused on the 1.2.1 ScreenMgr scan; M10's surf wear is a hunt; M11 Descend
researched (Ultimate Ascend mechanics).
Start with: cut v1.3.1 from main (the done quick wins), then fix M1's 1.2.1 screen slot.
Constraints: never write D:\TOTK RECOMP; push only sloppy; never force-push main; every feature off by default.
```
