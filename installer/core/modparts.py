"""The parts for the player's mods: merging archives and folders that change the same files, ZGW's look without cel shading and
the ground of 4K texture packs. The mods' code is built in by the translation (buildparts.py, Translate).

What lies on the disk afterwards, and the names in it, is read by the game (runtime/mods.c) and the Companion; installer/merge.py
has the rules both sides share. Files in mods/ stay as they are, except TKMM's exports in parts, which are joined.
"""
import json
import os
import shutil
from pathlib import Path

from .. import ini, merge, romfslite
from .buildparts import EXE, WORK, _Build, digest, setting
from .engine import Failed, read_json, replace, write_json

PATCHES = 'mod-patches'


def mod_folders(folder):
    """(name, its game files) of every mod that has some, the highest first: folders, and archives that are merged. Mods that
    are switched off come last."""
    order, off, _ = merge.read_ini_mods(folder)
    found = {}
    for entry in _entries(folder / 'mods'):
        if entry.is_dir() and '|' not in entry.name:
            romfs = merge.resolve_folder_romfs(entry)
            if romfs:
                found[entry.name] = romfs
    try:
        stamp = merge.stamp_path(folder).read_text(encoding='utf-8')
    except OSError:
        stamp = ''
    for line in stamp.splitlines():
        if line.startswith('prepared='):
            name, _, id_ = line[9:].partition('\t')
            romfs = merge.prepared_dir(folder, id_) / 'romfs'
            if romfs.is_dir():
                found[name] = romfs
    place = {name: n for n, name in enumerate(order)}
    return sorted(found.items(), key=lambda m: (m[0] in off, place.get(m[0], len(order)), m[0]))


def zgw_of(folder, off=()):
    """(name, its game files) of the ZGW the game reads, or None. off: names of mods to pass over."""
    for name, romfs in mod_folders(folder):
        if name not in off and romfs.name == 'romfs' and (romfs / 'TexToGo/ZeldaV3_RaulSkin_Alb.0.txtg').is_file():
            return name, romfs
    return None


def _entries(path):
    try:
        return sorted(path.iterdir(), key=lambda p: p.name)
    except OSError:
        return []


def _clear(path):
    if path.is_dir():
        shutil.rmtree(path)


def _move_in(new, target):
    """Put a finished folder in the place of an older one."""
    old = target.with_name(target.name + '.old')
    _clear(old)
    if target.exists():
        replace(target, old)
    target.parent.mkdir(parents=True, exist_ok=True)
    replace(new, target)
    shutil.rmtree(old, ignore_errors=True)


