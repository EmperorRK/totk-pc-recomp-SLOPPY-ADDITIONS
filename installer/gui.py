"""The installer window: python -m installer.gui

A front end over the CLI (docs/installer.md): it collects the game files, the keys file path, the optional firmware
folder, the game language and the install folder, runs `python -m installer ...` as a subprocess and shows its JSON
events. At start it also asks GitHub once, in the background, whether a newer release exists and links to its release
page (updatecheck.py; --selftest and the tests ask nothing). Decisions live in guilogic.py; this file only draws. The
window text is in installer/text/<lang>.json under "ui.*" and "launcher.*" ids. On Windows the window follows the
display's DPI (installer/dpi.py): fonts and paddings grow with the scale, so Windows does not stretch it.

    --selftest [--shots DIR]   build every screen in every language and close by itself (PNG per screen with --shots)
    --lang en|ru|pt-BR|zh-Hans|de|fr|es|it|nl|ja|ko window language (default: the Windows display language)
    --rebuild DIR              rebuild the install folder DIR for its mods (totk.exe starts this, build-cache/rebuild.txt):
                               the run starts at once with that folder, and the game starts again when it succeeds
    --self-update              with --rebuild: the run installs this release, which the game's Updates rows downloaded
                               and staged (installer/selfupdate.py); only the title differs
    --no-start                 with --rebuild: close at the end instead of starting the game (the Companion's Rebuild now)
"""
import argparse
import json
import os
import subprocess
import sys
import tempfile
import threading
from pathlib import Path

from . import dpi

# Windows fixes the DPI awareness of a process when its first window is created, and Tk reads the display's DPI when it
# starts: both happen inside the first tkinter.Tk(), so this call comes before tkinter is imported at all.
dpi.enable()

import tkinter as tk                       # noqa: E402  (after dpi.enable, see above)
from tkinter import filedialog, messagebox, ttk   # noqa: E402
from tkinter import font as tkfont                 # noqa: E402

try:
    from PIL import ImageGrab   # only the screenshots of --selftest --shots need it; the release has no PIL
except ImportError:
    ImageGrab = None

from . import ini
from . import layout as layouts
from . import merge
from . import presets
from . import recent
from . import screens
from . import updatecheck
from .guilogic import (DONE, FAILED, PENDING, RUNNING, SKIPPED, UI_LANGUAGE_LABELS, UI_LANGUAGES, Catalog, Form, Model,
                       Process, amount, default_game_language, describe_event, fsr_default, load_gfx_costs, parse_line,
                       windows_ui_language)

POLL_MS = 100
BUILD_WARNINGS = ('warn.cheats_skipped', 'warn.exefs_skipped', 'warn.plugins_skipped', 'warn.unsteady_build')
UPDATE_POLL_MS = 250   # how often the window looks for the background update check's answer
UPDATE_POLLS = 40      # about 10 s; a request that has not answered by then is dropped
GLYPH = {PENDING: '\u25cb', RUNNING: '\u25b6', DONE: '\u2714', SKIPPED: '\u2013', FAILED: '\u2716'}
COLOR = {PENDING: '#808080', RUNNING: '#1a5fb4', DONE: '#26a269', SKIPPED: '#808080', FAILED: '#c01c28'}
HEADING = '#303030'  # section titles, the details link and the update line: dark grey, no accent colour
MUTED = '#6b6b6b'    # secondary text: the details and the footer notice
# The window's pixels at 100%: Tk scales the fonts by itself (tk scaling), these through installer/dpi.py.
PAD = dpi.px(14)      # padding of the window and its frames
WRAP = dpi.px(620)    # wrap width of the long labels

RECENT_WAIT = 1.5   # seconds the window waits for the recorded paths
# Sun Valley, the Windows 11 look for ttk (sv-ttk 2.6.1, MIT, unmodified; THIRD_PARTY_NOTICES.md)
SUN_VALLEY = Path(__file__).resolve().parent / 'vendor' / 'sv_ttk' / 'sv.tcl'


def load_recent(wait=RECENT_WAIT):
    """recent.load() in a daemon thread, waited for at most `wait` seconds: a recorded path on a disconnected network
    share can block its stat call for a long time. Nothing is prefilled when it has not returned by then."""
    out = {}
    thread = threading.Thread(target=lambda: out.update(recent.load()), daemon=True)
    thread.start()
    thread.join(wait)
    return {} if thread.is_alive() else out


def fix_tcl_paths():
    """The embeddable Python keeps Tcl/Tk next to python.exe (python/tcl); point Tcl at it when it is not found."""
    tcl = Path(sys.executable).resolve().parent / 'tcl'
    if tcl.is_dir() and 'TCL_LIBRARY' not in os.environ:
        for lib, var in (('tcl9.0', 'TCL_LIBRARY'), ('tk9.0', 'TK_LIBRARY')):
            if (tcl / lib).is_dir():
                os.environ[var] = str(tcl / lib)


def dark_apps():
    if os.name != 'nt':
        return False
    import winreg
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER,
                            r'Software\Microsoft\Windows\CurrentVersion\Themes\Personalize') as key:
            return winreg.QueryValueEx(key, 'AppsUseLightTheme')[0] == 0
    except OSError:
        return False


def use_sun_valley(root, ui_font, dark=False):
    """Switch the window to the selected Sun Valley theme; False leaves the platform theme when it does not load.

    The theme sizes its fonts in pixels, which Tk does not scale with the display; they are turned into points (96 DPI
    pixels * 0.75) so they grow with tk scaling like the rest of the window. Its Segoe UI Variable families exist on
    Windows 11 only; elsewhere the fonts take `ui_font`, bold where the theme asked for Semibold. The theme's images
    (check boxes, button and field borders) stay at their 100% pixel size.

    sv.tcl answers <<ThemeChanged>> with configure_colors, whose tk_setPalette writes the theme's text and background
    colour into every widget and into the option database, over the colours of our label styles (errors, notices,
    muted text). The binding is dropped before the switch and the ttk half of configure_colors is done here."""
    try:
        root.tk.call('source', str(SUN_VALLEY))
        root.bind_class('Tk', '<<ThemeChanged>>', '')
        style = ttk.Style(root)
        variant = 'dark' if dark else 'light'
        style.theme_use('sun-valley-' + variant)
        c = {k: root.tk.call('set', f'ttk::theme::sv_{variant}::colors(-{k})') for k in ('fg', 'bg', 'disfg', 'selfg', 'selbg')}
        style.configure('.', background=c['bg'], foreground=c['fg'], troughcolor=c['bg'], focuscolor=c['selbg'],
                        selectbackground=c['selbg'], selectforeground=c['selfg'], insertwidth=1, insertcolor=c['fg'],
                        fieldbackground=c['bg'], font='SunValleyBodyFont', borderwidth=0, relief='flat')
        style.map('.', foreground=[('disabled', c['disfg'])])
        root.configure(background=c['bg'])
        for cls in ('Text', 'Listbox'):
            for option, key in [('background', 'bg'), ('foreground', 'fg'), ('selectBackground', 'selbg'),
                                ('selectForeground', 'selfg'), ('insertBackground', 'fg')]:
                root.option_add(f'*{cls}.{option}', c[key])
        for cls in ('TEntry', 'TCombobox'):   # config_entry_font sets this only on fields that exist at the switch
            root.option_add(f'*{cls}.font', 'SunValleyBodyFont')
    except (tk.TclError, OSError):
        return False
    families = set(root.tk.splitlist(root.tk.call('font', 'families')))
    for name in root.tk.splitlist(root.tk.call('font', 'names')):
        if not str(name).startswith('SunValley'):
            continue
        f = tkfont.nametofont(str(name), root=root)
        size = int(f.cget('size'))
        if size < 0:
            f.configure(size=round(-size * 0.75))
        family = f.cget('family')
        if family not in families:
            f.configure(family=ui_font, weight='bold' if 'Semibold' in family else 'normal')
    return True


