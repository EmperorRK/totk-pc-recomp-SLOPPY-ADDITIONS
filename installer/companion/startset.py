"""The Start settings page: the totk.ini keys a player picks before the game starts, most of them read only at start.

Each profile has its own (play.py select() keeps them as it keeps the mod list): totk.ini holds those of the profile in
use, so a change in the F1 menu belongs to it as well. Every other key of totk.ini is shared by all profiles.

The values and defaults are those of runtime/cfg.c metas[] (tests/companion_play_test.py compares them). A setting
without a line in totk.ini shows the default the game would use; on a handheld that is its device profile's
(cfg.c "device profiles"), which the page names instead of guessing.
"""
import os
import re

from .. import presets
from .manager import Refused

ON_OFF = (('0', 'Off'), ('1', 'On'))
LANGUAGES = (('en-US', 'English (US)'), ('en-GB', 'English (Europe)'), ('ja', 'Japanese'), ('fr', 'French'),
             ('fr-CA', 'French (Canada)'), ('de', 'German'), ('it', 'Italian'), ('es', 'Spanish'),
             ('es-419', 'Spanish (Latin America)'), ('nl', 'Dutch'), ('pt-BR', 'Portuguese (Brazil)'), ('ru', 'Russian'),
             ('ko', 'Korean'), ('zh-Hans', 'Chinese (Simplified)'), ('zh-Hant', 'Chinese (Traditional)'))
SIZES = ('1280x720', '1280x800', '1600x900', '1920x1080', '1920x1200', '2560x1440', '2560x1600', '3840x2160',
         '2560x1080', '3440x1440', '3840x1600', '5120x1440', '5120x2160')
PERCENT = tuple((str(n), f'{n} %') for n in (50, 100, 150, 200, 300, 400))
RAY_TRACING = 'ray_tracing'
# (group, key, name, hint, default, ((value, label), ...)). A default of None: the game works it out itself.
SETTINGS = (
    ('Picture', 'output_res', 'Game resolution', 'Higher is sharper and asks more of the graphics card', None,
     tuple((s, s.replace('x', ' × ')) for s in SIZES)),
    ('Picture', 'scene_upscaler', 'Upscaler', 'DLSS needs an NVIDIA RTX card, FSR 4 a recent Radeon on Windows', 'off',
     (('off', 'Off'), ('dlss', 'NVIDIA DLSS'), ('fsr3', 'AMD FSR 3.1'), ('fsr4', 'AMD FSR 4'),
      ('taa', 'TAA (any graphics card)'))),
    ('Picture', 'dlss', 'Upscaler mode', 'Used when the upscaler is on', 'dlaa',
     (('dlaa', 'Native (best picture)'), ('quality', 'Quality'), ('balanced', 'Balanced'),
      ('performance', 'Performance'), ('ultra_performance', 'Ultra performance'))),
    ('Picture', 'render_scale', '3D render scale', 'Used when the upscaler is off', 'game',
     (('game', "The game's own (83 %)"),) + tuple((str(n), f'{n} %') for n in (50, 67, 75, 100, 125, 150, 200))),
    ('Picture', 'frame_gen', 'Frame generation', 'For 120 Hz screens and faster. Does not work with DLSS or HDR', 'off',
     (('off', 'Off'), ('fsr3', 'AMD FSR 3'))),
    ('Picture', RAY_TRACING, 'Ray tracing', 'Needs a graphics card with ray tracing', 'off',
     (('off', 'Off'), ('low', 'Low'), ('medium', 'Medium'), ('high', 'High'))),
    ('Picture', 'hdr', 'HDR', 'Needs an HDR screen, with HDR on in Windows', '0', ON_OFF),
    ('Picture', 'reflex', 'Low latency', 'Automatic picks NVIDIA Reflex or AMD Anti-Lag 2', 'off',
     (('off', 'Off'), ('auto', 'Automatic'), ('on', 'On'), ('boost', 'On + Boost'))),
    ('World', 'draw_distance', 'Draw distance', 'Higher needs more memory', 'off',
     (('off', "The game's own"), ('subtle', 'Subtle'), ('balanced', 'Balanced'), ('extended', 'Extended'))),
    ('World', 'grass_range', 'Grass range', '100 % is the game\'s own', '100', PERCENT),
    ('World', 'shadow_res', 'Shadow map size', 'Bigger gives sharper, steadier shadows', 'game',
     (('game', "The game's own"),) + tuple((str(n), str(n)) for n in (256, 512, 768, 1024, 1536, 2048))),
    ('World', 'aniso', 'Texture filtering', 'Keeps ground and walls sharp into the distance', 'game',
     (('game', "The game's own"),) + tuple((str(n), f'{n}x') for n in (2, 4, 8, 16))),
    ('Game', 'lang', 'Game language', 'Text and voices. Mod archives are merged again after a change', None, LANGUAGES),
    ('Game', 'prompts', 'Button prompts', 'The buttons the game shows', 'nintendo',
     (('nintendo', 'Nintendo'), ('xbox', 'Xbox'), ('playstation', 'PlayStation'), ('pc', 'Keyboard and mouse'))),
    ('Game', 'hud_width', 'HUD width', 'For screens wider than 16:9', 'full',
     (('full', "To the screen's edges"), ('21:9', '21:9'), ('16:9', '16:9'))),
    ('Game', 'audio_channels', 'Speakers', '', 'stereo', (('stereo', 'Stereo'), ('auto', 'Automatic'), ('5.1', '5.1'))),
    ('Game', 'dream_home', 'Bigger dream home',
     'Up to 128 rooms. Keep it on once the house has more than 15: with it off the game drops the rest', '0', ON_OFF),
)
AUTOMATIC = {'output_res': 'Fit the screen', 'lang': 'Automatic'}
# runtime/vk_hwrt.c RT_LEVELS: the menu's ray tracing row stands for these keys
RT_LEVELS = {'low': ('shadows', '0', '0'), 'medium': ('both', '60', '0'), 'high': ('both', '60', '100')}
RT_KEYS = ('hwrt', 'hwrt_sky', 'rtgi', 'rt_preset')
SECTIONS = {'lang': 'language', 'prompts': 'input', 'audio_channels': 'audio', 'dream_home': 'cheats'}   # else display
# totk.ini's keys that a profile keeps
KEYS = tuple(s[1] for s in SETTINGS if s[1] != RAY_TRACING) + RT_KEYS + ('dlaa',)


