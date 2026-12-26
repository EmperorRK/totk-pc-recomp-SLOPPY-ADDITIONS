"""Per-device graphics presets detected from DMI product name and GPU adapter tier.

Used by the installer on first install ("Recommended for this PC", with a one-click reset) so handhelds (Steam Deck
LCD/OLED, ASUS ROG Ally / Ally X, Lenovo Legion Go / Go S, MSI Claw) and desktop GPU tiers start with sensible
resolution, aspect, upscaler and frame-rate defaults while keeping every key editable in totk.ini and the F1 menu.
"""
import os
import re
from dataclasses import dataclass
from pathlib import Path

from .core import checks, shapes


@dataclass(frozen=True)
class DevicePreset:
    id: str
    label: str
    summary: str
    settings: dict


def read_dmi():
    """Return (vendor, product) from SMBIOS/DMI without spawning a subprocess; ('', '') when unavailable."""
    if os.name == 'nt':
        try:
            import winreg
            with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r'HARDWARE\DESCRIPTION\System\BIOS') as k:
                def val(name):
                    try:
                        v, _ = winreg.QueryValueEx(k, name)
                        return str(v).strip()
                    except OSError:
                        return ''
                vendor = val('SystemManufacturer') or val('BaseBoardManufacturer')
                product = val('SystemProductName') or val('BaseBoardProduct')
                return vendor, product
        except OSError:
            return '', ''
    def read_sys(name):
        try:
            return Path('/sys/class/dmi/id', name).read_text(encoding='utf-8', errors='replace').strip()
        except OSError:
            return ''
    vendor = read_sys('board_vendor') or read_sys('sys_vendor')
    product = read_sys('product_name') or read_sys('board_name')
    return vendor, product


def detect_handheld(vendor='', product='', steam_deck_env=False):
    """Identify a known gaming handheld from DMI vendor/product or SteamDeck=1; None on desktops."""
    if steam_deck_env:
        return 'deck'
    v = (vendor or '').strip().lower()
    p = (product or '').strip().lower()
    if ('valve' in v and p in ('jupiter', 'galileo')) or 'steam deck' in p:
        return 'deck'
    if 'rog ally' in p or 'rc71l' in p or 'rc72l' in p:
        return 'ally'
    if 'legion go' in p or any(code in p for code in ('8apu1', '83e1', '83l3', '83n6')):
        return 'legion_go'
    if 'claw' in p and ('msi' in v or 'micro-star' in v or 'claw' in p):
        return 'claw8' if 'claw 8' in p else 'claw'
    return None


# Regexes for desktop GPU tiering (highest-tier match wins across adapters).
_HIGH_GPU = re.compile(
    r'RTX\s*(?:3090|4080|4090|5070\s*TI|5080|5090)\b'
    r'|RX\s*(?:7900|9070)\b',
    re.IGNORECASE,
)
_MID_GPU = re.compile(
    r'RTX\s*(?:2060|2070|2080|3060|3070|3080|4060|4070|5060|5070)\b'
    r'|RX\s*(?:6600|6650|6700|6750|6800|6900|6950|7600|7700|7800|9060)\b'
    r'|ARC\s*(?:A750|A770|B570|B580)\b',
    re.IGNORECASE,
)
_RDNA4_GPU = re.compile(r'RX\s*90\d\d\b', re.IGNORECASE)
_SOFT_ADAPTER = re.compile(r'MICROSOFT BASIC RENDER|LLVMPIPE|SWIFTSHADER', re.IGNORECASE)


def classify_gpu(adapters):
    """Return (tier, best_name, has_rtx, has_rdna4) for a sequence of GPU adapter names.

    tier is 'high', 'mid' or 'low'. Software/fallback adapters are ignored when a hardware GPU is present.
    """
    names = [str(a).strip() for a in (adapters or ()) if str(a).strip()]
    hw = [n for n in names if not _SOFT_ADAPTER.search(n)] or names
    best_tier, best_name = 'low', (hw[0] if hw else '')
    rank = {'low': 0, 'mid': 1, 'high': 2}
    has_rtx = False
    has_rdna4 = False
    for name in hw:
        u = name.upper()
        if 'NVIDIA' in u and 'RTX' in u:
            has_rtx = True
        if _RDNA4_GPU.search(name):
            has_rdna4 = True
        t = 'high' if _HIGH_GPU.search(name) else 'mid' if _MID_GPU.search(name) else 'low'
        if rank[t] > rank[best_tier]:
            best_tier, best_name = t, name
    return best_tier, best_name, has_rtx, has_rdna4


def _desktop_resolution(tier, displays):
    """Pick a target resolution for a desktop tier capped to the primary display (preserving non-16:9 shapes)."""
    cap_h = 2160 if tier == 'high' else 1440 if tier == 'mid' else 1080
    if displays:
        # Largest connected display by pixel area (long side first, matching shapes.screens()).
        dw, dh = max(((max(w, h), min(w, h)) for w, h in displays if w and h),
                     key=lambda s: s[0] * s[1], default=(0, 0))
        if dw and dh:
            if not shapes.common(dw / dh):
                choice = shapes.first_choice(dw, dh)
                if choice and choice[1] <= cap_h:
                    return f'{choice[0]}x{choice[1]}'
            target_h = min(dh, cap_h)
            if target_h >= 2160 and dw >= 3840:
                return '3840x2160'
            if target_h >= 1440 and dw >= 2560:
                return '2560x1440'
            return '1920x1080'
    return '3840x2160' if tier == 'high' else '2560x1440' if tier == 'mid' else '1920x1080'