class ScrollArea(ttk.Frame):
    """A screen's content scrolls while its action bar stays outside the viewport."""

    def __init__(self, parent):
        super().__init__(parent)
        background = ttk.Style(parent).lookup('TFrame', 'background') or parent.winfo_toplevel().cget('background')
        self.canvas = tk.Canvas(self, width=1, height=1, borderwidth=0, highlightthickness=0, background=background)
        self.scrollbar = ttk.Scrollbar(self, orient='vertical', command=self.canvas.yview)
        self.canvas.configure(yscrollcommand=self.scrollbar.set)
        self.canvas.pack(side='left', fill='both', expand=True)
        self.content = ttk.Frame(self.canvas)
        self.window = self.canvas.create_window((0, 0), window=self.content, anchor='nw')
        self.content.bind('<Configure>', lambda _e: self.canvas.configure(scrollregion=self.canvas.bbox('all')))
        self.canvas.bind('<Configure>', lambda e: self.canvas.itemconfigure(self.window, width=e.width))
        root = self.winfo_toplevel()
        root.bind('<FocusIn>', self.reveal_focus, add='+')
        for sequence in ('<MouseWheel>',) + (('<Button-4>', '<Button-5>') if sys.platform.startswith('linux') else ()):
            root.bind(sequence, self.wheel, add='+')

    def contains(self, widget):
        return widget is self.canvas or str(widget).startswith(str(self.content) + '.') or widget is self.content

    def natural(self):
        width = self.content.winfo_reqwidth()
        if int(self.canvas.cget('width')) == width:
            return False
        self.canvas.configure(width=width)
        return True

    def limit_height(self, height):
        height = max(1, height)
        scroll = height < self.content.winfo_reqheight()
        changed = bool(self.scrollbar.winfo_manager()) != scroll
        if changed:
            if scroll:
                self.scrollbar.pack(side='right', fill='y', before=self.canvas)
            else:
                self.scrollbar.pack_forget()
        if int(self.canvas.cget('height')) != height:
            self.canvas.configure(height=height)
            changed = True
        return changed

    def reveal_focus(self, event):
        if not self.contains(event.widget) or event.widget is self.canvas:
            return
        top = event.widget.winfo_rooty() - self.content.winfo_rooty()
        bottom = top + event.widget.winfo_height()
        visible = self.canvas.canvasy(0)
        height = self.canvas.winfo_height()
        if top < visible:
            self.canvas.yview_moveto(top / max(1, self.content.winfo_height()))
        elif bottom > visible + height:
            self.canvas.yview_moveto((bottom - height) / max(1, self.content.winfo_height()))

    def wheel(self, event):
        if not self.contains(event.widget) or event.widget.winfo_class() in ('Text', 'Listbox', 'TCombobox'):
            return
        if self.canvas.yview() == (0.0, 1.0):
            return
        units = -1 if event.num == 4 else 1 if event.num == 5 else -int(event.delta / 120)
        if not units and event.delta:
            units = -1 if event.delta > 0 else 1
        self.canvas.yview_scroll(units, 'units')
        return 'break'


class ProgressVisual(ttk.Frame):
    """High-DPI stage milestone track + rounded visual progress bar drawn on Tk canvases."""

    def __init__(self, parent, dark=False):
        super().__init__(parent)
        self.dark = dark
        self.bg = ttk.Style(parent).lookup('TFrame', 'background') or parent.winfo_toplevel().cget('background')
        if dark:
            self.palette = {
                'track': '#343942', 'border': '#474e5a', 'accent': '#4cc2ff', 'pulse': '#99ddff',
                'halo': '#234a66', 'done': '#72dfa0', 'failed': '#ff9090',
                'pending_fill': '#2c3038', 'pending_border': '#5a6270',
            }
        else:
            self.palette = {
                'track': '#dde3ea', 'border': '#c5ced8', 'accent': '#0067c0', 'pulse': '#60a5fa',
                'halo': '#cce4f7', 'done': '#26a269', 'failed': '#c01c28',
                'pending_fill': '#f5f7fa', 'pending_border': '#a8b3c0',
            }
        self.stages = []          # [(step_id, state), ...]
        self.fraction = None      # 0..1 overall, or None for indeterminate
        self.phase_active = False # True while a step is running with indeterminate sub-progress
        self.state = RUNNING      # RUNNING | DONE | FAILED
        self._anim_pos = 0.0
        self._anim_after = None

        self.stage_canvas = tk.Canvas(self, height=dpi.px(24), borderwidth=0, highlightthickness=0, background=self.bg)
        self.stage_canvas.pack(fill='x', pady=(0, dpi.px(6)))
        self.bar_canvas = tk.Canvas(self, height=dpi.px(18), borderwidth=0, highlightthickness=0, background=self.bg)
        self.bar_canvas.pack(fill='x')
        self.stage_canvas.bind('<Configure>', lambda _e: self._draw_stages())
        self.bar_canvas.bind('<Configure>', lambda _e: self._draw_bar())
        self.bind('<Destroy>', lambda _e: self.stop())

    def stop(self):
        if self._anim_after is not None:
            try:
                self.after_cancel(self._anim_after)
            except tk.TclError:
                pass
            self._anim_after = None

    def update_state(self, stages, fraction, state=RUNNING, phase_active=False):
        self.stages = list(stages)
        self.fraction = fraction
        self.state = state
        self.phase_active = phase_active
        self._draw_stages()
        self._draw_bar()
        need_anim = (state == RUNNING) and (fraction is None or phase_active)
        if need_anim and self._anim_after is None:
            self._anim_after = self.after(45, self._tick)
        elif not need_anim:
            self.stop()

    def _tick(self):
        self._anim_after = None
        if not self.winfo_exists():
            return
        self._anim_pos = (self._anim_pos + 0.03) % 1.0
        self._draw_bar()
        if self.state == RUNNING and (self.fraction is None or self.phase_active):
            self._anim_after = self.after(45, self._tick)

    @staticmethod
    def _pill(canvas, x1, y1, x2, y2, fill, outline=''):
        if x2 <= x1 or y2 <= y1:
            return
        h = y2 - y1
        r = h / 2.0
        if x2 - x1 <= h:
            canvas.create_oval(x1, y1, x2, y2, fill=fill, outline=outline)
            return
        if outline:
            canvas.create_oval(x1, y1, x1 + h, y2, fill=fill, outline=outline)
            canvas.create_oval(x2 - h, y1, x2, y2, fill=fill, outline=outline)
            canvas.create_rectangle(x1 + r, y1, x2 - r, y2, fill=fill, outline='')
            canvas.create_line(x1 + r, y1, x2 - r, y1, fill=outline)
            canvas.create_line(x1 + r, y2, x2 - r, y2, fill=outline)
        else:
            canvas.create_oval(x1, y1, x1 + h, y2, fill=fill, outline='')
            canvas.create_oval(x2 - h, y1, x2, y2, fill=fill, outline='')
            canvas.create_rectangle(x1 + r, y1, x2 - r, y2, fill=fill, outline='')

    def _draw_stages(self):
        c = self.stage_canvas
        c.delete('all')
        n = len(self.stages)
        if n <= 0:
            return
        w = max(c.winfo_width(), dpi.px(200))
        h = max(c.winfo_height(), dpi.px(24))
        cy = h / 2.0
        r = max(4, dpi.px(5))
        pad = r + dpi.px(5)
        xs = [w / 2.0] if n == 1 else [pad + (w - 2 * pad) * i / (n - 1) for i in range(n)]
        line_w = max(2, dpi.px(2))
        for i in range(n - 1):
            st_left = self.stages[i][1]
            color = self.palette['done'] if st_left == DONE else self.palette['track']
            c.create_line(xs[i], cy, xs[i + 1], cy, fill=color, width=line_w)
        for x, (_, st) in zip(xs, self.stages):
            if st == RUNNING:
                hr = r + dpi.px(4)
                c.create_oval(x - hr, cy - hr, x + hr, cy + hr, fill=self.palette['halo'], outline='')
                nr = r + dpi.px(1)
                c.create_oval(x - nr, cy - nr, x + nr, cy + nr, fill=self.palette['accent'], outline='')
            elif st == DONE:
                c.create_oval(x - r, cy - r, x + r, cy + r, fill=self.palette['done'], outline='')
            elif st == FAILED:
                nr = r + dpi.px(1)
                c.create_oval(x - nr, cy - nr, x + nr, cy + nr, fill=self.palette['failed'], outline='')
            else:
                c.create_oval(x - r, cy - r, x + r, cy + r, fill=self.palette['pending_fill'],
                              outline=self.palette['pending_border'], width=max(1, dpi.px(1)))

    def _draw_bar(self):
        c = self.bar_canvas
        c.delete('all')
        w = max(c.winfo_width(), dpi.px(200))
        h = max(c.winfo_height(), dpi.px(18))
        pad = 1
        y1, y2 = pad, h - pad
        self._pill(c, pad, y1, w - pad, y2, fill=self.palette['track'], outline=self.palette['border'])
        inner_w = max(0, (w - 2 * pad) - 2)
        if inner_w <= 0:
            return
        fill_color = (self.palette['done'] if self.state == DONE else
                      self.palette['failed'] if self.state == FAILED else self.palette['accent'])
        if self.fraction is None:
            seg_w = max(h, inner_w * 0.28)
            travel = max(1.0, inner_w - seg_w)
            t = self._anim_pos * 2.0
            pos = t if t <= 1.0 else (2.0 - t)
            x1 = pad + 1 + travel * pos
            self._pill(c, x1, y1 + 1, x1 + seg_w, y2 - 1, fill=fill_color)
        else:
            frac = max(0.0, min(1.0, self.fraction))
            if frac > 0.0:
                fw = max(h - 2, inner_w * frac)
                self._pill(c, pad + 1, y1 + 1, pad + 1 + fw, y2 - 1, fill=fill_color)
                if self.phase_active and self.state == RUNNING and fw > h * 1.5:
                    shimmer_w = max(h, fw * 0.25)
                    sx = pad + 1 + (fw - shimmer_w) * self._anim_pos
                    self._pill(c, sx, y1 + 2, sx + shimmer_w, y2 - 2, fill=self.palette['pulse'])