class Merge(_Build):
    """One result from mods that change the same files. Each .tkcl archive is merged alone first and kept, so another order or
    a switch costs only the files that several mods change."""
    name, needs, optional, heavy = 'mods', ('data', 'settings'), True, True

    @property
    def helper(self):
        return self.kit / ('bin/totk_tkmerge' + EXE)

    def helper_id(self):
        return merge.tkmerge_id(self.kit.source / ('bin/totk_tkmerge' + EXE))

    def key(self):
        return self.version

    def ready(self, folder):
        _, off, _ = merge.read_ini_mods(folder)
        return not romfslite.split_mods(folder, off) and merge.merge_is_current(
            folder, merge.discover_tkcl_mods(folder), self.helper_id())

    def make(self, job):
        folder = job.folder
        self.name_version(folder)
        order, off, _ = merge.read_ini_mods(folder)
        for mod in romfslite.split_mods(folder, off):
            try:
                job.log(f'join {mod.name}: {romfslite.join(mod, lambda now, total: job.progress(now, total, "files"))}')
            except romfslite.PartsError as error:
                raise Failed('mod_link', str(error)) from error
        on, all_, helper = merge.discover_tkcl_mods(folder), merge.discover_all_tkcl(folder), self.helper_id()
        if merge.merge_is_current(folder, on, helper, all_):
            return
        locale, options = merge.game_locale(folder), merge.read_ini_mod_options(folder)
        ids = {m.name: merge.prepare_id(m, helper, locale, options.get(m.name)) for m in all_}
        for archive in all_:
            if not merge.is_prepared(folder, ids[archive.name]):
                self.prepare(job, archive, ids[archive.name], locale, options)

        indexes = {m.name: merge.read_index(merge.prepared_dir(folder, ids[m.name]) / merge.INDEX_NAME) for m in on}
        shared, _ = merge.shared_files(list(indexes.values()))
        more, folders, listed = merge.folder_conflicts(folder, indexes)
        shared = sorted({*shared, *more})
        merged = merge.merged_root(folder)
        if not all_ and not listed:
            _clear(merged)
            _clear(merge.prepared_root(folder))
            return

        target = merge.text_target(folder)
        writers = {m.name: m.path for m in on
                   if set(shared) & {merge.text_layer_path(p, target) for p in indexes[m.name]}}
        writers.update((f.name, f.path) for f in folders)
        place = {name: n for n, name in enumerate(order)}
        names = sorted(writers, key=lambda n: (0, place[n], n) if n in place else (1, 0, n))
        staging = folder / 'build-cache' / merge.STAGING_DIR
        _clear(staging)
        (staging / 'romfs').mkdir(parents=True)
        missing = []
        if shared and writers:
            wanted = folder / WORK / 'shared-files.txt'
            wanted.parent.mkdir(parents=True, exist_ok=True)
            wanted.write_text('\n'.join(shared) + '\n', encoding='utf-8')
            self.run(job, staging, {n: writers[n] for n in names}, options, '--only', wanted)
            missing = [p for p in shared if not (staging / 'romfs' / p).is_file()]
        _clear(staging / 'builder-cache')
        left_out = []
        for archive in all_:
            prepared = merge.prepared_dir(folder, ids[archive.name])
            if (prepared / 'extracted').is_dir():
                shutil.copytree(prepared / 'extracted', staging / 'extracted', dirs_exist_ok=True)
            for line in (prepared / merge.PREPARE_STAMP).read_text(encoding='utf-8').splitlines():
                if line.startswith('filtered='):
                    left_out.append(dict(zip(('mod', 'file', 'kind'), line[9:].split('\t'))))
        merge.write_stamp(staging, on, helper, merge.archives_key(all_, helper, locale, options), ids, len(shared), missing,
                          left_out, locale=locale, options=options, folder_conflict_items=listed,
                          owner=names[0] if names else on[0].name if on else '', dest=folder)
        _move_in(staging, merged)
        for old in _entries(merge.prepared_root(folder)):
            if old.name not in ids.values():
                _clear(old)

    def name_version(self, folder):
        """The shared rules read the game version from the install's record, which a first install writes last."""
        record = read_json(folder / 'totk-install.json')
        if record.get('version') != self.version:
            write_json(folder / 'totk-install.json', {'format': 1, 'release': '', 'inputs': {}, 'steps': {}, **record,
                                                      'version': self.version})

    def prepare(self, job, archive, id_, locale, options):
        folder = job.folder
        staging = folder / WORK / 'prepare'
        _clear(staging)
        staging.mkdir(parents=True)
        done = self.run(job, staging, {archive.name: archive.path}, options, '--index', staging / merge.INDEX_NAME,
                        '--options-out', staging / merge.OPTIONS_NAME)
        (staging / 'romfs').mkdir(exist_ok=True)
        _clear(staging / 'builder-cache')
        lines = [f'archive={archive.name}', f'size={archive.size}', f'locale={locale}', f'game={merge.game_key(folder)}']
        lines += ['filtered=' + '\t'.join((p['mod'], p['file'], p['kind'])) for p in done.get('filtered_plugins', [])]
        (staging / merge.PREPARE_STAMP).write_text('\n'.join(lines) + '\n', encoding='utf-8')
        _move_in(staging, merge.prepared_dir(folder, id_))

    def run(self, job, out, mods, options, *arguments):
        """Start the merger for these mods, the highest first. Returns its closing report."""
        command = [self.helper, 'merge', '--romfs', job.folder, '--out', out, '--json-progress', *arguments]
        text = merge.ptbr_base(job.folder)
        if text:
            command += ['--base-mals', f'EUen={text}']
        for name, path in mods.items():
            command += ['--mod', f'{name}={path}']
            if name in options:
                command += ['--options', f'{name}={options[name]}']
        report, last = {}, []

        def line(text):
            nonlocal report
            try:
                event = json.loads(text)
                kind = event['type']
            except (ValueError, TypeError, KeyError):
                last.append(text)
                return
            if kind == 'progress' and event.get('total_items'):
                job.progress(min(event['done_items'], event['total_items']), event['total_items'], 'files')
            elif kind == 'warning':         # the merge goes on without that file or table
                job.log(' '.join(f'{k}={v}' for k, v in event.items() if k != 'type'))
            elif kind == 'done':
                report = event
        if job.run(command, line, cwd=self.kit.root, env=self.kit.environment) or not report:
            raise Failed('mods', '\n'.join(last[-3:]))
        return report


