"""Reads the measurement lines the runtime writes to its log, for perf_summary.py and ab_summary.py.

events(path) walks a log once and yields (kind, frame, record) in log order. The kinds:

  window         an interval line of runtime/perf.c perf_present: the frames since the previous one
  gpu            the line after it with GPU time, waits and memory
  sched          the head of a scheduler report (runtime/kern_trace.c); `thread` and `wait` are its rows
  dirty          a report of the dirty census (runtime/vk_memory.c); `dirty_frames` has its single frames
  period         a one-minute or exit frame-time report
  text           a line to pass on as it is: the memory class, the lines of tools/run_game.py

Numbers are found by the words in front of them. A field added to a line does not break the reader, and a field an
older log lacks reads as None.
"""
import re

NUMBER = re.compile(r'-?\d+(?:\.\d+)?')
THREAD = re.compile(r'(render )?(0x[0-9a-f]+) (p-?\d+ m[0-9a-f]+) run ')
WAIT = re.compile(r'(render|main) wait (\d+): (.*)')
CENSUS = re.compile(r'(\w+) (\d[\d./]*)')
THREAD_STATES = ('run', 'core', 'host', 'sleep', 'sync', 'cv', 'lock', 'addr', 'cpu')
WINDOW_FRAMES = 60   # what perf_present collects per line; logs that name no count have full windows


def number(text, label):
    """The number that directly follows `label` in text, or None."""
    at = text.find(label)
    found = NUMBER.match(text, at + len(label)) if at >= 0 else None
    return float(found[0]) if found else None


def _window(text):
    block = re.search(r'; ab (\d+)/(\d+);', text)
    return {
        'frames': int(block[2]) if block else WINDOW_FRAMES,
        'frames_b': int(block[1]) if block else None,   # frames of the window that ran on side B of TOTK_AB
        'interval': number(text, 'interval avg '), 'longest': number(text, ' ms max '), 'fps': number(text, ' ms ('),
        'pacing': number(text, 'pacing '), 'pipeline': number(text, 'pipeline build '),
        'texture': number(text, '% texture '), 'replay': number(text, 'replay avg '),
        'world': number(text, '; world '), 'main': number(text, 'main avg '), 'workers': number(text, 'workers avg '),
    }


def _gpu(text):
    return {
        'gpu': number(text, 'gpu avg '), 'render_wait': number(text, 'render thread '),
        'other_wait': number(text, 'other threads '), 'vram': number(text, 'vram '),
        'budget': number(text, ' of '), 'resident': number(text, 'working set '), 'private': number(text, 'private '),
        'bound': text.partition('bound: ')[2].split()[0] if 'bound: ' in text else '?',
    }


def _thread(text):
    head = THREAD.match(text)
    if not head:
        return None
    row = {state: number(text, f' {state} ') for state in THREAD_STATES}
    row.update(render=bool(head[1]), handle=head[2], place=head[3], blocks=number(text, 'blocks '),
               preempted=number(text, 'preempted '))
    return row


def _numbers(text):
    return [float(x) for x in text.split('/')]


def events(path):
    sched_frame = dirty_frame = None
    with open(path, encoding='utf-8', errors='replace') as log:
        for line in log:
            line = line.rstrip()
            if line.startswith('run_game:'):
                yield 'text', None, line
                continue
            # The runtime puts its own tag in front of a line; the topic is the first word after it.
            topic = re.search(r'(?:^|\s)(perf|sched|mem|frametime): ', line)
            if not topic:
                continue
            text, topic = line[topic.end():], topic[1]
            frame = re.match(r'(dirty )?frame (\d+): ', text)
            body = text[frame.end():] if frame else text
            at = int(frame[2]) if frame else None
            if topic == 'perf' and frame:
                if body.startswith('interval avg '):
                    yield 'window', at, _window(body)
                elif body.startswith('gpu avg '):
                    yield 'gpu', at, _gpu(body)
            elif topic == 'sched' and frame:
                sched_frame = at
                yield 'sched', at, body
            elif topic == 'sched':
                wait = WAIT.match(text)
                row = None if wait else _thread(text)
                if wait:
                    yield 'wait', sched_frame, wait.groups()
                elif row:
                    yield 'thread', sched_frame, row
            elif topic == 'mem' and frame:
                dirty_frame = at
                yield 'dirty', at, {name: _numbers(v) for name, v in CENSUS.findall(body)}
            elif topic == 'mem' and text.startswith('dirty frames KiB '):
                yield 'dirty_frames', dirty_frame, [_numbers(t) for t in text.partition(':')[2].split()]
            elif topic == 'mem' and text.startswith('class '):
                yield 'text', None, text
            elif topic == 'frametime' and text.startswith(('60 s: ', 'exit: ')) and '1% low ' in text:
                yield 'period', None, text