class App:
    def __init__(self, root, ui_lang, layout, run_args=None, rebuild=None, check_updates=False, self_update=False,
                 no_start=False):
        self.root, self.layout = root, layout
        self.rebuild = rebuild           # the install folder of --rebuild, or None
        self.no_start = bool(rebuild and no_start)       # the window closes when the rebuild is done
        self.self_update = bool(rebuild and self_update)   # the rebuild installs a release the game downloaded
        self.check_updates = check_updates   # the real window asks GitHub once; --selftest and the tests do not
        self.cat = Catalog(ui_lang)
        self.model = Model()
        self.process = None
        self.closing = False
        self.run_args = run_args or {}   # extra CLI options for tests: temp, verify
        self.log_entries = []            # events and raw lines of the run, rendered by render_log
        self.bound = []                  # (widget, option, id, params) retranslated on a language switch
        self.vars = {n: tk.StringVar() for n in ('base', 'update', 'keys', 'firmware', 'dest')}
        self.vars['lang'] = tk.StringVar()
        self.recorded = {}       # base/update paths prefilled from the recorded ones, by field
        self.touched = set()     # fields the user picked or typed
        self.programmatic = False
        for name in ('base', 'update'):
            self.vars[name].trace_add('write', lambda *_, n=name: self.touched.add(n) if not self.programmatic else None)
        self.lang_code = default_game_language(ui_lang)
        self.screen = None
        self.fitted = None               # the (width, height) fit last gave the window

        root.title(self.cat('ui.title'))
        icon = layout.runtime / 'totk.ico'
        png = layout.runtime / 'totk.png'   # Tk loads no .ico off Windows; the Linux release converts it
        if os.name == 'nt' and icon.is_file():
            root.iconbitmap(default=str(icon))
        elif png.is_file():
            self.icon = tk.PhotoImage(file=str(png))
            root.iconphoto(True, self.icon)
        root.protocol('WM_DELETE_WINDOW', self.on_close)
        self.ui_font = 'Segoe UI' if os.name == 'nt' else 'DejaVu Sans'
        self.mono_font = 'Consolas' if os.name == 'nt' else 'DejaVu Sans Mono'
        dark = dark_apps()
        self.sun_valley = use_sun_valley(root, self.ui_font, dark)
        dark = dark and self.sun_valley
        self.dark = dark
        self.colors = ({PENDING: '#bcbcbc', RUNNING: '#75caff', DONE: '#72dfa0', SKIPPED: '#bcbcbc',
                        FAILED: '#ff9090'} if dark else COLOR)
        self.warning = '#ffce72' if dark else '#9a6700'
        heading = '#f2f2f2' if dark else HEADING
        muted = '#bcbcbc' if dark else MUTED
        # A read-only combobox selects its text when a value is picked (ttk::combobox::SelectEntry), which draws the
        # value as highlighted text; the pick clears that selection once ttk has made it
        root.bind_class('TCombobox', '<<ComboboxSelected>>',
                        lambda e: e.widget.after_idle(e.widget.selection_clear), add='+')
        style = ttk.Style(root)
        style.configure('Title.TLabel', font=(self.ui_font, 15, 'bold'))
        style.configure('StepTitle.TLabel', foreground=heading, font=(self.ui_font, 11, 'bold'))
        style.configure('Percent.TLabel', foreground=self.colors[RUNNING], font=(self.ui_font, 16, 'bold'))
        style.configure('Notice.TLabel', background='#493819' if dark else '#fff3cd',
                        foreground=self.warning if dark else '#664d03', padding=dpi.px(8))
        style.configure('Err.TLabel', foreground=self.colors[FAILED])
        style.configure('Version.TLabel', foreground=muted)
        style.configure('Section.TLabel', foreground=heading, font=(self.ui_font, 10, 'bold'))
        style.configure('Muted.TLabel', foreground=muted)
        style.configure('Link.TLabel', foreground=heading)
        style.configure('Status.TLabel', foreground=heading)
        style.configure('Main.TButton', padding=(dpi.px(16), dpi.px(4)))   # Start: the native button, larger

        top = ttk.Frame(root, padding=(PAD, PAD, PAD, 0))
        top.pack(fill='x')
        self.title = self.label(top, 'ui.title', style='Title.TLabel')
        self.title.pack(side='left')
        version = ttk.Label(top, style='Version.TLabel')
        self.bind_text(version, 'text', 'ui.version', version=updatecheck.display_version(layout.release))
        version.pack(side='left', padx=(dpi.px(10), 0), pady=(dpi.px(6), 0))
        sw = ttk.Frame(top)
        sw.pack(side='right')
        self.ui_var = tk.StringVar(value=self.cat.lang)   # the window language code; the box shows its name
        labels = [UI_LANGUAGE_LABELS[c] for c in UI_LANGUAGES]
        self.ui_box = ttk.Combobox(sw, values=labels, state='readonly', width=max(map(len, labels)) + 1)
        self.ui_box.set(UI_LANGUAGE_LABELS[self.cat.lang])
        self.ui_box.bind('<<ComboboxSelected>>', self.pick_language)
        self.ui_box.pack(side='left')
        self.body = ttk.Frame(root, padding=PAD)
        self.body.pack(fill='both', expand=True)
        self.scroll_areas = {}
        self.frames = {'form': self.build_form(), 'preview': self.build_preview(), 'run': self.build_run(),
                       'finish': self.build_finish()}
        self.merge_preview = None
        self.update_info = None          # the newer release the background check found, or None
        self.update_done = not check_updates
        self.update_polls = 0
        self.vars['lang'].set(self.lang_label(self.lang_code))
        self.vars['dest'].trace_add('write', lambda *_: self.refresh_form())
        self.show('form')
        if check_updates:
            self.start_update_check()
        if rebuild:
            self.bind_text(self.title, 'text', 'ui.self_update_title' if self_update else 'ui.rebuild_title')
            self.vars['dest'].set(str(rebuild))
            # The preview is for archives that still need their one full merge; a new mod list or order of prepared
            # archives merges only the shared files, which takes seconds, so the rebuild starts at once.
            if merge.unprepared(Path(rebuild), self.layout.tkmerge):
                self.open_merge_preview(Path(rebuild))
            else:
                root.after(POLL_MS, self.start)
        else:
            # recorded sources fill only empty fields; dest goes last, its trace runs refresh_form (update hint and
            # recorded language). In update mode filled files are harmless: Extract.current hashes one only when its
            # size or mtime differ from the recorded ones.
            last = load_recent()
            self.recorded = {n: last[n] for n in ('base', 'update') if n in last and not self.vars[n].get().strip()}
            for name in ('base', 'update', 'keys', 'firmware', 'dest'):
                if name in last and not self.vars[name].get().strip():
                    self.set_prefill(name, last[name])

    # ---- text -----------------------------------------------------------------------------------------------------

    def bind_text(self, widget, option, id, **params):
        self.bound.append((widget, option, id, params))
        widget.configure(**{option: self.cat(id, **params)})

    def label(self, parent, id, **kw):
        w = ttk.Label(parent, **kw)
        self.bind_text(w, 'text', id)
        return w

    def button(self, parent, id, command, **kw):
        w = ttk.Button(parent, command=command, **kw)
        self.bind_text(w, 'text', id)
        return w

    def retext(self):
        self.root.title(self.cat('ui.title'))
        for widget, option, id, params in self.bound:
            widget.configure(**{option: self.cat(id, **params)})
        self.fill_languages()
        self.refresh_form()
        self.refresh_run()
        self.refresh_finish()
        self.render_log()

    def pick_language(self, _event=None):
        self.ui_var.set(UI_LANGUAGES[self.ui_box.current()])
        self.switch_language()

    def switch_language(self):
        self.cat.set_language(self.ui_var.get())
        self.ui_box.set(UI_LANGUAGE_LABELS[self.ui_var.get()])
        code = self.selected_lang()
        self.retext()
        self.vars['lang'].set(self.lang_label(code))
        self.fit(shrink=True)

    def lang_label(self, code):
        return self.cat('lang.' + code)

    def fill_languages(self):
        code = self.selected_lang()
        self.lang_box.configure(values=[self.lang_label(c) for c in ini.LANGUAGES])
        self.vars['lang'].set(self.lang_label(code))

    def selected_lang(self):
        """The game language code behind the combobox text (kept when it is not one of the labels)."""
        shown = self.vars['lang'].get()
        for code in ini.LANGUAGES:
            for lang in UI_LANGUAGES:
                if shown == Catalog(lang)('lang.' + code):
                    return code
        return self.lang_code

    # ---- screens --------------------------------------------------------------------------------------------------

    def show(self, name):
        if name != 'run' and hasattr(self, 'progress_visual'):
            self.progress_visual.stop()
        for f in self.frames.values():
            f.pack_forget()
        self.frames[name].pack(fill='both', expand=True)
        self.screen = name
        self.fit(shrink=True)

    def fit(self, shrink=False):
        """Size the window: the width of the widest screen (an unpacked frame still reports the size its children ask
        for), so a screen or language switch does not move the buttons sideways, and the height of the shown screen,
        so no screen carries the empty band of a taller one. Every text change that can add lines calls it again, or
        pack takes the missing height from the button bars. Without `shrink` the window only grows and a size the user
        dragged it to stays; a screen or language switch and closing the details or the log shrink it to fit. A screen
        taller than the display scrolls its content while its action bar remains outside the viewport."""
        self.root.update_idletasks()
        widths_changed = [area.natural() for area in self.scroll_areas.values()]
        if any(widths_changed):
            self.root.update_idletasks()
        widths = [f.winfo_reqwidth() for f in self.frames.values()]
        shown = self.frames[self.screen] if self.screen else max(self.frames.values(), key=lambda f: f.winfo_reqheight())
        chrome = self.root.winfo_reqheight() - self.body.winfo_reqheight()   # the title row above the body
        w = max(self.root.winfo_reqwidth(), max(widths) + 2 * PAD)
        h = chrome + shown.winfo_reqheight() + 2 * PAD
        area = self.scroll_areas.get(self.screen)
        if area:
            h += area.content.winfo_reqheight() - area.canvas.winfo_reqheight()
        # Leave room for window decorations and the desktop's panels. Content scrolls; the footer stays visible.
        limit = max(1, self.root.winfo_screenheight() - dpi.px(80))
        if area:
            changed = area.limit_height(area.content.winfo_reqheight() - max(0, h - limit))
            h = min(h, limit)
            if changed:
                self.root.update_idletasks()
                w = max(w, shown.winfo_reqwidth() + 2 * PAD)
        # refresh_run calls it on every poll: leave the window alone while nothing grew
        if (w, h) == self.fitted and (not shrink or self.root.winfo_height() == h):
            return
        self.fitted = (w, h)
        self.root.minsize(w, h)
        self.root.geometry(f'{max(w, self.root.winfo_width())}x{h if shrink else max(h, self.root.winfo_height())}')

    def scroll_content(self, parent, name):
        area = ScrollArea(parent)
        area.pack(fill='both', expand=True)
        self.scroll_areas[name] = area
        return area.content

    def notice(self, parent):
        w = ttk.Label(parent, style='Notice.TLabel', wraplength=WRAP, justify='left')
        self.bind_text(w, 'text', 'ui.notice')
        return w

    def section(self, grid, row, id, top):
        """A section title across the form grid with a rule after it."""
        head = ttk.Frame(grid)
        head.grid(row=row, column=0, columnspan=3, sticky='ew', pady=(top, dpi.px(2)))
        self.label(head, id, style='Section.TLabel').pack(side='left')
        ttk.Separator(head).pack(side='left', fill='x', expand=True, padx=(dpi.px(8), 0), pady=(dpi.px(2), 0))

    def build_form(self):
        f = ttk.Frame(self.body)
        gap = dpi.px(4)   # between the form's rows
        # The footer goes first so pack shrinks the text above it, never the button. The notice sits next to Start,
        # where the player looks before the build begins, in quiet text instead of a banner over the form.
        bar = ttk.Frame(f)
        bar.pack(side='bottom', fill='x', pady=(dpi.px(12), 0))
        self.start_button = self.button(bar, 'ui.start', self.start, style='Main.TButton')
        self.start_button.pack(side='right', anchor='s')
        self.label(bar, 'ui.notice', style='Muted.TLabel', wraplength=dpi.px(470),
                   justify='left').pack(side='left', anchor='w', padx=(0, dpi.px(12)))
        ttk.Separator(f).pack(side='bottom', fill='x', pady=(dpi.px(10), 0))
        # The status lines sit on the footer: a window taller than the form leaves its spare height above them
        self.form_error = ttk.Label(f, style='Err.TLabel', wraplength=WRAP, justify='left')
        self.form_error.pack(side='bottom', anchor='w', pady=(dpi.px(4), 0))
        self.update_hint = ttk.Label(f, style='Status.TLabel', wraplength=WRAP, justify='left')
        self.update_hint.pack(side='bottom', anchor='w', pady=(dpi.px(8), 0))
        content = self.scroll_content(f, 'form')
        self.form_intro = self.label(content, 'ui.intro', wraplength=WRAP, justify='left')
        self.form_intro.pack(anchor='w', pady=(0, dpi.px(4)))
        # A newer release's line: filled by the background check at start, and clicked to open the release page. It is
        # packed only when there is one, under the intro, so an up-to-date window keeps its height.
        self.update_line = ttk.Label(content, style='Link.TLabel', cursor='hand2', takefocus=True, wraplength=WRAP,
                                     justify='left')
        for seq in ('<Button-1>', '<Return>', '<space>'):
            self.update_line.bind(seq, self.open_release)
        grid = ttk.Frame(content)
        grid.pack(fill='x')
        grid.columnconfigure(1, weight=1)
        self.section(grid, 0, 'ui.section_files', dpi.px(6))
        rows = (('base', 'ui.base', 'ui.pick_game'), ('update', 'ui.update', 'ui.pick_update'),
                ('keys', 'ui.keys', 'ui.pick_keys'))
        self.form_rows = {}
        for i, (name, label_id, pick_id) in enumerate(rows, start=1):
            lab = self.label(grid, label_id)
            lab.grid(row=i, column=0, sticky='w', pady=gap, padx=(0, dpi.px(12)))
            ttk.Entry(grid, textvariable=self.vars[name]).grid(row=i, column=1, sticky='ew', pady=gap)
            b = self.button(grid, 'ui.browse', lambda n=name, p=pick_id: self.pick_file(n, p))
            b.grid(row=i, column=2, padx=(dpi.px(8), 0))
            self.form_rows[name] = lab
        i = len(rows) + 1
        self.section(grid, i, 'ui.section_install', dpi.px(12))
        i += 1
        self.label(grid, 'ui.game_language').grid(row=i, column=0, sticky='w', pady=gap, padx=(0, dpi.px(12)))
        self.lang_box = ttk.Combobox(grid, textvariable=self.vars['lang'], state='readonly', width=30)
        self.lang_box.grid(row=i, column=1, sticky='w', pady=gap)
        self.lang_touched = False
        self.lang_box.bind('<<ComboboxSelected>>', lambda _e: setattr(self, 'lang_touched', True))
        self.fill_languages()
        self.label(grid, 'ui.dest').grid(row=i + 1, column=0, sticky='w', pady=gap, padx=(0, dpi.px(12)))
        ttk.Entry(grid, textvariable=self.vars['dest']).grid(row=i + 1, column=1, sticky='ew', pady=gap)
        self.button(grid, 'ui.browse', self.pick_dest).grid(row=i + 1, column=2, padx=(dpi.px(8), 0))
        # Optional settings (firmware, DLSS/FSR toggles, device preset) and explanations stay behind Options & details
        # so the standard view focuses on the five fields most players actually pick; defaults stay auto-detected.
        self.details_toggle = ttk.Label(content, style='Link.TLabel', cursor='hand2', takefocus=True)
        self.bind_text(self.details_toggle, 'text', 'ui.options_toggle')
        for seq in ('<Button-1>', '<Return>', '<space>'):
            self.details_toggle.bind(seq, lambda _e: self.toggle_details())
        self.details_toggle.pack(anchor='w', pady=(dpi.px(12), 0))
        self.details = ttk.Frame(content)   # packed after the link when open; no holder frame, as an emptied Tk frame keeps
        # the height its last child gave it
        fw_grid = ttk.Frame(self.details)
        fw_grid.pack(fill='x', pady=(dpi.px(6), 0))
        fw_grid.columnconfigure(1, weight=1)
        self.label(fw_grid, 'ui.firmware').grid(row=0, column=0, sticky='w', pady=gap, padx=(0, dpi.px(12)))
        ttk.Entry(fw_grid, textvariable=self.vars['firmware']).grid(row=0, column=1, sticky='ew', pady=gap)
        self.button(fw_grid, 'ui.browse', self.pick_firmware).grid(row=0, column=2, padx=(dpi.px(8), 0))
        # On by default and named with its source and licence: the player sees what is downloaded and can untick it.
        # The one-line GPU cost comes from gfx_costs.h.
        costs = load_gfx_costs(self.layout.runtime)
        self.dlss_var = tk.BooleanVar(value=True)
        dlss = ttk.Checkbutton(self.details, variable=self.dlss_var)
        self.bind_text(dlss, 'text', 'ui.dlss')
        dlss.pack(anchor='w', pady=(dpi.px(8), 0))
        if 'TOTK_DLSS' in costs:
            ttk.Label(self.details, text=costs['TOTK_DLSS'], style='Muted.TLabel',
                      wraplength=WRAP - dpi.px(32), justify='left').pack(anchor='w', padx=(dpi.px(22), 0))
        # Ticked by default with an AMD display adapter only (guilogic.fsr_default); the player can tick it on any GPU.
        self.fsr_var = tk.BooleanVar(value=fsr_default(screens.windows_adapter_names()))
        fsr = ttk.Checkbutton(self.details, variable=self.fsr_var)
        self.bind_text(fsr, 'text', 'ui.fsr')
        fsr.pack(anchor='w', pady=(dpi.px(4), 0))
        if 'TOTK_SCENE_UPSCALER' in costs:
            ttk.Label(self.details, text=costs['TOTK_SCENE_UPSCALER'], style='Muted.TLabel',
                      wraplength=WRAP - dpi.px(32), justify='left').pack(anchor='w', padx=(dpi.px(22), 0))
        # Per-device recommended preset: ticked on fresh installs, with a one-click reset button for existing installs.
        self.detected_preset = presets.detect_current()
        preset_row = ttk.Frame(self.details)
        preset_row.pack(fill='x', pady=(dpi.px(8), 0))
        self.preset_var = tk.BooleanVar(value=True)
        preset_chk = ttk.Checkbutton(preset_row, variable=self.preset_var)
        self.bind_text(preset_chk, 'text', 'ui.preset', device=self.detected_preset.label)
        preset_chk.pack(side='left', anchor='w')
        self.preset_reset_btn = self.button(preset_row, 'ui.preset_reset', self.reset_preset_now)
        self.preset_reset_btn.pack(side='right')
        ttk.Label(self.details, text=self.detected_preset.summary, style='Muted.TLabel',
                  wraplength=WRAP - dpi.px(32), justify='left').pack(anchor='w', padx=(dpi.px(22), 0))
        # The recomp no-cel-shading changes for ZGW's Zelda (steps.py, ZgwSkin): ticked by default, and set from the
        # install folder's totk.ini while the player has not touched it (refresh_form). They are made only when ZGW is
        # among the mods; the help text below credits the ZGW team.
        self.zgw_var = tk.BooleanVar(value=True)
        self.zgw_touched = False
        zgw = ttk.Checkbutton(self.details, variable=self.zgw_var, command=lambda: setattr(self, 'zgw_touched', True))
        self.bind_text(zgw, 'text', 'ui.zgw_skin')
        zgw.pack(anchor='w', pady=(dpi.px(8), 0))
        # A Start menu entry is always made after an install that ends ok (App.poll); the desktop one is this tick box.
        self.desktop_var = tk.BooleanVar(value=True)
        if os.name == 'nt' or sys.platform == 'linux':
            desktop = ttk.Checkbutton(self.details, variable=self.desktop_var)
            self.bind_text(desktop, 'text', 'ui.desktop_shortcut')
            desktop.pack(anchor='w', pady=(dpi.px(8), 0))
        ttk.Separator(self.details).pack(fill='x', pady=(dpi.px(10), dpi.px(4)))
        for id in ('ui.dlss_help', 'ui.fsr_help', 'ui.zgw_skin_help', 'ui.formats_help', 'ui.compressed_help',
                   'ui.firmware_help', 'ui.keys_private'):
            self.label(self.details, id, style='Muted.TLabel', wraplength=WRAP - dpi.px(16),
                       justify='left').pack(anchor='w', pady=(dpi.px(6), 0))
        self.details_open = False
        return f

    def toggle_details(self):
        self.details_open = not self.details_open
        if self.details_open:
            self.details.pack(after=self.details_toggle, fill='x', padx=(dpi.px(16), 0))
        else:
            self.details.pack_forget()
        self.bound = [b for b in self.bound if b[0] is not self.details_toggle]
        self.bind_text(self.details_toggle, 'text', 'ui.options_hide' if self.details_open else 'ui.options_toggle')
        self.fit(shrink=not self.details_open)

    def build_run(self):
        f = ttk.Frame(self.body)
        bar = ttk.Frame(f)
        bar.pack(side='bottom', fill='x', pady=(dpi.px(8), 0))
        self.cancel_button = self.button(bar, 'ui.cancel', self.cancel)
        self.cancel_button.pack(side='right')
        self.run_details_toggle = self.button(bar, 'ui.show_details', self.toggle_run_details)
        self.run_details_toggle.pack(side='left')
        self.log_toggle = self.button(bar, 'ui.show_log', self.toggle_log)
        self.log_toggle.pack(side='left', padx=(dpi.px(8), 0))
        content = self.scroll_content(f, 'run')
        self.run_header = ttk.Label(content, wraplength=WRAP, style='Muted.TLabel')
        self.run_header.pack(anchor='w')
        hero = ttk.Frame(content)
        hero.pack(fill='x', pady=(dpi.px(10), dpi.px(8)))
        hero_left = ttk.Frame(hero)
        hero_left.pack(side='left', fill='x', expand=True)
        self.step_badge = ttk.Label(hero_left, style='Muted.TLabel')
        self.step_badge.pack(anchor='w')
        self.step_title = ttk.Label(hero_left, style='StepTitle.TLabel', wraplength=WRAP - dpi.px(90), justify='left')
        self.step_title.pack(anchor='w', pady=(dpi.px(2), 0))
        self.percent_label = ttk.Label(hero, style='Percent.TLabel')
        self.percent_label.pack(side='right', anchor='s', padx=(dpi.px(12), 0))
        self.progress_visual = ProgressVisual(content, dark=self.dark)
        self.progress_visual.pack(fill='x', pady=(0, dpi.px(8)))
        detail_row = ttk.Frame(content)
        detail_row.pack(fill='x', pady=(0, dpi.px(4)))
        self.phase_label = ttk.Label(detail_row, wraplength=WRAP - dpi.px(160), justify='left')
        self.phase_label.pack(side='left', anchor='w')
        self.eta_label = ttk.Label(detail_row, style='Muted.TLabel', justify='right')
        self.eta_label.pack(side='right', anchor='e', padx=(dpi.px(12), 0))
        self.warn_label = ttk.Label(content, wraplength=WRAP, justify='left', foreground=self.warning)
        self.warn_label.pack(anchor='w', pady=(dpi.px(4), 0))
        self.run_details_frame = ttk.Frame(content)
        self.step_rows = {}
        self.steps_box = ttk.Frame(self.run_details_frame)
        self.steps_box.pack(fill='x', pady=(dpi.px(6), dpi.px(4)))
        self.space_label = ttk.Label(self.run_details_frame, style='Muted.TLabel', wraplength=WRAP, justify='left')
        self.space_label.pack(anchor='w')
        self.run_details_open = False
        self.log_frame = ttk.Frame(content)
        self.log = tk.Text(self.log_frame, height=10, wrap='word', state='disabled', font=(self.mono_font, 9))
        scroll = ttk.Scrollbar(self.log_frame, command=self.log.yview)
        self.log.configure(yscrollcommand=scroll.set)
        scroll.pack(side='right', fill='y')
        self.log.pack(side='left', fill='both', expand=True)
        self.log_open = False
        return f

    def build_preview(self):
        f = ttk.Frame(self.body)
        bar = ttk.Frame(f)
        bar.pack(side='bottom', fill='x', pady=(dpi.px(12), 0))
        self.preview_start_btn = self.button(bar, 'ui.merge_start', self.start, style='Main.TButton')
        self.preview_start_btn.pack(side='right')
        self.preview_cancel_btn = self.button(bar, 'ui.cancel', self.cancel_preview)
        self.preview_cancel_btn.pack(side='right', padx=(0, dpi.px(8)))
        content = self.scroll_content(f, 'preview')
        self.preview_title = self.label(content, 'ui.merge_preview_title', style='Section.TLabel')
        self.preview_title.pack(anchor='w')
        self.preview_status = ttk.Label(content, wraplength=WRAP, justify='left')
        self.preview_status.pack(anchor='w', pady=(dpi.px(6), dpi.px(4)))
        self.preview_mods = ttk.Label(content, wraplength=WRAP, justify='left', font=(self.mono_font, 9))
        self.preview_mods.pack(anchor='w', pady=(dpi.px(4), dpi.px(6)))
        self.preview_time = ttk.Label(content, style='Status.TLabel', wraplength=WRAP, justify='left')
        self.preview_time.pack(anchor='w', pady=(dpi.px(2), dpi.px(2)))
        self.preview_space = ttk.Label(content, wraplength=WRAP, justify='left')
        self.preview_space.pack(anchor='w', pady=(dpi.px(2), dpi.px(4)))
        self.preview_warn = ttk.Label(content, wraplength=WRAP, justify='left', foreground=self.warning)
        self.preview_warn.pack(anchor='w', pady=(dpi.px(2), 0))
        return f

    def open_merge_preview(self, dest):
        self.merge_preview = None
        self.preview_status.configure(text=self.cat('ui.merge_inspecting'))
        self.preview_mods.configure(text='')
        self.preview_time.configure(text='')
        self.preview_space.configure(text='')
        self.preview_warn.configure(text='')
        self.preview_start_btn.configure(state='disabled')
        self.show('preview')

        def worker():
            try:
                prev = merge.inspect_and_estimate(self.layout.tkmerge, dest)
                err = None
            except Exception as e:
                prev, err = None, str(e)
            self.root.after(0, lambda: self.apply_merge_preview(prev, err))

        threading.Thread(target=worker, daemon=True).start()

    def apply_merge_preview(self, prev, err):
        if err or prev is None:
            self.preview_status.configure(text=self.cat('ui.merge_inspect_error', detail=err or 'helper unavailable'))
            self.preview_start_btn.configure(state='normal')
            self.fit()
            return
        self.merge_preview = prev
        self.preview_status.configure(text=self.cat('ui.merge_preview_summary',
                                                    count=len(prev.mods),
                                                    entries=f'{prev.total_entries:,}'))
        mod_lines = []
        for m in prev.mods:
            ver = f' v{m.version}' if m.version else ''
            mod_lines.append(f'• {m.title}{ver} ({m.name}) — {m.changelog_entries:,} entries, {m.uncompressed_bytes / 1e9:.2f} GB')
        self.preview_mods.configure(text='\n'.join(mod_lines))

        lo = merge.format_duration(prev.est_merge_low_s)
        hi = merge.format_duration(prev.est_merge_high_s)
        time_lines = [self.cat('ui.merge_time_preview', low=lo, high=hi)]
        if prev.needs_code_rebuild and prev.est_rebuild_s > 0:
            time_lines.append(self.cat('ui.merge_rebuild_preview', time=merge.format_duration(prev.est_rebuild_s)))
        self.preview_time.configure(text='\n'.join(time_lines))

        self.preview_space.configure(text=self.cat('ui.merge_space_preview',
                                                   need=f'{prev.need_bytes / 1e9:.1f}',
                                                   free=f'{prev.free_bytes / 1e9:.1f}'))
        warns = list(prev.warnings)
        for fp in prev.filtered_plugins:
            warns.append(self.cat('warn.merge_plugin_filtered', mod=fp.mod, file=fp.file, kind=fp.kind))
        if not prev.space_ok:
            warns.append(self.cat('check.disk_space', path=self.vars['dest'].get(),
                                  need_gb=f'{prev.need_bytes / 1e9:.1f}', free_gb=f'{prev.free_bytes / 1e9:.1f}'))
        self.preview_warn.configure(text='\n'.join(warns))
        self.preview_start_btn.configure(state='normal' if prev.space_ok else 'disabled')
        self.fit()

    def cancel_preview(self):
        self.model = Model()
        self.model.dest = self.vars['dest'].get().strip()
        self.model.result = 'cancelled'
        self.note_update_failure()
        self.set_finish_details(False)
        self.refresh_finish()
        self.show('finish')

    def build_finish(self):
        f = ttk.Frame(self.body)
        bar = ttk.Frame(f)
        bar.pack(side='bottom', fill='x', pady=(dpi.px(12), 0))
        self.button(bar, 'ui.close', self.on_close).pack(side='right')
        self.open_button = self.button(bar, 'ui.open_folder', self.open_folder)
        self.open_button.pack(side='right', padx=(0, dpi.px(8)))
        self.back_button = self.button(bar, 'ui.back', lambda: self.show('form'))
        self.back_button.pack(side='left')
        if self.rebuild:   # a failed or cancelled rebuild: the game starts with the code it has
            self.button(bar, 'ui.start_game', self.start_game).pack(side='right', padx=(0, dpi.px(8)))
        content = self.scroll_content(f, 'finish')
        self.finish_title = ttk.Label(content, style='Title.TLabel', wraplength=WRAP, justify='left')
        self.finish_title.pack(anchor='w')
        self.finish_text = ttk.Label(content, wraplength=WRAP, justify='left')
        self.finish_text.pack(anchor='w', pady=dpi.px(8))
        # The same line as the form's, shown after the install too: the check has answered by then on any network.
        self.finish_update = ttk.Label(content, style='Link.TLabel', cursor='hand2', takefocus=True, wraplength=WRAP,
                                       justify='left')
        for seq in ('<Button-1>', '<Return>', '<space>'):
            self.finish_update.bind(seq, self.open_release)
        self.finish_details_toggle = ttk.Label(content, style='Link.TLabel', cursor='hand2', takefocus=True)
        self.bind_text(self.finish_details_toggle, 'text', 'ui.more_details')
        for seq in ('<Button-1>', '<Return>', '<space>'):
            self.finish_details_toggle.bind(seq, lambda _e: self.toggle_finish_details())
        self.finish_details_toggle.pack(anchor='w', pady=(0, dpi.px(6)))
        self.finish_steps = ttk.Frame(content)
        self.finish_details_open = False
        self.finish_notice = self.notice(content)
        self.finish_notice.pack(fill='x', pady=(dpi.px(8), 0))
        return f

    def set_finish_details(self, open_now):
        self.finish_details_open = bool(open_now)
        if self.finish_details_open:
            self.finish_steps.pack(after=self.finish_details_toggle, fill='x', pady=(0, dpi.px(8)))
        else:
            self.finish_steps.pack_forget()
        self.bound = [b for b in self.bound if b[0] is not self.finish_details_toggle]
        self.bind_text(self.finish_details_toggle, 'text',
                       'ui.fewer_details' if self.finish_details_open else 'ui.more_details')

    def toggle_finish_details(self):
        self.set_finish_details(not self.finish_details_open)
        self.fit(shrink=not self.finish_details_open)

    # ---- form -----------------------------------------------------------------------------------------------------

    def form(self):
        form = Form(base=self.vars['base'].get(), update=self.vars['update'].get(), keys=self.vars['keys'].get(),
                    firmware=self.vars['firmware'].get(), lang=self.selected_lang(), dest=self.vars['dest'].get(),
                    dlss=self.dlss_var.get(), fsr=self.fsr_var.get(), preset=self.preset_var.get(),
                    zgw_skin=self.zgw_var.get())
        # an installed game keeps the language totk.ini holds now (steps.py requested_lang), automatic included: the
        # player may have changed it in the game's menu or the Companion since the install recorded one
        if not self.lang_touched and form.update_mode():
            form.lang = ''
        return form

    def reset_preset_now(self):
        """One-click reset: write the detected recommended preset into an existing install folder's totk.ini."""
        self.preset_var.set(True)
        dest = self.vars['dest'].get().strip()
        if dest and (Path(dest) / 'totk.ini').is_file():
            try:
                lang = self.form().lang or ini.read_language(dest, automatic=True) or self.selected_lang()
                ini.write(Path(dest), lang, self.layout.ini_example,
                          preset=self.detected_preset.settings, force_preset=True)
                self.update_hint.configure(text=self.cat('ui.preset_reset_done', device=self.detected_preset.label))
                self.fit()
            except OSError as e:
                self.form_error.configure(text=self.cat('cleanup.ini_failed', detail=str(e)))
                self.fit()

    def set_prefill(self, name, value):
        self.programmatic = True
        try:
            self.vars[name].set(value)
        finally:
            self.programmatic = False

    def match_prefill(self, state):
        """Prefilled base/update stay only while the chosen install recorded the same file (name and size, one stat);
        another install would otherwise extract again from them. Fields the user touched are left alone."""
        for name, value in self.recorded.items():
            if name in self.touched:
                continue
            keep = True
            if state is not None:
                known = (state.get('inputs') or {}).get(name)
                try:
                    keep = (isinstance(known, dict) and Path(value).name == known.get('name')
                            and Path(value).stat().st_size == known.get('size'))
                except (OSError, ValueError):
                    keep = False
            want = value if keep else ''
            if self.vars[name].get() != want:
                self.set_prefill(name, want)

    def refresh_form(self):
        form = self.form()
        state = form.installed_state()
        self.match_prefill(state)
        dest = form.dest.strip()
        if dest and not self.zgw_touched:
            self.zgw_var.set(ini.zgw_skin_value(Path(dest)) not in ini.ZGW_SKIN_OFF)
        if state is not None:
            self.update_hint.configure(text=self.cat('ui.update_mode'))
            recorded = ini.installed_language(Path(dest), state)
            if recorded in ini.LANGUAGES and not self.lang_touched:
                self.vars['lang'].set(self.lang_label(recorded))
        else:
            self.update_hint.configure(text='')
        self.fit()

    def pick_file(self, name, pick_id):
        # One filter for every game file: the setup tells an NSZ or XCZ from a plain file by its content (Check.unpack)
        types = [(self.cat('ui.type_game'), '*.nsp *.xci *.nsz *.xcz'), (self.cat('ui.type_all'), '*.*')]
        if name == 'keys':
            types = [(self.cat('ui.type_keys'), '*.keys'), (self.cat('ui.type_all'), '*.*')]
        path = filedialog.askopenfilename(title=self.cat(pick_id), filetypes=types)
        if path:
            self.vars[name].set(os.path.normpath(path))

    def pick_firmware(self):
        path = filedialog.askdirectory(title=self.cat('ui.pick_firmware'), mustexist=True)
        if path:
            self.vars['firmware'].set(os.path.normpath(path))

    def pick_dest(self):
        path = filedialog.askdirectory(title=self.cat('ui.pick_dest'), mustexist=False)
        if path:
            self.vars['dest'].set(os.path.normpath(path))

    # ---- run ------------------------------------------------------------------------------------------------------

    def start(self):
        form = self.form()
        problems = form.problems()
        if problems:
            if 'ui.missing_firmware' in problems and not self.details_open:
                self.toggle_details()
            self.form_error.configure(text=' '.join(self.cat(p) for p in problems))
            self.fit()
            return
        self.form_error.configure(text='')
        recent.save(form.dest, {name: getattr(form, name) for name in recent.SOURCES})
        # in a repository the Python running this window: the tools' embeddable Python there has no ._pth entry for
        # the repository, so `-m installer` would not find the package
        python = Path(sys.executable) if self.layout.dev else self.layout.python
        command = form.command(python, root=self.layout.root if self.layout.dev else None,
                               temp=self.run_args.get('temp'), verify_hashes=self.run_args.get('verify', False))
        self.begin(command, self.layout.root)

    def begin(self, command, cwd):
        self.model = Model()
        self.model.dest = self.vars['dest'].get().strip()
        self.clear_log()
        self.build_step_rows(self.model.steps)
        self.cancel_button.configure(state='normal')
        self.bound = [b for b in self.bound if b[0] is not self.cancel_button]
        self.bind_text(self.cancel_button, 'text', 'ui.cancel')
        self.show('run')
        self.refresh_run()
        self.process = Process(command, cwd=cwd, helper_python=self.layout.python)
        self.root.after(POLL_MS, self.poll)

    def build_step_rows(self, steps):
        for w in self.steps_box.winfo_children():
            w.destroy()
        self.step_rows = {}
        for s in steps:
            row = ttk.Frame(self.steps_box)
            row.pack(fill='x', pady=dpi.px(1))
            glyph = ttk.Label(row, width=3)
            glyph.pack(side='left')
            name = ttk.Label(row)
            name.pack(side='left')
            self.step_rows[s] = (glyph, name)

    def poll(self):
        if self.process is None:
            return
        try:
            while True:
                line = self.process.lines.get_nowait()
                if line is not None:
                    self.feed(line)
        except Exception:
            pass
        code = self.process.poll()
        self.refresh_run()
        if code is None:
            self.root.after(POLL_MS, self.poll)
            return
        self.model.finish(code)
        self.process = None
        self.note_update_failure()
        # a rebuild starts the game by itself, unless the player has to read a warning first (the page has Start game)
        if self.rebuild and self.model.result == 'ok' and not self.closing and not self.build_warnings():
            if self.no_start:
                self.root.destroy()
            else:
                self.start_game()
            return
        self.refresh_run()
        self.set_finish_details(self.model.result == 'failed')
        self.refresh_finish()
        self.show('finish')
        if not self.closing and self.model.result == 'ok' and not self.rebuild:
            self.make_shortcuts()
        if self.closing:
            self.root.destroy()

    def note_update_failure(self):
        """A self-update's install that did not end ok: its reason, in English, and the install log's path into the
        install folder's logs/update-fail.log (selfupdate.py log_failure), where the game's own update failures go."""
        m = self.model
        if not self.self_update or m.result in (None, 'ok'):
            return
        from .selfupdate import log_failure, read_status
        if m.result == 'cancelled':
            reason = 'the install was cancelled or its window closed; the game keeps the release it had'
        else:
            err = m.error or ('ui.process_died', {'code': m.exit_code}, None)
            try:
                reason = Catalog('en')(err[0], **err[1]) + f'  [{err[0]}]'
            except Exception:
                reason = str(err[0])
            if err[2]:
                reason = f'step {err[2]}: {reason}'
        if m.log_path:
            reason += f'\nfull install log: {m.log_path}'
        # the release the game ran when it staged this one: the kit's VERSION may already be the new one's
        installed = str(read_status(self.rebuild).get('local') or '')
        log_failure(self.rebuild, 'install', reason.replace('\n', '\n   '), installed, self.layout.release)

    def make_shortcuts(self):
        """After an install from the window that ended ok: the Start menu entry, and the desktop shortcut when ticked.
        A rebuild or a self-update never gets here (poll starts the game instead), so shortcuts the player deleted stay
        deleted. A folder that refuses one is a warning: the install itself is done."""
        dest = self.model.dest or self.vars['dest'].get().strip()   # the CLI's start event names the resolved folder
        if not dest or not (os.name == 'nt' or sys.platform == 'linux'):
            return
        from .shortcuts import create_shortcuts
        errors = create_shortcuts(Path(dest), start_menu=True, desktop=self.desktop_var.get())
        if errors:
            messagebox.showwarning(self.cat('ui.title'), self.cat('ui.shortcut_warning') + '\n\n' + '\n'.join(errors),
                                   parent=self.root)

    def feed(self, line):
        """One stdout line of the CLI: an event updates the model and the log, anything else goes to the log as is."""
        event = parse_line(line)
        if event is None:
            if line.strip():
                self.log_entries.append(line.rstrip())
                self.append_log(line.rstrip())
            return
        before = list(self.model.steps)
        self.model.apply(event)
        if self.model.steps != before:
            self.build_step_rows(self.model.steps)
        self.log_entries.append(event)
        self.append_log(describe_event(self.cat, event))

    def refresh_run(self):
        m = self.model
        if list(self.step_rows) != list(m.steps):
            self.build_step_rows(m.steps)
        for s, (glyph, name) in self.step_rows.items():
            state = m.states.get(s, PENDING)
            glyph.configure(text=GLYPH[state], foreground=self.colors[state])
            name.configure(text=self.cat('step.' + s) + (f'  ({self.cat("ui.state_" + state)})'
                                                          if state in (SKIPPED, FAILED) else ''),
                           font=(self.ui_font, 10, 'bold') if state == RUNNING else (self.ui_font, 10))
        mode = m.mode or 'install'
        header = 'ui.running_' + (mode if mode in ('install', 'resume', 'update') else 'install')
        self.run_header.configure(text=self.cat(header if self.no_start or not self.rebuild else 'ui.running_rebuild'))
        cur_idx, total_active = m.active_step_position()
        self.step_badge.configure(text=self.cat('ui.step_counter', current=cur_idx, total=total_active)
                                  if cur_idx > 0 and total_active > 0 else '')
        if m.current:
            self.step_title.configure(text=self.cat('step.' + m.current))
        elif m.result in ('ok', 'failed', 'cancelled'):
            self.step_title.configure(text=self.cat('ui.result_' + m.result))
        else:
            self.step_title.configure(text='')
        if m.current and m.phase:
            text = self.cat(f'phase.{m.current}.{m.phase}')
            if m.total:
                text += '  ·  ' + amount(self.cat, m.done, m.total, m.unit)
        elif m.current:
            text = ''
        else:
            text = ''
        self.phase_label.configure(text=text)
        self.eta_label.configure(text=m.eta_text(self.cat))
        overall = m.overall_fraction()
        self.percent_label.configure(text=f'{round(overall * 100)}%' if overall is not None else '')
        stages = [(s, m.states.get(s, PENDING)) for s in m.active_steps()]
        bar_state = DONE if m.result == 'ok' else FAILED if m.result == 'failed' else RUNNING
        self.progress_visual.update_state(stages, overall, state=bar_state,
                                          phase_active=(m.current is not None and m.fraction() is None))
        self.space_label.configure(text=m.need_text(self.cat))
        self.warn_label.configure(text='\n'.join(self.cat(i, **p) for i, p in m.warnings))
        self.fit()   # new step rows and warnings make the screen taller

    def toggle_run_details(self):
        self.run_details_open = not self.run_details_open
        if self.run_details_open:
            self.run_details_frame.pack(after=self.warn_label, fill='x', pady=(dpi.px(4), 0))
        else:
            self.run_details_frame.pack_forget()
        self.bound = [b for b in self.bound if b[0] is not self.run_details_toggle]
        self.bind_text(self.run_details_toggle, 'text',
                       'ui.hide_details' if self.run_details_open else 'ui.show_details')
        self.fit(shrink=not self.run_details_open)

    def toggle_log(self):
        self.log_open = not self.log_open
        if self.log_open:
            self.log_frame.pack(fill='both', expand=True, pady=(dpi.px(8), 0))
        else:
            self.log_frame.pack_forget()
        self.bound = [b for b in self.bound if b[0] is not self.log_toggle]
        self.bind_text(self.log_toggle, 'text', 'ui.hide_log' if self.log_open else 'ui.show_log')
        self.fit(shrink=not self.log_open)

    def clear_log(self):
        self.log_entries = []
        self.render_log()

    def render_log(self):
        """The whole log from the kept events in the current language (raw CLI lines stay as they are)."""
        self.log.configure(state='normal')
        self.log.delete('1.0', 'end')
        for entry in self.log_entries:
            text = entry if isinstance(entry, str) else describe_event(self.cat, entry)
            if text:
                self.log.insert('end', text + '\n')
        self.log.see('end')
        self.log.configure(state='disabled')

    def append_log(self, text):
        if text:
            self.log.configure(state='normal')
            self.log.insert('end', text + '\n')
            self.log.see('end')
            self.log.configure(state='disabled')

    def cancel(self):
        if self.process:
            self.cancel_button.configure(state='disabled')
            self.bound = [b for b in self.bound if b[0] is not self.cancel_button]
            self.bind_text(self.cancel_button, 'text', 'ui.cancelling')
            self.process.cancel()

    def on_close(self):
        if self.process:
            if not messagebox.askyesno(self.cat('ui.title'), self.cat('ui.confirm_cancel')):
                return
            self.closing = True
            self.cancel()
            return
        self.root.destroy()

    # ---- finish ---------------------------------------------------------------------------------------------------

    def build_warnings(self):
        """The warnings that say the game was built without a mod's code or may be built wrong. They stay on the last page:
        the run page, which lists all warnings, is gone when the setup ends."""
        return [w for w in self.model.warnings if w[0] in BUILD_WARNINGS]

    def refresh_finish(self):
        m = self.model
        result = m.result or 'ok'
        self.finish_title.configure(text=self.cat('ui.result_' + result))
        if result == 'ok':
            text = '\n\n'.join([*(self.cat(i, **p) for i, p in self.build_warnings()),
                                self.cat('ui.done_text', dest=m.dest)])
        elif result == 'cancelled':
            text = self.cat('ui.cancelled_text')
        else:
            err = m.error or ('ui.process_died', {'code': m.exit_code}, None)
            text = self.cat(err[0], **err[1]) + f'  [{err[0]}]'
            if m.log_path:
                text += '\n\n' + self.cat('ui.log_file', path=m.log_path)
        self.finish_text.configure(text=text)
        for w in self.finish_steps.winfo_children():
            w.destroy()
        for s in m.steps:
            state = m.states.get(s, PENDING)
            ttk.Label(self.finish_steps, text=f'{GLYPH[state]}  {self.cat("step." + s)}',
                      foreground=self.colors[state]).pack(anchor='w')
        if result == 'ok':
            self.open_button.state(['!disabled'])
        else:
            self.open_button.state(['disabled' if not Path(m.dest or '.').is_dir() else '!disabled'])
        self.fit()   # an error text can be longer than the screen it replaces

    # ---- newer release --------------------------------------------------------------------------------------------

    def start_update_check(self):
        """Ask GitHub once in the background; the event loop shows the answer, and the window never waits for it."""
        def work():
            try:
                self.update_info = updatecheck.available(self.layout.release)
            except Exception:   # no answer must never disturb the setup
                self.update_info = None
            self.update_done = True
        threading.Thread(target=work, daemon=True).start()
        self.root.after(UPDATE_POLL_MS, self.poll_update)

    def poll_update(self):
        if self.closing:
            return
        self.update_polls += 1
        if not self.update_done and self.update_polls < UPDATE_POLLS:
            self.root.after(UPDATE_POLL_MS, self.poll_update)
            return
        if self.update_done and self.update_info:
            self.show_update(self.update_info)

    def show_update(self, info):
        for widget in (self.update_line, self.finish_update):
            self.bind_text(widget, 'text', 'ui.update_available', version=updatecheck.version_number(info['version']))
        self.update_line.pack(anchor='w', after=self.form_intro, pady=(dpi.px(2), 0))
        self.finish_update.pack(anchor='w', after=self.finish_text, pady=(0, dpi.px(8)))
        self.fit()

    def open_release(self, _event=None):
        """The update line: open the newer release's page, whose assets hold the setup and the update download."""
        if self.update_info and self.update_info.get('url'):
            import webbrowser
            webbrowser.open(self.update_info['url'])
        return 'break'

    def start_game(self):
        """Starts the game of the install folder and closes the window."""
        dest = Path(self.vars['dest'].get().strip())
        exe = dest / ('totk.exe' if os.name == 'nt' else 'totk')
        flags = subprocess.DETACHED_PROCESS if os.name == 'nt' else 0
        if exe.is_file():
            subprocess.Popen([str(exe)], cwd=str(dest), creationflags=flags, close_fds=True)
        self.root.destroy()

    def open_folder(self):
        dest = self.model.dest
        if dest and Path(dest).is_dir():
            if os.name == 'nt':
                os.startfile(dest)
            else:
                subprocess.Popen(['xdg-open', dest], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                 start_new_session=True)


