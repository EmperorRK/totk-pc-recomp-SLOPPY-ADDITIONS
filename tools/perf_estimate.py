#!/usr/bin/env python3
"""Estimate this fork's frame time on other GPUs, from the measurements in docs/performance.md.

The model is fitted to one instrumented frame of the cave test scene on an RTX 4090 at native 3840x2160 (8.29 Mpx):

    GPU  20.70 ms  = base game 5.30 + MSAA 4x 8.52 + SSR/SSGI 3.68 + hardware RT 1.59 + XeGTAO 0.97 + post 0.56
    other 18.80 ms = the frame minus its GPU time: CPU, uploads, present and fence waits. Measured, not modelled.

Costs scale with pixels drawn (a render scale counts squared) and with the card's relative throughput; the non-GPU part
does not scale with the card. The frame is GPU time plus non-GPU time because the port does not overlap them (the
full-stack capture was 39.5 ms = 20.7 + 18.8, which is how both parts are known).

Usage:
    python tools/perf_estimate.py                     # a few worked configurations on a 4090 at 4K
    python tools/perf_estimate.py --card 3080 --res 1440 --msaa 4 --all
    python tools/perf_estimate.py --table               # the same options across the card list
    python tools/perf_estimate.py --factor 0.55         # your own measurement instead of the card table

Every number is an estimate with assumptions; --help-model prints them.
"""
import argparse
import sys

# Fitted to the profiled frame; see docs/performance.md.
PIXELS_REF = 3840 * 2160
BASE_GPU_MS = 5.30        # the game's own GPU work at 4K on the reference card
NON_GPU_MS = 18.80        # measured frame minus measured GPU time, on the reference machine
MSAA_MS_4X = 8.52         # 4 samples; costs are linear in samples through the origin
OPTIONS_MS = {            # at 4K, full resolution unless noted
    'ssr': 3.68 / 2,      # SSR + SSGI together are 3.68 ms, at half resolution
    'gi': 3.68 / 2,
    'rt': 1.59,
    'ao': 0.97,
    'post': 0.56,         # SMAA, colour grading and present
}

# Approximate 4K raster throughput relative to an RTX 4090, for the estimate only. Replace with your own number: run the
# profiler (F10 overlay, pipeline view, Alt+F10 exports a CSV) and divide its GPU ms by the 20.70 ms above.
CARDS = {
    '4090': 1.00, '4080-s': 0.73, '4080': 0.70, '7900-xtx': 0.72, '4070-ti-s': 0.60, '3090': 0.58,
    '4070-s': 0.52, '3080': 0.47, '7800-xt': 0.45, '4070': 0.44, '3070': 0.38, '4060-ti': 0.30,
    '3060': 0.22, 'steam-deck': 0.05,
}

RES = {'2160': (3840, 2160), '1440': (2560, 1440), '1080': (1920, 1080), '720': (1280, 720)}


def estimate(res='2160', scale=1.0, msaa=0, ssr=False, gi=False, rt=False, ao=False, post=True,
             factor=1.0, cpu_ms=NON_GPU_MS):
    w, h = RES[res] if isinstance(res, str) else res
    pixels = (w * h) * (scale ** 2)
    k = pixels / PIXELS_REF
    gpu = BASE_GPU_MS * k
    parts = {'base': BASE_GPU_MS * k}
    if msaa:
        parts['msaa'] = MSAA_MS_4X * (msaa / 4.0) * k
    for on, name in ((ssr, 'ssr'), (gi, 'gi'), (rt, 'rt'), (ao, 'ao'), (post, 'post')):
        if on:
            parts[name] = OPTIONS_MS[name] * k
    gpu = sum(parts.values()) / factor
    frame = gpu + cpu_ms
    return {'gpu_ms': gpu, 'frame_ms': frame, 'fps': 1000.0 / frame, 'parts': {k2: v / factor for k2, v in parts.items()}}


def fmt_row(label, r):
    return '  %-46s %7.1f ms  %6.1f fps' % (label, r['frame_ms'], r['fps'])


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--card', default='4090', choices=sorted(CARDS))
    ap.add_argument('--factor', type=float, help='your own relative throughput, overrides --card')
    ap.add_argument('--res', default='2160', choices=sorted(RES))
    ap.add_argument('--scale', type=float, default=1.0, help='render scale, e.g. 0.83 for 83 %%')
    ap.add_argument('--msaa', type=int, default=4, choices=[0, 2, 4, 8])
    ap.add_argument('--no-ssr', action='store_true'); ap.add_argument('--no-gi', action='store_true')
    ap.add_argument('--rt', action='store_true'); ap.add_argument('--ao', action='store_true')
    ap.add_argument('--all', action='store_true', help='turn every option on')
    ap.add_argument('--table', action='store_true', help='the chosen options across the card list')
    ap.add_argument('--help-model', action='store_true')
    a = ap.parse_args()

    if a.help_model:
        print(__doc__)
        return 0

    factor = a.factor if a.factor else CARDS[a.card]
    all_on = a.all
    opts = dict(res=a.res, scale=a.scale, msaa=a.msaa, ssr=(all_on or not a.no_ssr) and all_on,
                gi=(all_on or not a.no_gi) and all_on, rt=all_on or a.rt, ao=all_on or a.ao, post=True,
                cpu_ms=NON_GPU_MS)

    print('Estimated frame time. Fitted to a 3840x2160 cave scene on an RTX 4090, non-GPU part from the same capture.')
    print('Card %s (relative throughput %.2f), %sp, render scale %.0f %%, MSAA %dx\n'
          % (a.card if not a.factor else 'custom', factor, a.res, a.scale * 100, a.msaa))

    if a.table:
        print('  %-16s %10s %10s %10s %10s' % ('card', 'GPU ms', 'frame ms', 'fps', 'vs 4090'))
        for name in sorted(CARDS, key=CARDS.get, reverse=True):
            r = estimate(factor=CARDS[name], **opts)
            print('  %-16s %10.1f %10.1f %10.1f %9.0f%%' % (name, r['gpu_ms'], r['frame_ms'], r['fps'],
                                                            100.0 * CARDS[name]))
        return 0

    configs = [
        ('nothing on', dict(msaa=0, ssr=False, gi=False, rt=False, ao=False)),
        ('4x MSAA', dict(msaa=4, ssr=False, gi=False, rt=False, ao=False)),
        ('hardware RT only', dict(msaa=0, ssr=False, gi=False, rt=True, ao=False)),
        ('XeGTAO only', dict(msaa=0, ssr=False, gi=False, rt=False, ao=True)),
        ('4x MSAA + AO', dict(msaa=4, ssr=False, gi=False, rt=False, ao=True)),
        ('4x MSAA + SSR/SSGI', dict(msaa=4, ssr=True, gi=True, rt=False, ao=False)),
        ('4x MSAA + everything', dict(msaa=4, ssr=True, gi=True, rt=True, ao=True)),
        ('8x MSAA + everything', dict(msaa=8, ssr=True, gi=True, rt=True, ao=True)),
    ]
    print('  %-46s %10s %9s' % ('configuration', 'frame', 'fps'))
    for label, over in configs:
        o = dict(opts)
        o.update(over)
        print(fmt_row(label, estimate(factor=factor, **o)))

    r = estimate(factor=factor, **opts)
    print('\n  GPU part %.1f ms, non-GPU part %.1f ms (the model adds them: the port does not overlap them).'
          % (r['gpu_ms'], NON_GPU_MS))
    print('  Scene-specific: a cave, one capture per configuration, not a benchmark suite.')
    return 0


if __name__ == '__main__':
    sys.exit(main())
