"""Shows a dump of the flight recorder (TOTK_FLIGHT, runtime/flight.c): which frames were slow, what they waited for,
which counts were unusual, and the thumbnails around the moment on one sheet.

    python tools/flight_view.py build/flight/<date>-<time>-f<frame> [--around FRAME] [--span 48] [--cols 12]

The sheet is <dump>/contact.png unless --out names another file. It covers --span frames on each side of the frame
that set off the dump, or of --around. Red frame: the slowest one. Orange: more than 1.5 times the median interval.
"""
import argparse
import re
import statistics
import sys
from pathlib import Path

# Column of frames.tsv -> word in the listing, for the times a frame spent waiting.
WAITS = {'pace_ms': 'pace', 'fence_ms': 'fence', 'drain_ms': 'drain', 'pipe_ms': 'pipe', 'xlate_ms': 'xlate',
         'tex_ms': 'tex', 'astc_ms': 'astc'}
# Zero in a frame where nothing new shows up, so any other value is worth a look.
USUALLY_ZERO = ('shaders_xlated', 'pipe_built', 'pipe_waited', 'oneshot_waited', 'pipe_bg_used', 'draws_skip_pipe',
                'draws_skip_shader', 'tex_new', 'tex_alias', 'tex_up', 'tex_reup', 'wb_done', 'wb_skip')
# About the same in every frame of a scene, so a jump away from the median is worth a look.
USUALLY_LEVEL = ('submits', 'passes', 'draws', 'draws_seen', 'clears', 'copies', 'dispatches')
SLOW_FACTOR = 1.5
LISTED = 10          # frames named per count
SLOWEST = 12         # frames in the list of slow frames
THUMB, CAPTION = (240, 135), 16
GREY, ORANGE, RED = (220, 220, 220), (255, 170, 0), (255, 64, 64)


def load(dump):
    """(title, frames): the comment line, and one {column: number} per recorded frame."""
    title, columns, frames = '', None, []
    for line in (dump / 'frames.tsv').read_text(encoding='utf-8').splitlines():
        if line.startswith('#'):
            title = title or line.lstrip('# ')
        elif line and columns is None:
            columns = line.split('\t')
        elif line:
            frame = dict(zip(columns, map(float, line.split('\t'))))
            frame['frame'] = int(frame['frame'])
            frames.append(frame)
    return title, frames


def describe(f):
    parts = [f'f{f["frame"]:<6} {f["interval_ms"]:7.1f} ms']
    waits = [f'{word} {f[column]:.1f}' for column, word in WAITS.items() if f.get(column, 0) >= 1]
    if waits:
        parts.append('blocked: ' + ' '.join(waits))
    parts.append(f'draws {f["draws"]:.0f} passes {f["passes"]:.0f}')
    rare = [f'{name} {f[name]:.0f}' for name in USUALLY_ZERO if f.get(name)]
    if rare:
        parts.append(' '.join(rare))
    return '  '.join(parts)


def unusual_counts(frames):
    def named(hits, distance):
        biggest = sorted(hits, key=lambda h: -distance(h[1]))[:LISTED]
        return ' '.join(f'f{n}={v:.0f}' for n, v in biggest) + (' ...' if len(hits) > LISTED else '')

    for name in USUALLY_ZERO:
        hits = [(f['frame'], f[name]) for f in frames if f.get(name)]
        if hits:
            yield f'  {name:18} {len(hits):4} frames, total {sum(v for _, v in hits):6.0f}: {named(hits, abs)}'
    for name in USUALLY_LEVEL:
        if name not in frames[0]:
            continue
        median = statistics.median(f[name] for f in frames)
        allowed = max(2.0, median / 4)
        hits = [(f['frame'], f[name]) for f in frames if abs(f[name] - median) > allowed]
        if hits:
            yield (f'  {name:18} {len(hits):4} frames off median {median:g}: '
                   f'{named(hits, lambda v, m=median: abs(v - m))}')