# ---- self test ---------------------------------------------------------------------------------------------------

SAMPLE_START = {'type': 'start', 'release': 'selftest', 'mode': 'install', 'dest': 'Z:/selftest/TotK', 'log': 'D:\\log.txt',
                'steps': ['check', 'fonts', 'extract', 'lift', 'compile', 'romfs_patches',
                          'prepare_shaders', 'pc_prompts', 'shapes', 'color_looks', 'dlss', 'fsr', 'cleanup']}
SAMPLE_RUN = [
    SAMPLE_START,
    {'type': 'plan', 'run': ['check', 'fonts', 'extract'], 'skip': {}},
    {'type': 'step', 'step': 'check', 'state': 'started'},
    {'type': 'progress', 'step': 'check', 'phase': 'inputs'},
    {'type': 'space', 'dest': 'Z:/selftest/TotK', 'need': 36_400_000_000, 'free': 210_000_000_000, 'temp': 'C:\\t',
     'temp_need': 0, 'temp_free': 0, 'same_disk': True},
    {'type': 'warning', 'id': 'warn.lang_needs_fonts', 'params': {'lang': 'ko'}},
    {'type': 'step', 'step': 'check', 'state': 'done', 'seconds': 12.0},
    {'type': 'step', 'step': 'extract', 'state': 'started'},
    {'type': 'progress', 'step': 'extract', 'phase': 'copy', 'done': 6_000_000_000, 'total': 16_000_000_000,
     'unit': 'bytes'},
]


