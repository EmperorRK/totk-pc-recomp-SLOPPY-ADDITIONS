"""The engine: a game folder is made of parts, and each part names the parts it needs.

    Engine(folder, parts, tell).run()

A part is made when its key (what it is made from) differs from the recorded one or an output is missing. Install, going on
after a stop, updates and rebuilds are therefore the same call. The record is replaced after every part, so a killed
run loses only the parts it was working on. Parts that do not need each other run side by side, heavy ones one at a time.

tell(event) gets dicts: {'event': 'part', 'name', 'state', ...} with state waiting, working, done, failed or stopped, and
the progress of a working part as 'now', 'all' and 'unit'.
"""
import contextlib
import hashlib
import json
import os
import signal
import subprocess
import sys
import threading
import time
import traceback
from concurrent.futures import FIRST_COMPLETED, ThreadPoolExecutor, wait
from pathlib import Path

RECORD = 'build-cache/parts.json'
LOG = 'logs/setup.log'
TELL_EVERY = 0.2     # seconds between two progress events of one part


class Stopped(Exception):
    """The player stopped the run."""


class Failed(Exception):
    """A part could not be made. reason is a short word the window has a text for, detail goes behind it."""

    def __init__(self, reason, detail=''):
        super().__init__(f'{reason}: {detail}' if detail else reason)
        self.reason, self.detail = reason, detail


class Part:
    """needs: names of parts it is made from. after: parts that only have to be finished first, when there are such.
    When one of those is made in a run, this part is looked at again before the run ends.
    outputs: paths in the game folder. optional: a failure is a warning, and is tried again
    by the next run. heavy: uses the whole PC or the whole disk."""
    name, needs, after, outputs, optional, heavy = '', (), (), (), False, False

    def key(self):
        """What the part is made from, as JSON values. Must be quick."""
        return None

    def ready(self, folder):
        """Whether what is there can stay, besides the key and the outputs."""
        return True

    def make(self, job):
        raise NotImplementedError


class Job:
    """What a part gets while it is made: the folder, progress, the log and child programs that end with a stop."""

    def __init__(self, engine, part):
        self.engine, self.part, self.folder = engine, part, engine.folder
        self._told = 0.0

    def check(self):
        if self.engine.stopping.is_set():
            raise Stopped

    def progress(self, now, total, unit=''):
        self.check()
        t = time.monotonic()
        if now >= total or t - self._told >= TELL_EVERY:
            self._told = t
            self.engine.say(self.part.name, 'working', now=now, all=total, unit=unit)

    def warn(self, reason, detail=''):
        """Something of this part had to be left out; the rest of it is good."""
        self.engine.warnings[self.part.name] = Failed(reason, detail)
        self.log(f'left out: {reason}: {detail}')

    def forget(self, name):
        """Have another part made again by the next run."""
        self.engine._record(name, None)

    def log(self, text):
        self.engine.log(f'[{self.part.name}] {text}')

    def run(self, command, line=None, **options):
        """Run a program; line(text) gets each line it prints. Returns the exit code."""
        self.check()
        self.log('run ' + ' '.join(str(c) for c in command))
        if sys.platform == 'win32':
            options.setdefault('creationflags', subprocess.CREATE_NO_WINDOW | subprocess.CREATE_NEW_PROCESS_GROUP)
        else:
            options.setdefault('start_new_session', True)    # its own group, so a stop reaches the programs it starts
        child = subprocess.Popen([str(c) for c in command], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                 stderr=subprocess.STDOUT, encoding='utf-8', errors='replace', **options)
        with self.engine.guard:
            self.engine.children.add(child)
        if self.engine.stopping.is_set():    # stopped between the check and the start
            end_tree(child)
        try:
            for text in child.stdout:
                text = text.rstrip()
                self.log(text)
                if line:
                    line(text)
            code = child.wait()
        except BaseException:
            end_tree(child)
            raise
        finally:
            child.stdout.close()
            with self.engine.guard:
                self.engine.children.discard(child)
        self.check()
        return code


def end_tree(child):
    """End a program and everything it started."""
    if child.poll() is not None:
        return
    if sys.platform == 'win32':
        subprocess.run(['taskkill', '/F', '/T', '/PID', str(child.pid)], stdin=subprocess.DEVNULL,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, creationflags=subprocess.CREATE_NO_WINDOW)
    else:
        with contextlib.suppress(ProcessLookupError):
            os.killpg(child.pid, signal.SIGKILL)
    child.wait()


def replace(new, old):
    """Put new in the place of old. A virus scanner may hold either for a moment on Windows."""
    for attempt in range(60):
        try:
            return os.replace(new, old)
        except PermissionError:
            if attempt == 59 or sys.platform != 'win32':
                raise
            time.sleep(0.5)


def write_json(path, value):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    new = path.with_name(path.name + '.new')
    with open(new, 'w', encoding='utf-8') as f:
        json.dump(value, f, ensure_ascii=False, indent=1)
        f.flush()
        os.fsync(f.fileno())
    replace(new, path)


