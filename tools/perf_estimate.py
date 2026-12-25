"""What does the graphics card need for a frame, on another card and at another size? A rough answer from one measurement.

    python tools/perf_estimate.py [--card NAME | --factor F] [--res 2160|1440|1080|720] [--scale S] [--table]

The measurement is the profiler's split of one frame of the cave test scene, on an RTX 4090 at 3840x2160. Each part is
taken to grow with the pixels drawn and to shrink with the speed of the card. MSAA is left out: its cost does not follow
the pixels from card to card, and it would hide all the rest. The result is time of the graphics card, not a frame
rate: a frame also holds work of the processor, uploads and waits. docs/frame-times.md has the tables and tells how to
put in a number of your own card.
"""
import argparse

MEASURED_PIXELS = 3840 * 2160
GAME = 5.30                                                  # ms: the port with every extra off
RAY_TRACING = 1.59                                           # sun shadows and ambient occlusion by hardware
SCREEN_SPACE = {'SSR and SSGI': 3.68, 'XeGTAO': 0.97, 'SMAA, colours and present': 0.56}
OTHERS = sum(SCREEN_SPACE.values())

COLUMNS = {                                                  # name: (what it is, ms measured)
    'base': ('every extra off', GAME),
    'rt': ('hardware ray tracing', GAME + RAY_TRACING),
    'mix': ('the screen-space techniques', GAME + OTHERS),
    'rt+mix': ('everything but MSAA', GAME + RAY_TRACING + OTHERS),
}

# Speed at 4K without ray tracing against an RTX 4090. Rough figures, the weakest part of the estimate.
CARDS = {
    '4090': 1.00, '4080-s': 0.73, '7900-xtx': 0.72, '4080': 0.70, '4070-ti-s': 0.60, '3090': 0.58, '4070-s': 0.52,
    '3080': 0.47, '7800-xt': 0.45, '4070': 0.44, '3070': 0.38, '4060-ti': 0.30, '3060': 0.22, 'steam-deck': 0.05,
}
WIDTHS = {'2160': 3840, '1440': 2560, '1080': 1920, '720': 1280}


def estimate(column, res='2160', scale=1.0, factor=1.0):
    """Milliseconds of the graphics card for one frame."""
    pixels = WIDTHS[res] * int(res) * scale ** 2
    return COLUMNS[column][1] * pixels / MEASURED_PIXELS / factor


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    speed = ap.add_mutually_exclusive_group()
    speed.add_argument('--card', choices=CARDS, default='4090')
    speed.add_argument('--factor', type=float, help='speed of your card against an RTX 4090, 1 is as fast')
    ap.add_argument('--res', choices=WIDTHS, default='2160', help='lines of the picture')
    ap.add_argument('--scale', type=float, default=1.0, help='render scale, 0.83 for 83 %%')
    ap.add_argument('--table', action='store_true', help='all cards')
    a = ap.parse_args()
    if a.scale <= 0 or a.factor is not None and a.factor <= 0:
        ap.error('--scale and --factor have to be above 0')

    print(f'Milliseconds of the graphics card for a frame at {a.res}p, render scale {a.scale:.0%}, without MSAA')
    if a.table:
        print(f'{"card":12}' + ''.join(f'{name:>9}' for name in COLUMNS))
        for card, factor in CARDS.items():
            print(f'{card:12}' + ''.join(f'{estimate(name, a.res, a.scale, factor):9.1f}' for name in COLUMNS))
        return
    factor = a.factor or CARDS[a.card]
    print(f'on a card with {factor:.2f} of the speed of an RTX 4090')
    for name, (what, _) in COLUMNS.items():
        ms = estimate(name, a.res, a.scale, factor)
        print(f'  {name:8}{what:30}{ms:8.2f} ms   at most {1000 / ms:.0f} fps')


if __name__ == '__main__':
    main()
