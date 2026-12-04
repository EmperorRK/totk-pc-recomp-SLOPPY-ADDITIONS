# Performance: the recomp, ray tracing, and the other techniques

Frame rates, three ways: **the original recomp** with every fork option off, **hardware ray tracing** on top of it, and
**the other techniques** (screen-space reflections and GI, XeGTAO, SMAA, colour grading) with ray tracing off.

The numbers come from the in-game profiler's own cost of one frame of the cave test scene on an RTX 4090 at native
3840×2160. Those parts add up to that frame's measured 20.70 ms of GPU work, so the profile is internally consistent:

| Part | GPU ms |
|---|---:|
| The original recomp's own draw | 5.30 |
| Hardware ray tracing | 1.59 |
| SSR + SSGI (half resolution) | 3.68 |
| XeGTAO (full resolution) | 0.97 |
| SMAA, colour grading, present | 0.56 |
| Hardware MSAA 4× — **excluded from the scenarios below** | 8.52 |

**MSAA is left out on purpose.** At 8.52 ms it is 56 % of the custom GPU cost, it would swamp every figure here, and its
cost is not linear in samples across cards. Its measurement is in the table above and nowhere else.

## The three scenarios at 3840×2160

| Scenario | fps | Frame budget it uses | GPU ms |
|---|---:|---|---:|
| **The original recomp**, every option off | **189 fps** | — | 5.30 |
| **Ray tracing** | **145 fps** | +1.59 ms, one third of the screen-space set | 6.89 |
| **The other techniques** (SSR/SSGI, AO, SMAA, colour) | **95 fps** | +5.21 ms, twice the base draw | 10.51 |
| Ray tracing plus those techniques | 83 fps | +6.80 ms | 12.10 |

**Ray tracing is the cheapest option in the fork** — it costs a third of what the screen-space techniques add together,
which is the argument for building on it. The "other techniques" mix is the expensive one, not RT.

## What a card does to it

`fps = 1000 / ( (5.30 + option costs) × pixels / 8.29 Mpx / card_factor )`, where the card factors are approximate 4K raster
throughput relative to an RTX 4090 — the weakest input on this page, and how to replace them is at the bottom.

`python tools/perf_estimate.py --table` — fps at 4K:

| Card | Base recomp | + RT | + other techniques | Everything but MSAA |
|---|---:|---:|---:|---:|
| RTX 4090 | 189 | 145 | 95 | 83 |
| RTX 4080 Super | 138 | 106 | 69 | 60 |
| RX 7900 XTX | 136 | 104 | 69 | 60 |
| RTX 4080 | 132 | 102 | 67 | 58 |
| RTX 4070 Ti Super | 113 | 87 | 57 | 50 |
| RTX 3090 | 109 | 84 | 55 | 48 |
| RTX 4070 Super | 98 | 75 | 49 | 43 |
| RTX 3080 | 89 | 68 | 45 | 39 |
| RX 7800 XT | 85 | 65 | 43 | 37 |
| RTX 4070 | 83 | 64 | 42 | 36 |
| RTX 3070 | 72 | 55 | 36 | 31 |
| RTX 4060 Ti | 57 | 44 | 29 | 25 |
| RTX 3060 | 42 | 32 | 21 | 18 |
| Steam Deck | 9 | 7 | 5 | 4 |

At 1440p the GPU work is 0.44× the 4K work (2560×1440 is 44 % of the pixels) and at 1080p 0.25×, so:

| Card | Resolution | Base recomp | + RT | + other techniques |
|---|---|---:|---:|---:|
| RTX 3080 | 2160p | 89 | 68 | 45 |
| RTX 3080 | 1440p | **200** | **153** | **101** |
| RTX 4070 | 1440p | 187 | 144 | 94 |
| RTX 3060 | 1440p | 93 | 72 | 47 |
| RTX 3060 | 1080p | 166 | 128 | 84 |

A render scale of 83 % is 0.69× the pixels: on a 3080 at 1440p the mix goes from 101 fps to about 146 fps.

## These are the frame rates the GPU allows

A frame is more than its GPU work: CPU, uploads, present and fence waits add to it, and this port does not overlap them, so
the rate you see is lower whenever those are the limit. The measured whole-frame captures show both ends — **174 fps with
ray tracing alone**, **25.3 fps with the full feature stack** — and they are four separate runs in different scene states,
so they do not compose:

| Configuration | Mean fps | Mean ms | 1 % low ms |
|---|---:|---:|---:|
| Hardware RT alone | 174.0 | 5.75 | 17.0 |
| 4× hardware MSAA | 52.3 | 19.1 | 82.0 |
| 8× MSAA + supersample shading | 33.6 | 29.8 | 256.4 |
| 4× MSAA with the full feature stack | 25.3 | 39.5 | 120.5 |

The useful conclusion from those two tables together: on a machine with a strong GPU, the **base recomp and ray tracing are
cheap** — the captures reached 174 fps — and the frame rate falls away once MSAA and the screen-space set are stacked on
top. If your frame rate is far below the fps column for a scenario, the limit is not the option you just enabled.

## Use your own card's number

1. Turn on the **pipeline profiler**: `TOTK_PERF_OVERLAY=pipeline`, or the *Performance overlay* row on the Screen tab.
2. Read its total GPU ms at 4K: `card_factor = 20.70 / your_gpu_ms`.
3. `python tools/perf_estimate.py --factor <that>`.

`Alt+F10` exports the same profile as a CSV, so comparing two cards can be two files.

## What this page does not say

- **One scene.** A cave, heavy on the screen-space work. A grass field will differ most for XeGTAO and SSR.
- **One capture per figure**, and the whole-frame runs are not from the same scene state as each other — the three
  scenarios are built from the profile whose parts sum, not from those runs.
- **MSAA is not in the scenarios** by choice; 4× measured 8.52 ms, and 8× with supersampling was the slowest configuration
  captured (3.9 fps at the 1 % low).
- **No 1 % lows are predicted.** Nothing here models stutter.
- **Card factors are approximate**; they carry the most error of anything here.