def read_json(path):
    try:
        value = json.loads(Path(path).read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return {}
    return value if isinstance(value, dict) else {}


class Engine:
    def __init__(self, folder, parts, tell=lambda event: None):
        self.folder, self.tell = Path(folder), tell
        self.parts = {part.name: part for part in parts}
        self.stopping, self.guard = threading.Event(), threading.RLock()
        self.children, self.heavy = set(), threading.Lock()
        self.warnings = {}
        for part in parts:
            missing = [n for n in part.needs if n not in self.parts]
            if missing:
                raise ValueError(f'{part.name} needs unknown parts: {missing}')

    # ---- telling

    def say(self, name, state, **more):
        with self.guard:
            self.tell({'event': 'part', 'name': name, 'state': state, **more})

    def log(self, text):
        with self.guard:
            path = self.folder / LOG
            path.parent.mkdir(parents=True, exist_ok=True)
            with open(path, 'a', encoding='utf-8') as f:
                f.write(f'{time.strftime("%H:%M:%S")} {text}\n')

    def stop(self):
        self.stopping.set()
        with self.guard:
            children = list(self.children)
        for child in children:
            end_tree(child)

    # ---- the record

    def _key(self, part):
        """The part's own key with those of everything it needs: a new game file reaches all that is made from it."""
        parts = {name: self._key(self.parts[name]) for name in part.needs}
        text = json.dumps([part.key(), parts], sort_keys=True, ensure_ascii=False)
        return hashlib.sha256(text.encode()).hexdigest()

    def _ready(self, part, record):
        return record.get(part.name, {}).get('key') == self._key(part) and \
            all((self.folder / output).exists() for output in part.outputs) and part.ready(self.folder)

    def missing(self):
        """The names of the parts a run would make."""
        record, out = read_json(self.folder / RECORD), []
        for name in self._order():
            part = self.parts[name]
            if any(n in out for n in part.needs) or not self._ready(part, record):
                out.append(name)
        return out

    def _order(self):
        order, open_ = [], []

        def add(name):
            if name in order:
                return
            if name in open_:
                raise ValueError(f'{name} needs itself')
            open_.append(name)
            for need in (*self.parts[name].needs, *(n for n in self.parts[name].after if n in self.parts)):
                add(need)
            open_.remove(name)
            order.append(name)
        for name in self.parts:
            add(name)
        return order

    # ---- the run

    def run(self):
        """Make what is missing. Returns {part: Failed} of the optional parts that did not work; raises Failed or
        Stopped. The caller holds the folder's lock."""
        todo, self.warnings = self.missing(), {}
        if todo:        # a run with nothing to do keeps the log of the last one that worked
            (self.folder / LOG).unlink(missing_ok=True)
        for name in self.parts:
            self.say(name, 'waiting' if name in todo else 'done')
        # A part that follows a made one is looked at when its turn comes: the mods' merge may give it new inputs
        waiting = []
        for name in self._order():
            part = self.parts[name]
            if name in todo or any(n in waiting for n in (*part.needs, *part.after)):
                waiting.append(name)
        running, trouble, made = {}, None, set()
        with ThreadPoolExecutor(max_workers=4) as pool:
            while running or (waiting and not trouble):
                before = len(waiting)
                for name in list(waiting):
                    needs = (*self.parts[name].needs, *self.parts[name].after)
                    if not trouble and not any(n in waiting or n in running.values() for n in needs):
                        waiting.remove(name)
                        if name not in todo and not any(n in made for n in self.parts[name].needs) and \
                                self._ready(self.parts[name], read_json(self.folder / RECORD)):
                            continue
                        made.add(name)
                        running[pool.submit(self._make, self.parts[name])] = name
                if not running and len(waiting) < before:
                    continue            # only parts that could stay: what waited for them is next
                for future in wait(running, return_when=FIRST_COMPLETED).done:
                    name, error = running.pop(future), future.exception()
                    if error is None:
                        continue
                    if self.parts[name].optional and isinstance(error, Failed) and not self.stopping.is_set():
                        self.warnings[name] = error
                        continue
                    if trouble is None or isinstance(trouble, Stopped):
                        trouble = error
                    self.stop()     # the other parts would work for nothing
        if trouble:
            raise trouble
        return self.warnings

    def _make(self, part):
        job = Job(self, part)
        with self.heavy if part.heavy else contextlib.nullcontext():
            try:
                job.check()
                self.say(part.name, 'working')
                started, key = time.monotonic(), self._key(part)
                self._record(part.name, None)       # half a part never counts as made
                part.make(job)
                job.check()
                absent = [o for o in part.outputs if not (self.folder / o).exists()]
                if absent:
                    raise Failed('output_missing', ', '.join(absent))
                self._record(part.name, {'key': key, 'seconds': round(time.monotonic() - started, 1)})
                self.say(part.name, 'done')
            except Stopped:
                self.say(part.name, 'stopped')
                raise
            except Exception as error:
                if self.stopping.is_set():      # a killed program looks like a failure
                    self.say(part.name, 'stopped')
                    raise Stopped from None
                self.log(f'[{part.name}] ' + ''.join(traceback.format_exception(error)))
                if not isinstance(error, Failed):
                    full = isinstance(error, OSError) and (error.errno == 28 or getattr(error, 'winerror', 0) == 112)
                    error = Failed('disk_full' if full else 'unexpected', '' if full else f'{type(error).__name__}: {error}')
                self.say(part.name, 'failed', reason=error.reason, detail=error.detail, optional=part.optional)
                raise error from None

    def _record(self, name, entry):
        with self.guard:
            record = read_json(self.folder / RECORD)
            if entry is None:
                if record.pop(name, None) is None:
                    return
            else:
                record[name] = entry
            write_json(self.folder / RECORD, record)