SAMPLE_OK = [SAMPLE_START, {'type': 'plan', 'run': ['check', 'extract'], 'skip': {'fonts': 'current', 'lift': 'current',
                                                                       'compile': 'current',
                                                                       'romfs_patches': 'current',
                                                                       'prepare_shaders': 'current',
                                                                       'cleanup': 'not_needed'}},
             {'type': 'step', 'step': 'check', 'state': 'started'},
             {'type': 'step', 'step': 'check', 'state': 'done', 'seconds': 1.0},
             {'type': 'step', 'step': 'extract', 'state': 'started'},
             {'type': 'step', 'step': 'extract', 'state': 'done', 'seconds': 1.0},
             {'type': 'step', 'step': 'fonts', 'state': 'skipped', 'reason': 'current'},
             {'type': 'step', 'step': 'lift', 'state': 'skipped', 'reason': 'current'},
             {'type': 'step', 'step': 'compile', 'state': 'skipped', 'reason': 'current'},
             {'type': 'step', 'step': 'romfs_patches', 'state': 'skipped', 'reason': 'current'},
             {'type': 'step', 'step': 'prepare_shaders', 'state': 'skipped', 'reason': 'current'},
             {'type': 'step', 'step': 'cleanup', 'state': 'done', 'seconds': 0.1},
             {'type': 'end', 'result': 'ok', 'seconds': 3}]