class _ModPatch(_Build):
    """Files made from a mod of the player that the game reads above it: mod-patches/<name>/, with patch.txt naming the mod and
    the files they were made from."""
    needs, after, optional, heavy = ('data',), ('kit', 'mods', 'settings'), True, True
    MARK = ''           # a file in the folders Setup made: one without it is the player's own and stays as it is

    def __init__(self, kit, version, language, folder):
        super().__init__(kit, version, language)
        self.folder = Path(folder)

    def theirs(self, target):
        return target.exists() and not (target / self.MARK).is_file()

    def finish(self, work, target, romfs, sources, *lines):
        """patch.txt goes in last and the folder at once: half a patch is never read."""
        text = ['# Made by Setup from your own copy of the mod.', *lines]
        for path in sorted(sources):
            file = romfs / path
            text.append(f'source={path}\t{file.stat().st_size}\t{digest_file(file)}')
        (work / self.MARK).write_text('', encoding='utf-8')
        (work / 'patch.txt').write_text('\n'.join(text) + '\n', encoding='utf-8')
        _move_in(work, target)


def digest_file(path):
    import hashlib
    with open(path, 'rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


class Zgw(_ModPatch):
    """ZGW's Zelda for play without cel shading."""
    name, target, MARK = 'zgw', PATCHES + '/zgw-clean-skin', '.zgw-clean-skin'
    TOOLS = ('zgw_skin.py', 'zgw_eyes.py', 'zgw_face.py', 'zgw_matmaps.py', 'zgw_outfit_maps.py', 'imgops.py', 'txtg.py',
             'matl_index.py')

    def size(self):
        """The textures' side in pixels, 0 when the player switched it off."""
        try:
            text = (self.folder / 'totk.ini').read_text(encoding='utf-8-sig', errors='replace')
        except OSError:
            text = ''
        value = ''
        for line in text.splitlines():
            name, _, rest = line.partition('=')
            if name.strip().lower().removeprefix('totk_') == 'zgw_clean_skin':
                value = rest.strip().lower()
        return 0 if value in ('0', 'off', 'false', 'no') else 4096 if value == '4096' else 2048

    def mod(self):
        """(name, romfs) of the ZGW the game reads, or None."""
        return zgw_of(self.folder) if self.size() else None

    @property
    def outputs(self):
        return (self.target + '/patch.txt',) if self.mod() and not self.theirs(self.folder / self.target) else ()

    def ready(self, folder):
        return bool(self.mod()) or not (folder / self.target / self.MARK).is_file()

    def key(self):
        mod = self.mod()
        if not mod:
            return None
        files = []
        for part in ('TexToGo', 'Model'):
            try:
                with os.scandir(mod[1] / part) as entries:
                    files += sorted([part, e.name, e.stat().st_size, e.stat().st_mtime_ns] for e in entries)
            except OSError:
                pass
        tools = self.kit.source / 'tools'
        return [mod[0], self.size(), files, digest(*(tools / name for name in self.TOOLS if (tools / name).is_file()))]

    def make(self, job):
        target, mod = job.folder / self.target, self.mod()
        if self.theirs(target):
            job.log(f'{target} is a folder of yours: left as it is')
            return
        if not mod:
            _clear(target)
            return
        name, romfs = mod
        work = job.folder / WORK / 'zgw'
        _clear(work)
        work.mkdir(parents=True)
        # --previous also without an older folder: only with it the tool notes what the next run can use again
        code, last = self.kit.tool(job, 'tools/zgw_skin.py', '--zgw', romfs.parent, '--out', work, '--size', self.size(),
                                   '--jobs', max(min(os.cpu_count() or 4, 16) // 2, 1), '--previous', target)
        if code:
            raise Failed('zgw', '\n'.join(last[-3:]))
        made = [p.relative_to(work / 'romfs').as_posix() for p in (work / 'romfs').rglob('*') if p.is_file()]
        self.finish(work, target, romfs, [p for p in made if (romfs / p).is_file()], f'target={name}',
                    "label=Recomp no-cel-shading changes for ZGW's Zelda", 'when=cel_off')


class Ground(_ModPatch):
    """The ground texture of a 4K pack without the pack's reddish lines."""
    name, FILE, MARK = 'ground', 'TexToGo/MaterialAlb.txtg', '.ground-bands'
    CHECKED = 'build-cache/ground.json'         # what was made or left alone, by mod

    def packs(self):
        return {name: romfs for name, romfs in mod_folders(self.folder) if (romfs / self.FILE).is_file()}

    def key(self):
        out = []
        for name, romfs in sorted(self.packs().items()):
            info = (romfs / self.FILE).stat()
            out.append([name, info.st_size, info.st_mtime_ns])
        tools = self.kit.source / 'tools'
        return [out, digest(tools / 'ground_bands.py', tools / 'txtg.py')] if out else None

    def ready(self, folder):
        checked = read_json(folder / self.CHECKED)
        return all((folder / self.place(name) / 'patch.txt').is_file() for name in self.packs()
                   if checked.get(name, {}).get('made') and not self.theirs(folder / self.place(name)))

    def place(self, name):
        return f'{PATCHES}/ground-bands-{merge.fnv32(name.encode()):08x}'

    def make(self, job):
        packs, checked, now = self.packs(), read_json(job.folder / self.CHECKED), {}
        for name, romfs in packs.items():
            target, file = job.folder / self.place(name), romfs / self.FILE
            if self.theirs(target):
                job.log(f'{target} is a folder of yours: left as it is')
                continue
            seen = [digest_file(file), digest(self.kit / 'tools/ground_bands.py')]
            old = checked.get(name, {})
            if old.get('from') == seen and (target / 'patch.txt').is_file() == old.get('made'):
                now[name] = old
                continue
            work = job.folder / WORK / 'ground'
            _clear(work)
            (work / 'romfs/TexToGo').mkdir(parents=True)
            code, last = self.kit.tool(job, 'tools/ground_bands.py', '--romfs', job.folder / 'romfs', '--file', file,
                                       '--out', work / 'romfs' / self.FILE)
            if code == 0:
                self.finish(work, target, romfs, [self.FILE], f'target={name}',
                            'label=Remove the reddish lines from its ground texture')
            elif code == 3:         # the tool found nothing to correct
                _clear(work)
                _clear(target)
            else:
                raise Failed('ground', '\n'.join(last[-3:]))
            now[name] = {'from': seen, 'made': code == 0}
            write_json(job.folder / self.CHECKED, {**checked, **now})
        for old in (job.folder / PATCHES).glob('ground-bands-*'):
            if not self.theirs(old) and old not in {job.folder / self.place(name) for name in packs}:
                _clear(old)
        if packs or checked:
            write_json(job.folder / self.CHECKED, now)


class Coop(_Build):
    """The mod with the other players for online co-op, made from the player's own game files and ZGW's, and the server program.

    Only in a Setup for testing online co-op (tools/make_custom_setup.py --online), whose kit has the file MARKER, and only
    for the game version online co-op is written for. Any other Setup has no such part."""
    name, needs, after, optional, heavy = 'coop', ('data',), ('kit', 'mods', 'settings'), True, True
    TOOL, MARKER, VERSION = 'tools/coop/build_mod.py', 'tools/coop/online', '1.4.3'
    MOD, MARK = 'CoopPeer', '.coop-peer.stamp'      # MARK: in the mod Setup made; a folder without it is the player's own
    SERVER = 'totk-coop-server' + EXE
    USED = ('Pack/Actor/Player.pack.zs', 'Model/Link.Link_RaulSkin.bfres.mc')      # of ZGW, beside its actor tables

    def __init__(self, kit, version, language, folder):
        super().__init__(kit, version, language)
        self.folder = Path(folder)

    @classmethod
    def wanted(cls, kit, version):
        return version == cls.VERSION and all((Path(kit) / f).is_file() for f in (cls.TOOL, cls.MARKER))

    @property
    def outputs(self):
        return (self.SERVER,) if (self.kit.source / 'bin' / self.SERVER).is_file() else ()

    def theirs(self, folder):
        target = folder / 'mods' / self.MOD
        return target.exists() and not (target / self.MARK).is_file()

    def ready(self, folder):
        return (folder / 'mods' / self.MOD).exists()

    def zgw(self):
        return zgw_of(self.folder, merge.read_ini_mods(self.folder)[1])

    def key(self):
        zgw, files = self.zgw(), []
        if zgw:
            used = [*sorted((zgw[1] / 'RSDB').glob('*ActorInfo*.zs')), *(zgw[1] / f for f in self.USED)]
            files = [[f.name, f.stat().st_size, f.stat().st_mtime_ns] for f in used if f.is_file()]
        server = self.kit.source / 'bin' / self.SERVER
        return [zgw and zgw[0], files, digest((self.kit.source / self.TOOL).parent),
                digest(server) if server.is_file() else None, self.theirs(self.folder)]

    def make(self, job):
        folder, target = job.folder, job.folder / 'mods' / self.MOD
        if setting(folder / 'totk.ini', 'online_tab') is None:
            self.set(folder, 'online_tab', '1', 'online')
        if self.outputs:
            self.put(self.kit / 'bin' / self.SERVER, folder / self.SERVER)
        if self.theirs(folder):
            job.warn('coop', f'{target} is a folder of yours: left as it is')
            return
        work, old, zgw = folder / WORK / 'coop', folder / WORK / 'coop.old', self.zgw()
        _clear(work)
        _clear(old)
        work.parent.mkdir(parents=True, exist_ok=True)
        # The mod adds rows to the game's actor tables: to ZGW's when ZGW is played
        code, last = self.kit.tool(job, self.TOOL, *(('--over', zgw[1]) if zgw else ()), folder / 'romfs', work)
        if code:
            raise Failed('coop', '\n'.join(last[-3:]))
        (work / self.MARK).write_text('', encoding='utf-8')
        if target.exists():         # aside in one step: a mod half deleted would look like the player's own
            replace(target, old)
        target.parent.mkdir(exist_ok=True)
        replace(work, target)
        shutil.rmtree(old, ignore_errors=True)
        self.put_first(folder)
        # Its rows belong in the files the mods share, and that merge came before it. What was made of each archive stays
        Merge(self.kit, self.version, self.language).make(job)

    @staticmethod
    def set(folder, name, value, section):
        path = folder / 'totk.ini'
        text = path.read_text(encoding='utf-8-sig', errors='replace') if path.is_file() else ''
        new = path.with_name('totk.ini.new')
        new.write_text(ini.set_key(text, name, value, section=section), encoding='utf-8')
        replace(new, path)

    def put_first(self, folder):
        """Above the other mods, unless the player has given it a place."""
        order, _, _ = merge.read_ini_mods(folder)
        if self.MOD not in order:
            others = [m.name for m in (*merge.discover_all_tkcl(folder), *merge.discover_folder_mods(folder))]
            self.set(folder, 'mods_order', '|'.join(dict.fromkeys((self.MOD, *order, *others))), 'mods')


ALL = (Merge, Zgw, Ground, Coop)
