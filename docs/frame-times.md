# Performance: the recomp, ray tracing, and the other techniques

Three scenarios, because those are the choices a player actually makes: **the original recomp** with every fork option off,
**hardware ray tracing** on top of it, and **the other techniques** (screen-space reflections and GI, XeGTAO, SMAA, colour
grading) with ray tracing off.

> [!NOTE]
> The ray tracing figures below come from the earlier 0.5.1 measurement. The 1.59 ms cost belongs to that
> profiled frame. Hardware ray tracing is experimental and off by default; a measurement of December 2026 is in the
> [graphics suite](graphics-suite.md#hardware-ray-tracing-experimental).
> For the more recent ZGW measurements see the [release comparison](../README.md#performance).

The costs are the in-game profiler's breakdown of **one frame** of the cave test scene on an RTX 4090 at native 3840×2160.
They add up to that frame's measured GPU total of 20.70 ms, so the profile is internally consistent:

| Part | GPU ms |
|---|---:|
| The original recomp's own draw | 5.30 |
| Hardware ray tracing | 1.59 |
| SSR + SSGI (half resolution) | 3.68 |
| XeGTAO (full resolution) | 0.97 |
| SMAA, colour grading, present | 0.56 |
| Hardware MSAA 4× — **excluded from every estimate below** | 8.52 |

**MSAA is left out deliberately.** At 8.52 ms it is 56 % of the custom GPU cost and would swamp every number here, and its
cost does not scale linearly in samples across cards. Its measured cost is in the table above; the estimates are built
without it.

## The three scenarios at 3840×2160

| Scenario | GPU ms | What it adds | GPU work alone would allow |
|---|---:|---|---:|
| **Original recomp**, every option off | **5.30** | — | 189 fps |
| **Ray tracing** | **6.89** | +1.59 ms (+30 %) | 145 fps |
| **Other techniques** (SSR/SSGI, AO, SMAA, colour) | **10.51** | +5.21 ms (+98 %) | 95 fps |
| Ray tracing plus those techniques | 12.10 | +6.80 ms (+128 %) | 83 fps |

The ordering is the point: **ray tracing is the cheapest option in the fork**, a third of what the screen-space techniques
add together, which is what makes it worth building on. The mix is the expensive one.

## What a GPU does to it

`gpu_ms = (5.30 + the option costs) × pixels / 8.29 Mpx / card_factor`. The card factors are approximate 4K raster
throughput relative to an RTX 4090; they are the weakest input here, and how to replace them with a measurement of your own
card is at the bottom.

`python tools/perf_estimate.py --table` — ms of GPU work per frame at 4K:

| Card | Base recomp | + RT | + other techniques | Everything but MSAA |
|---|---:|---:|---:|---:|
| RTX 4090 | 5.3 | 6.9 | 10.5 | 12.1 |
| RTX 4080 Super | 7.3 | 9.4 | 14.4 | 16.6 |
| RX 7900 XTX | 7.4 | 9.6 | 14.6 | 16.8 |
| RTX 4080 | 7.6 | 9.8 | 15.0 | 17.3 |
| RTX 4070 Ti Super | 8.8 | 11.5 | 17.5 | 20.2 |
| RTX 3090 | 9.1 | 11.9 | 18.1 | 20.9 |
| RTX 4070 Super | 10.2 | 13.2 | 20.2 | 23.3 |
| RTX 3080 | 11.3 | 14.7 | 22.4 | 25.7 |
| RX 7800 XT | 11.8 | 15.3 | 23.4 | 26.9 |
| RTX 4070 | 12.0 | 15.7 | 23.9 | 27.5 |
| RTX 3070 | 13.9 | 18.1 | 27.7 | 31.8 |
| RTX 4060 Ti | 17.7 | 23.0 | 35.0 | 40.3 |
| RTX 3060 | 24.1 | 31.3 | 47.8 | 55.0 |
| Steam Deck | 106.0 | 137.8 | 210.2 | 242.0 |

At 1440p the same GPU work costs **0.44×** (2560×1440 is 44 % of the pixels), and 1080p **0.25×**:

| Card | Resolution | Base recomp | + RT | + other techniques |
|---|---|---:|---:|---:|
| RTX 3080 | 2160p | 11.3 | 14.7 | 22.4 |
| RTX 3080 | 1440p | 5.0 | 6.5 | 9.9 |
| RTX 4070 | 1440p | 5.3 | 7.0 | 10.6 |
| RTX 3060 | 1440p | 10.7 | 13.9 | 21.3 |

A render scale of 83 % is 0.69× the pixels, so on a 3080 at 1440p the mix becomes 6.9 ms instead of 9.9.

## These are GPU times, and a frame is longer

A frame in this port is **its GPU work plus CPU, uploads, present and fence waits**, and the two do not overlap. The
whole-frame captures of *separate runs* show it: the profiled frame's own GPU work was 20.7 ms while the capture it came
from took 39.5 ms, so roughly half of that frame was not GPU work at all.

That also means these numbers do not turn into a frame rate by division. They turn into one when the GPU is the limit; on
a machine where the CPU is, a faster card buys little and the base recomp row is what you actually get. The honest reading
of the table is *relative*: it is how much each scenario adds to the GPU side of the frame, and how a card or a resolution
scales it.

The whole-frame captures, for completeness — four separate runs in different scene states, so they do not compose:

| Configuration | Mean fps | Mean ms | 1 % low ms |
|---|---:|---:|---:|
| Hardware RT alone | 174.0 | 5.75 | 17.0 |
| 4× hardware MSAA | 52.3 | 19.1 | 82.0 |
| 8× MSAA + supersample shading | 33.6 | 29.8 | 256.4 |
| 4× MSAA with the full feature stack | 25.3 | 39.5 | 120.5 |

## Use your own card's number

1. Turn on the **pipeline profiler**: `TOTK_PERF_OVERLAY=pipeline`, or the *Performance overlay* row on *Graphics › Frame rate*.
2. Read its total GPU ms at a resolution you care about, at 4K where the reference is: `card_factor = 20.70 / your_gpu_ms`.
3. `python tools/perf_estimate.py --factor <that>`.

`Alt+F10` exports that profile as a CSV, so comparing two cards can be two files rather than a disagreement.

## What this page does not say

- **One scene.** A cave, chosen because it is heavy on the screen-space work. A grass field will differ, most of all for
  XeGTAO and SSR.
- **One capture per figure**, and the whole-frame runs above are visibly not from the same scene state as each other. The
  three scenarios are built from the profile whose parts sum, not from those runs.
- **MSAA is not in the model** by choice; 4× measured 8.52 ms, and 8× with supersampling was the slowest configuration
  captured (3.9 fps at the 1 % low).
- **No 1 % lows.** Nothing here predicts stutter, and the 1 % lows in the tables above show why that matters.
- **Card factors are approximate.** They carry the most error of anything on this page.
