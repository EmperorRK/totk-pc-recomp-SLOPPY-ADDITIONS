# Performance, in frame times

This page gives the fork's cost **in milliseconds per frame** rather than one fps figure, because a frame time is what
tells you whether an option is affordable on your card: 52.3 fps and 19.1 ms are the same measurement, but only the second
can be added to and scaled.

Everything here is fitted to **one instrumented frame** of the cave test scene on an RTX 4090 at native 3840×2160, in the
1.2 release line. It is a scene, not a benchmark suite. `tools/perf_estimate.py` turns these numbers into an estimate for
another card, resolution, render scale or set of options.

## What was measured

Two independent captures, and they disagree in absolute terms — which is itself the most useful finding here:

| Configuration | Mean fps | Mean ms | 1 % low fps | 1 % low ms |
|---|---:|---:|---:|---:|
| No AA (baseline) | not recorded | — | — | — |
| Hardware RT alone | 174.0 | 5.75 | 58.8 | 17.0 |
| 4× hardware MSAA | 52.3 | 19.1 | 12.2 | 82.0 |
| 8× MSAA + supersample shading | 33.6 | 29.8 | 3.9 | 256.4 |
| 4× MSAA + full feature stack | 25.3 | 39.5 | 8.3 | 120.5 |

The profiler's own view of **one** full-stack frame, 20.70 ms of GPU time in total:

| Part | GPU ms | Share of the custom cost |
|---|---:|---:|
| Base game | 5.30 | — |
| Hardware MSAA 4× | 8.52 | 56 % |
| SSR + SSGI (half resolution) | 3.68 | 24 % |
| Hardware RT | 1.59 | 10 % |
| XeGTAO | 0.97 | 6 % |
| SMAA, colour grading, present | 0.56 | 4 % |
| **Total** | **20.70** | |

The parts add up to the total, so the profile is internally consistent — and it is **15.3 ms of custom work on top of
5.3 ms of game**.

## The finding: the 4090 run is not GPU-bound

The full-stack capture took **39.5 ms** end to end, while its GPU work was **20.7 ms**. The remaining **18.8 ms is not GPU
work**: CPU, uploads, present and fence waits. The port adds them rather than overlapping them, and 20.7 + 18.8 = 39.5
reproduces the measurement exactly.

Two consequences that a single fps figure hides:

- **On this machine the frame is CPU-bound.** The same options with a faster CPU would give about 20.7 ms (48 fps); the
  measured 25.3 fps is the shared 18.8 ms, not the graphics.
- **A weaker GPU adds to a frame time that already contains a fixed cost.** Halving the GPU throughput moves a full-stack
  4K frame from 39.4 to 60.1 ms, not from 25 to 13 fps.

## Estimate for another card

```
frame_ms ≈ ( base_gpu_ms + Σ option_ms ) / card_factor  +  non_gpu_ms

base_gpu_ms = 5.30 ms at 3840×2160      (scale by pixels / 8.29 Mpx; a render scale counts squared)
non_gpu_ms  = 18.80 ms, measured, and it does not scale with the card
card_factor = the card's throughput relative to an RTX 4090 (table below, or your own measurement)
```

Option costs at 4K, from the profile above: MSAA **8.52 ms at 4×** (linear in samples), SSR + SSGI **3.68 ms** together,
hardware RT **1.59 ms**, XeGTAO **0.97 ms**, SMAA/colour/present **0.56 ms**.

Model check: 4× MSAA + everything on a 4090 at 4K predicts **39.4 ms / 25.4 fps**; the capture was **39.5 ms / 25.3 fps**.

`python tools/perf_estimate.py --all --msaa 4 --table` — full stack, 4K, every card in the list:

| Card | Relative throughput | GPU ms | Frame ms | fps |
|---|---:|---:|---:|---:|
| RTX 4090 | 100 % | 20.6 | 39.4 | 25.4 |
| RTX 4080 Super | 73 % | 28.2 | 47.0 | 21.3 |
| RX 7900 XTX | 72 % | 28.6 | 47.4 | 21.1 |
| RTX 4080 | 70 % | 29.5 | 48.3 | 20.7 |
| RTX 4070 Ti Super | 60 % | 34.4 | 53.2 | 18.8 |
| RTX 3090 | 58 % | 35.6 | 54.4 | 18.4 |
| RTX 3080 | 47 % | 43.9 | 62.7 | 16.0 |
| RX 7800 XT | 45 % | 45.8 | 64.6 | 15.5 |
| RTX 4070 | 44 % | 46.9 | 65.7 | 15.2 |
| RTX 3070 | 38 % | 54.3 | 73.1 | 13.7 |
| RTX 4060 Ti | 30 % | 68.7 | 87.5 | 11.4 |
| RTX 3060 | 22 % | 93.7 | 112.5 | 8.9 |
| Steam Deck | 5 % | 412.4 | 431.2 | 2.3 |

Resolution buys more than a card does on the GPU side, because that side scales with pixels while the 18.8 ms does not:

| Card | Resolution | GPU ms | Frame ms | fps |
|---|---|---:|---:|---:|
| 3080 | 2160p | 43.9 | 62.7 | 16.0 |
| 3080 | 1440p | 19.5 | 38.3 | 26.1 |
| 4070 | 1440p | 20.8 | 39.6 | 25.2 |
| 3060 | 1440p | 41.7 | 60.5 | 16.5 |

A render scale of 83 % is 0.69× the pixels: on a 3080 at 1440p that is 13.3 + 18.8 = 32.1 ms (31 fps) with 4× MSAA and
everything else on.

## Make it your own number in two minutes

The card table above is an approximation, and the one thing worth replacing with your own data is `card_factor`:

1. Turn on the **pipeline profiler** — `TOTK_PERF_OVERLAY=pipeline`, or the *Performance overlay* row on the Screen tab —
   and stand where the frame is representative for you.
2. Read its total GPU ms, then `card_factor = 20.70 / your_gpu_ms`.
3. `python tools/perf_estimate.py --factor <that> --all --msaa 4`.

`Alt+F10` exports the same profile as a CSV, so a comparison between two cards can be a pair of files rather than an
argument.

## What this page does not say

- **One scene, one capture per configuration.** A cave with a lot of screen-space work; a field full of grass will differ,
  especially for XeGTAO and SSR.
- **The baseline is missing.** The "no AA" row of the capture was recorded as the baseline without a number, so the table
  starts from the options.
- **MSAA is modelled as linear in samples** through the 4× measurement. If 8× costs less than twice 4× on your card, the
  estimate is pessimistic for 8×.
- **The card factors are approximate 4K raster ratios**, not measurements of this port. They are the weakest input here;
  replace them with step 1–3 above whenever it matters.
- **The 1 % lows are not modelled.** They are in the first table because they are worth knowing — 8× MSAA + supersampling
  hit 3.9 fps — but nothing here predicts them.