def grab(root, path):
    if ImageGrab is None:
        raise SystemExit('--shots needs Pillow')
    root.attributes('-topmost', True)
    root.update()
    x, y, w, h = root.winfo_rootx(), root.winfo_rooty(), root.winfo_width(), root.winfo_height()
    ImageGrab.grab(bbox=(x, y, x + w, y + h), all_screens=True).save(path)


def selftest(layout, shots=None):
    """Every screen in every language; the window closes itself. Returns 0 when nothing raised."""
    fix_tcl_paths()
    os.environ[recent.ENV] = os.path.join(tempfile.mkdtemp(prefix='totk-selftest-'), 'setup.json')
    root = tk.Tk()
    root.geometry('+60+40')
    app = App(root, 'en', layout)
    steps, mixed = [], []

    def shot(name):
        root.update()
        if shots:
            Path(shots).mkdir(parents=True, exist_ok=True)
            grab(root, Path(shots) / f'{name}.png')

    def run_all():
        for lang in UI_LANGUAGES:
            app.ui_var.set(lang)
            app.switch_language()
            tag = lang
            app.vars['dest'].set('Z:/selftest/TotK')
            app.vars['base'].set('Z:/selftest/totk.xci')
            app.vars['update'].set('Z:/selftest/totk-1.2.1.nsp')
            app.vars['keys'].set('Z:/selftest/prod.keys')
            app.show('form')
            app.start()   # missing files: shows the problems
            steps.append(app.form_error.cget('text'))
            shot(f'form-{tag}')
            app.toggle_details()
            shot(f'form-details-{tag}')
            app.toggle_details()
            app.model = Model()
            app.clear_log()
            app.build_step_rows(app.model.steps)
            app.show('run')
            for e in SAMPLE_RUN:
                app.feed(json.dumps(e))
            app.log_open = False
            app.toggle_log()
            app.refresh_run()
            shot(f'run-{tag}')
            if lang == 'en':   # the log follows the window language: no English line may remain after the switch
                app.ui_var.set('ru')
                app.switch_language()
                text = app.log.get('1.0', 'end')
                mixed.append('Checking' in text or 'Extracting' not in text and 'Распаковка' not in text)
                app.ui_var.set('en')
                app.switch_language()
            app.model = Model()
            for e in SAMPLE_OK:
                app.model.apply(e)
            app.model.dest = 'Z:/selftest/TotK'
            app.model.finish(0)
            app.refresh_finish()
            app.show('finish')
            shot(f'finish-ok-{tag}')
            app.model = Model()
            for e in SAMPLE_RUN[:3] + [{'type': 'error', 'id': 'check.disk_space', 'step': 'check',
                                        'params': {'path': 'Z:/selftest/TotK', 'need_gb': 36.4, 'free_gb': 20.1}},
                                       {'type': 'end', 'result': 'failed', 'seconds': 3}]:
                app.model.apply(e)
            app.model.finish(1)
            app.refresh_finish()
            shot(f'finish-failed-{tag}')
            app.model = Model()
            app.model.finish(3)
            app.refresh_finish()
            shot(f'finish-cancelled-{tag}')
            app.toggle_log()
        root.destroy()

    root.after(200, run_all)
    # never leaves a window open; the walk takes about 45 s alone and longer on a loaded machine or CI runner, so the
    # guard is generous instead of cutting a slow run short (the process exits earlier on success)
    root.after(300_000, root.destroy)
    root.mainloop()
    return 0 if len(steps) == len(UI_LANGUAGES) and all(steps) and mixed == [False] else 1


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--selftest', action='store_true')
    ap.add_argument('--shots', type=Path)
    ap.add_argument('--lang', choices=UI_LANGUAGES)
    ap.add_argument('--root', type=Path)
    ap.add_argument('--rebuild', type=Path)
    ap.add_argument('--self-update', action='store_true')
    ap.add_argument('--no-start', action='store_true')
    args = ap.parse_args(argv)
    layout = layouts.find(args.root)
    if args.selftest:
        return selftest(layout, args.shots)
    fix_tcl_paths()
    root = tk.Tk()
    # resolved now: the game starts the build kit's rebuild with the install folder as '.' and the working folder
    rebuild = args.rebuild.resolve() if args.rebuild else None
    # under RecompLauncher the launcher brings every release, so the window does not ask GitHub for a newer one
    App(root, args.lang or windows_ui_language(), layout, rebuild=rebuild,
        check_updates=not updatecheck.launcher_managed(),
        self_update=bool(rebuild and args.self_update), no_start=args.no_start)
    root.mainloop()
    return 0


if __name__ == '__main__':
    sys.exit(main())
