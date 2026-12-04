#!/usr/bin/env python3
"""Estimate this fork's GPU cost on another card, in three scenarios and without MSAA.

The costs come from the in-game profiler's breakdown of one frame of the cave test scene on an RTX 4090 at native
3840x2160 (8.29 Mpx), where the parts sum to the measured GPU total of 20.70 ms:

    base game 5.30 | MSAA 4x 8.52 | SSR+SSGI 3.68 | hardware RT 1.59 | XeGTAO 0.97 | SMAA/colour/present 0.56

Three scenarios, because those are the choices a player actually makes:

    base   the original recomp's own GPU work, every fork option off
    rt     base + hardware ray tracing
    mix    base + the other techniques (SSR/SSGI, XeGTAO, SMAA, colour grading), RT off

MSAA is deliberately not modelled: at 8.52 ms it is 56 % of the custom GPU cost and it would dominate every number here,
its cost is not linear in samples across cards, and the estimate is more useful without it. Its measured figures are in
docs/performance.md.

Costs scale with pixels drawn (a render scale counts squared) and with the card's relative throughput:

    gpu_ms = ( base_ms + sum(option_ms) ) * pixels / 8.29 Mpx / card_factor

What this does NOT give is a frame rate: a frame is GPU work plus CPU, uploads, present and fence waits, and the two do
not overlap in this port, so a frame is longer than its GPU time. The measured whole-frame captures are in
docs/performance.md; the numbers here are the part a GPU choice changes.

Usage:
    python tools/perf_estimate.py                       # base / rt / mix, 4K, 4090
    python tools/perf_estimate.py --card 3080 --res 1440
    python tools/perf_estimate.py --res 1440 --table     # every card, all three scenarios
    python tools/perf_estimate.py --factor 0.55           # your own throughput instead of the card table
"""
import argparse
import sys

PIXELS_REF = 3840 * 2160
BASE_GPU_MS = 5.30
OPTIONS_MS = {
    'rt': 1.59,               # hardware ray tracing: sun shadows and RTAO
    'ssr': 3.68 / 2,          # SSR + SSGI are 3.68 ms together, at half resolution
    'gi': 3.68 / 2,
    'ao': 0.97,               # XeGTAO, full resolution
    'post': 0.56,             # SMAA 1x, colour grading, present
}
SCENARIOS = {
    'base': {},
    'rt': {'rt': True},
    'mix': {'ssr': True, 'gi': True, 'ao': True, 'post': True},
    'rt+mix': {'rt': True, 'ssr': True, 'gi': True, 'ao': True, 'post': True},
}

# Approximate 4K raster throughput relative to an RTX 4090, for the estimate only. Replace it with your own number: read
# the profiler's GPU ms (F10 overlay, pipeline view; Alt+F10 exports a CSV) and divide.
CARDS = {
    '4090': 1.00, '4080-s': 0.73, '4080': 0.70, '7900-xtx': 0.72, '4070-ti-s': 0.60, '3090': 0.58,
    '4070-s': 0.52, '3080': 0.47, '7800-xt': 0.45, '4070': 0.44, '3070': 0.38, '4060-ti': 0.30,
    '3060': 0.22, 'steam-deck': 0.05,
}
RES = {'2160': (3840, 2160), '1440': (2560, 1440), '1080': (1920, 1080), '720': (1280, 720)}


def estimate(scenario='base', res='2160', scale=1.0, factor=1.0, base_ms=BASE_GPU_MS):
    w, h = RES[res] if isinstance(res, str) else res
    k = (w * h) * (scale ** 2) / PIXELS_REF
    on = SCENARIOS[scenario]
    gpu = base_ms * k
    for name, ms in OPTIONS_MS.items():
        if on.get(name):
            gpu += ms * k
    return gpu / factor


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--card', default='4090', choices=sorted(CARDS))
    ap.add_argument('--factor', type=float, help='your own relative throughput, overrides --card')
    ap.add_argument('--res', default='2160', choices=sorted(RES))
    ap.add_argument('--scale', type=float, default=1.0, help='render scale, e.g. 0.83 for 83 %%')
    ap.add_argument('--table', action='store_true', help='every card, all three scenarios')
    a = ap.parse_args()

    factor = a.factor if a.factor else CARDS[a.card]
    who = ('%.2f of an RTX 4090' % factor) if a.factor else ('RTX ' + a.card if a.card not in ('7900-xtx', '7800-xt')
                                                           else 'RX ' + a.card.upper())
    print('GPU cost only. Fitted to the cave test scene profile at 3840x2160 on an RTX 4090; %s is %.2f of it.'
          % (who, factor))
    print('Resolution %sp, render scale %.0f %%. MSAA is not modelled (see docs/performance.md).\n'
          % (a.res, a.scale * 100))

    if a.table:
        print('  %-12s %8s %8s %8s %8s' % ('card', 'base', 'rt', 'mix', 'rt+mix'))
        for name in sorted(CARDS, key=CARDS.get, reverse=True):
            row = [1000.0 / estimate(s, res=a.res, scale=a.scale, factor=CARDS[name]) for s in ('base', 'rt', 'mix', 'rt+mix')]
            print('  %-12s %8.0f %8.0f %8.0f %8.0f' % (name, *row))
        print('\n  fps the GPU work alone allows at this resolution and render scale; the frame rate you see is lower where')
        print('  the CPU or the present path is the limit (docs/performance.md).')
        return 0

    print('  %-34s %10s %9s' % ('scenario', 'fps', 'GPU ms'))
    for name in ('base', 'rt', 'mix', 'rt+mix'):
        ms = estimate(name, res=a.res, scale=a.scale, factor=factor)
        fps = 1000.0 / ms
        print('  %-34s %10.0f %9.2f' % ((name + ' (' + ('every option off' if name == 'base' else
                                                         'hardware RT' if name == 'rt' else
                                                         'other techniques' if name == 'mix' else 'everything but MSAA') + ')'),
                                        fps, ms))
    print('\n  These are the rates the GPU work allows. A frame also carries CPU, uploads, present and fence waits, and the')
    print('  port does not overlap them with GPU work, so the rate you see is lower whenever those are the limit. The')
    print('  measured captures in docs/performance.md show both ends of that: 174 fps with ray tracing alone, 25.3 with the')
    print('  full feature stack.')
    return 0


if __name__ == '__main__':
    sys.exit(main())