def draw_sheet(dump, frames, columns, out, slowest, slow_ms):
    """Writes the thumbnails of these frames in reading order. Returns how many there were."""
    from PIL import Image, ImageDraw   # only the sheet needs Pillow
    pictures = [(f, dump / f'f{f["frame"]:06d}.png') for f in frames]
    pictures = [(f, p) for f, p in pictures if p.exists()]
    if not pictures:
        return 0
    width, height = THUMB
    rows = -(-len(pictures) // columns)
    sheet = Image.new('RGB', (columns * width, rows * (height + CAPTION)), (24, 24, 24))
    pen = ImageDraw.Draw(sheet)
    for i, (f, path) in enumerate(pictures):
        row, column = divmod(i, columns)
        x, y = column * width, row * (height + CAPTION)
        with Image.open(path) as picture:
            sheet.paste(picture.convert('RGB').resize(THUMB, Image.BILINEAR), (x, y + CAPTION))
        colour = RED if f['frame'] == slowest else ORANGE if f['interval_ms'] > slow_ms else GREY
        pen.text((x + 3, y + 2), f'f{f["frame"]}  {f["interval_ms"]:.1f} ms', fill=colour)
        if colour is not GREY:
            pen.rectangle([x, y + CAPTION, x + width - 1, y + CAPTION + height - 1], outline=colour, width=3)
    sheet.save(out)
    return len(pictures)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('dump', type=Path)
    ap.add_argument('--around', type=int, help='frame to centre on (default: the one that set off the dump)')
    ap.add_argument('--span', type=int, default=48, help='frames on each side on the sheet (default 48)')
    ap.add_argument('--list', type=int, default=8, help='frames on each side in the listing (default 8)')
    ap.add_argument('--cols', type=int, default=12, help='thumbnails per row')
    ap.add_argument('--out', type=Path, help='sheet file (default <dump>/contact.png)')
    a = ap.parse_args()
    if not (a.dump / 'frames.tsv').is_file():
        sys.exit(f'{a.dump}: no frames.tsv')
    title, frames = load(a.dump)
    if not frames:
        sys.exit(f'{a.dump}: no frames')

    # The first recorded interval reaches back to before the recorder started.
    measured = frames[1:] or frames
    intervals = sorted(f['interval_ms'] for f in measured)
    median = statistics.median(intervals)
    slowest = max(measured, key=lambda f: f['interval_ms'])
    print(title or a.dump.name)
    print(f'frames {frames[0]["frame"]}-{frames[-1]["frame"]} ({len(frames)}), interval median {median:.1f} ms, '
          f'p95 {intervals[int(0.95 * (len(intervals) - 1))]:.1f} ms, max {intervals[-1]:.1f} ms at f{slowest["frame"]}; '
          f'thumbnails {sum(f.get("thumb", 0) for f in frames):.0f}')

    trigger = re.search(r'at frame (\d+)', title)
    if a.around is not None:
        centre, why = a.around, '--around'
    elif trigger:
        centre, why = int(trigger[1]), 'trigger'
    else:
        centre, why = slowest['frame'], 'worst interval'
    listings = {centre: why}
    listings = {slowest['frame']: 'worst interval'} | {k: v for k, v in listings.items() if k != slowest['frame']}
    for middle, what in listings.items():
        print(f'\nframes around f{middle} ({what}):')
        for f in frames:
            if abs(f['frame'] - middle) <= a.list:
                print(('> ' if f['frame'] == middle else '  ') + describe(f))

    slow_ms = SLOW_FACTOR * median
    slow = sorted((f for f in frames if f['interval_ms'] > slow_ms), key=lambda f: -f['interval_ms'])
    print(f'\nslow frames (> {slow_ms:.1f} ms): {len(slow)}')
    for f in slow[:SLOWEST]:
        print('  ' + describe(f))
    unusual = list(unusual_counts(frames))
    print('\ncounts that stand out:' + ('' if unusual else ' none'))
    for line in unusual:
        print(line)

    out = a.out or a.dump / 'contact.png'
    near = [f for f in frames if abs(f['frame'] - centre) <= a.span]
    drawn = draw_sheet(a.dump, near, a.cols, out, slowest['frame'], slow_ms)
    print(f'\ncontact sheet: {out} ({drawn} thumbnails)' if drawn else '\ncontact sheet: no thumbnails in range')


if __name__ == '__main__':
    main()