def section(key):
    return SECTIONS.get(key, 'display')


def values(text, keys=KEYS):
    """{key: value} of totk.ini text as runtime/cfg.c reads it: any section, the last line that has a value, quotes
    off; '' for a key without one."""
    out = dict.fromkeys(keys, '')
    for line in text.splitlines():
        m = re.match(r'\s*(?:totk_)?(\w+)\s*=\s*(.*?)\s*$', line, re.IGNORECASE)
        if m and m.group(1).lower() in out:
            v = m.group(2)
            if len(v) >= 2 and v[0] == v[-1] == '"':
                v = v[1:-1]
            if v:
                out[m.group(1).lower()] = v
    return out


def _level(now):
    """runtime/vk_hwrt.c vk_hwrt_preset_current: the level the ray tracing keys add up to."""
    if now['hwrt'] not in ('shadows', 'both', 'rtao'):
        return 'off'
    have = (now['hwrt'], now['hwrt_sky'] or '60', now['rtgi'] or '0')
    return next((name for name, level in RT_LEVELS.items() if level == have), 'custom')


def _handheld():
    return presets.detect_handheld(*presets.read_dmi(), steam_deck_env=os.environ.get('SteamDeck') == '1')


def view(text):
    now, handheld, out = values(text), _handheld(), []
    for group, key, name, hint, default, choices in SETTINGS:
        value = _level(now) if key == RAY_TRACING else now[key]
        if key == 'scene_upscaler' and not value and now['dlaa'] == '1':   # the older key (cfg.c cfg_scene_upscaler)
            value = 'dlss'
        choices = list(choices)
        if default is None or handheld and key != RAY_TRACING:   # what the game picks is not in this table
            choices.insert(0, ('', AUTOMATIC.get(key, 'Default for this device')))
        elif not value:
            value = default
        if value not in [v for v, _ in choices]:
            choices.append((value, 'Your own mix' if value == 'custom' else f'{value} (from totk.ini)'))
        out.append({'key': key, 'group': group, 'name': name, 'hint': hint, 'value': value, 'choices': choices})
    return out


def changes(text, wanted):
    """{totk.ini key: value ('' takes the line out)} for the page's {setting: value}. Only what the page offers."""
    shown = {s['key']: s for s in view(text)}
    out = {}
    for key, value in wanted.items():
        if key not in shown or value not in [v for v, _ in shown[key]['choices']]:
            raise Refused(f'{key} cannot be set to {value}. Reload the page.')
        if value == shown[key]['value']:
            continue
        if key != RAY_TRACING:
            out[key] = value
        elif value == 'off':
            out.update(hwrt='off', rt_preset='off')
        else:
            out.update(zip(('hwrt', 'hwrt_sky', 'rtgi'), RT_LEVELS[value]), rt_preset=value)
    return out


def recommended():
    """The setup's recommendation for this PC (installer/presets.py): (its name, {setting: value} of this page)."""
    found = presets.detect_current()
    return found.label, {k: v for k, v in found.settings.items() if k in {s[1] for s in SETTINGS}}