def recommend(vendor='', product='', steam_deck_env=False, adapters=(), displays=(), platform_win=None):
    """Compute the recommended DevicePreset for the given hardware identity."""
    win = (os.name == 'nt') if platform_win is None else bool(platform_win)
    hh = detect_handheld(vendor, product, steam_deck_env=steam_deck_env)
    if hh == 'deck':
        return DevicePreset(
            id='deck',
            label='Steam Deck',
            summary='1280x800 (16:10) · 40 FPS · VSync · 8x AF',
            settings={
                'device_profile': 'deck',
                'fullscreen': '1',
                'window_size': '1280x800',
                'output_res': '1280x800',
                'render_scale': 'game',
                'vk_present': 'fifo',
                'fps_limit': '40',
                'scene_upscaler': 'off',
                'aniso': '8',
            },
        )
    if hh == 'ally':
        return DevicePreset(
            id='ally',
            label='ASUS ROG Ally',
            summary='1920x1080 (16:9) · 60 FPS · FSR 3.1 Quality · 8x AF',
            settings={
                'device_profile': 'ally',
                'fullscreen': '1',
                'window_size': '1920x1080',
                'output_res': '1920x1080',
                'render_scale': 'game',
                'scene_upscaler': 'fsr3',
                'dlss': 'quality',
                'vk_present': 'mailbox',
                'fps_limit': '60',
                'aniso': '8',
            },
        )
    if hh == 'legion_go':
        return DevicePreset(
            id='legion_go',
            label='Lenovo Legion Go',
            summary='1920x1200 (16:10) · 60 FPS · FSR 3.1 Quality · 8x AF',
            settings={
                'device_profile': 'legion_go',
                'fullscreen': '1',
                'window_size': '1920x1200',
                'output_res': '1920x1200',
                'render_scale': 'game',
                'scene_upscaler': 'fsr3',
                'dlss': 'quality',
                'vk_present': 'mailbox',
                'fps_limit': '60',
                'aniso': '8',
            },
        )
    if hh in ('claw', 'claw8'):
        res = '1920x1200' if hh == 'claw8' else '1920x1080'
        aspect = '16:10' if hh == 'claw8' else '16:9'
        return DevicePreset(
            id='claw',
            label='MSI Claw 8' if hh == 'claw8' else 'MSI Claw',
            summary=f'{res} ({aspect}) · 45 FPS · FSR 3.1 Quality · 8x AF',
            settings={
                'device_profile': 'claw',
                'fullscreen': '1',
                'window_size': res,
                'output_res': res,
                'render_scale': 'game',
                'scene_upscaler': 'fsr3',
                'dlss': 'quality',
                'vk_present': 'mailbox',
                'fps_limit': '45',
                'aniso': '8',
            },
        )

    tier, gpu_name, has_rtx, has_rdna4 = classify_gpu(adapters)
    res = _desktop_resolution(tier, displays)
    res_h = int(res.split('x')[1])
    if tier == 'high':
        upscaler = 'dlss' if has_rtx else ('fsr4' if (has_rdna4 and win) else 'fsr3')
        mode = 'dlaa' if res_h <= 1440 else 'quality'
        up_label = {'dlss': 'DLSS', 'fsr4': 'FSR 4', 'fsr3': 'FSR 3.1'}[upscaler]
        mode_label = 'DLAA' if mode == 'dlaa' else 'Quality'
        label = f'High-end desktop ({gpu_name})' if gpu_name else 'High-end desktop'
        return DevicePreset(
            id='desktop_high',
            label=label,
            summary=f'{res} · 60 FPS · {up_label} {mode_label} · 2x shadows · 16x AF',
            settings={
                'device_profile': 'desktop',
                'output_res': res,
                'render_scale': '100',
                'fps_limit': '60',
                'aniso': '16',
                'shadow_res': '1024',
                'shadow_scale': '2',
                'scene_upscaler': upscaler,
                'dlss': mode,
            },
        )
    if tier == 'mid':
        upscaler = 'dlss' if has_rtx else 'fsr3'
        up_label = 'DLSS' if upscaler == 'dlss' else 'FSR 3.1'
        label = f'Mid-range desktop ({gpu_name})' if gpu_name else 'Mid-range desktop'
        return DevicePreset(
            id='desktop_mid',
            label=label,
            summary=f'{res} · 60 FPS · {up_label} Quality · 1024 shadows · 16x AF',
            settings={
                'device_profile': 'desktop',
                'output_res': res,
                'render_scale': '100',
                'fps_limit': '60',
                'aniso': '16',
                'shadow_res': '1024',
                'scene_upscaler': upscaler,
                'dlss': 'quality',
            },
        )
    label = f'Entry desktop ({gpu_name})' if gpu_name else 'Entry desktop'
    return DevicePreset(
        id='desktop_low',
        label=label,
        summary=f'{res} · 60 FPS · FSR 3.1 Quality · 8x AF',
        settings={
            'device_profile': 'desktop',
            'output_res': res,
            'render_scale': 'game',
            'fps_limit': '60',
            'aniso': '8',
            'scene_upscaler': 'fsr3',
            'dlss': 'quality',
        },
    )


def detect_current(host=None, displays=None):
    """Detect this PC's recommended preset using DMI, Vulkan host probe (or Windows display adapters) and screens."""
    vendor, product = read_dmi()
    steam_deck_env = os.environ.get('SteamDeck') == '1'
    if host and host.get('devices'):
        adapters = [d.get('name', '') for d in host['devices'] if d.get('name')]
    else:
        try:
            adapters = [name for name, _, _ in checks.graphics()]
        except OSError:
            adapters = []
    if displays is None:
        displays = shapes.screens()
    return recommend(vendor=vendor, product=product, steam_deck_env=steam_deck_env,
                     adapters=adapters, displays=displays)
