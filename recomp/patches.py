"""The patch table: guest instructions the lifted C replaces, each behind a switch at run time (gen.py --patches).

The game's code is translated before it runs, so nothing can write other instructions into it later. A patch is lifted
beside the original instead, `if (rt_patch_on[<set>]) { replacement } else { original }`, and the runtime switches its set.
tools/exefs_patches.py, tools/exefs_plugins.py and tools/cheats.py add lines for the player's mods and cheats.

A table is text with one record a line; `#` starts a comment. Numbers are hexadecimal, addresses are offsets in a module.

Switches and sites
  set <name> <env> <0|1> [ordered|under]    a set, its variable in the environment and its state without one
  site <set> <module> <address> <original> <word>...
      The words take the place of the original instruction, which gen.py checks. All are lifted at the site's address.
      Several sets may patch one site: the first in the file that is on wins. All words of a site have to agree on the
      flags they write. br and ret cannot be patched, and only the last word may leave (bl, b, a conditional branch, ret).
      A word may also be
        @page:x<n>             adrp x<n>, <patch page>, for data the runtime shares with the patch
        @load:<w|x><n>+<at>    two instructions that load w<n> or x<n> from <at> on the patch page: @page:x<n> and an ldr
        @host:<at>             bl to <at> on the patch page, where the runtime has a host function. It writes X30, and the
                               function may change what a called function may (X0-X18, the vector registers)
        @call:<module>+<at>    a call that leaves X30 alone and may change every other register, as an inline hook does
                               (recomp/flags.py says what happens to the flags). The site's own instruction may follow
                               it. On the patch page it calls a host function, void f_<address>(Cpu *c).
      `ordered` is for sets whose order the player chooses, the mods. Where two or more of them patch one site, the site
      gets a byte, rt_patch_pick[<n>], which the runtime sets to the one that wins (runtime/patches.c rt_patch_picks): 1 for
      the first in the file, 0 for none.
      `under` is for a set of ours that can run beneath the hook of a mod's plugin: its words do what the original does and
      more. It comes last at a site, whatever its place in the file. Where a hook in front of it goes on to the original,
      behind an @call or through an `orig`, the words of this set run there, as on a console where the hook is put over
      the patched instruction. A hook that never goes on, and a patch file, leave no place for it: the tools name the set
      as replaced then, and the runtime holds it off (tools/exefs_plugins.py goes_on, runtime/patches.c rt_patch_hold_off).

How functions are lifted
  spin <module> <head> <branch>...    branches back to the head of a loop that waits for another thread
                                      (tools/spin_waits.py); each passes rt_spin_gate first, which only costs time
  hook <module> <function>...         functions whose entry the runtime can watch: they start with FN_ENTER (runtime/cpu.h).
                                      Without any such line all do, as with gen.py --fn-enter-all
  hook none                           no function does. They start with FN_ENTER_OFF, which is no code but keeps the shape
                                      that execution profiles know a function by (docs/pgo.md)
  entry <module> <address>...         more function starts: places a plugin calls inside a function of the game. The function
                                      before one runs on into it, so the game notices nothing
  buildid <module> <id>               the table is for this build of the module only

Our own functions (docs/native-functions.md, recomp/replace.py)
  replace <set> <module> <function> <original> <symbol> <signature> [calls=<module>+<at>,...]
      The C function symbol runs in place of the guest function whose first word is the original, however it is called.
      The lifted one stays for when the set is off, when our code asks for it, and when another set that is on patches
      it or a function it calls: a mod always wins.

Plugins of mods (runtime/plugin_init.c runs their init at every start; tools/exefs_plugins.py writes these lines)
  plugin <set> <module> <sha256> <image>
      The module belongs to the set and is lifted from the image, its memory after the init has run, since the file has
      zeros where the init writes code. The hash is of that code: the runtime leaves the set off if its own run of the
      init ends with other code. A path with spaces or `#` is a JSON string.
  expect <set> <module> <address> <old> <new>
      A word the init writes into a game module. The runtime wants exactly these, or leaves the set off; `* *` is a word of
      data whose values may differ.
  stub <module> <address>
      The code an inline hook of exlaunch enters by. Its last branch, to the trampoline with the original instruction, is
      lifted as a ret, because the site itself runs the original after its @call.
  seed <module> <address>...
      Function starts of the plugin: callbacks and what the hooks branch to.
  orig <set> <module> <trampoline> <function module> <function>
      Through this trampoline a replacing hook calls the original function. A second copy of that function, without the
      patch on its first word (but for that of an `under` set), stands at the trampoline's address.
      Patches further inside stay, as they do on a console, where the trampoline goes back into the patched function.
  trampoline <module> <address> <slot> <callback>
      Four words of ZGW that load LR from a slot and branch to a callback (trampoline_target). Its ret has to go where the
      slot says, not to the hook's caller, so the lift writes a body of its own for it (recomp/emit.py Emitter.trampoline).
  code <set> <module> <address> <old> <new>
      A word of new code the init writes into the game, where it is none of the hooks above. gen.py lifts the function a
      second time with all the set's words in it, and the first copy goes there while the set is on (recomp/emit.py Version).
"""
import json
import re
from dataclasses import dataclass, field
from pathlib import Path

import replace
from arm64 import Encodings, bits, branch_target, ones, pc_relative

# The patch page is the first page after main's image, which layout.py leaves free up to the next module. The runtime
# maps it and owns what is in it. In use, by byte offset; a new set takes others:
#   +0..15          the frame-rate step (runtime/frame_rate.c)
#   +16..55         output, swapchain and scene sizes (runtime/resolution.c res_init)
#   +56..59         the camera's aspect ratio (res_init, set aspect)
#   +60..63         the field-of-view factor (res_fov_live, set fov)
#   +64..79         the ends of the shadow cascades (res_shadow_range, set cascade)
#   +92..95         the size of the sun's shadow map (shadow_init, set shadow)
#   +96             the amiibo drop tier (set native_amiibo_rare_2)
#   +128..151       the grass map's extent, step and textures (res_grass_range, set grass)
#   +152..167       the full map's view bounds (res_init, set mapview)
#   +168..187       the distance factors of grass blades and the far grass ring, not on 1.1.0 (res_grass_range, set grass)
#   +0x100..0x10f   the factors of the live speed and strength settings (runtime/world_tune.h)
#   +0x200..0x20f   built-in Descend 1.4.3 private state (recomp/descend/143.pchtxt); do not allocate other uses here.
#   +0x280..0x2df   host calls of the cheats for Link and enemies (runtime/player_cheats.c, sets player_life, player_stamina,
#                   player_drop and damage_dealt), and their two floats at +0x2f0..0x2f7
#   +0x300..0x32f   host calls of the limits for loose items (runtime/loot_limit.c, set dropped_items)
#   +0x400..0x66f   host calls of the larger Dream Home (runtime/dream_home.c, set dream_home)
#   +0x670..0x6af   host calls of the longer pouches (runtime/pouch_slots.c, set pouch_slots)
#   +0x6b0..0x6cf   host calls of swapping at a full pouch (runtime/full_pouch.c, set full_pouch)
#   +0x6d0..0x6ff   host calls of the quick menu's sort (runtime/sort_cursor.c, set sort_cursor)
#   +0x700..0x76f   host calls of the movement settings (runtime/movement.c, sets move_speed and stamina_cost), also
#                   +0x7b0..0x7bf
#   +0x770..0x7af   the pose menu's host calls on the ability wheel (runtime/zgw_wheel.c, set zgw_wheel)
#   +0x7c0..0x7cf   ZGW's read of its hidden gear (runtime/zgw_play.c)
#   +0x7d0..0x7ef   host calls of ZGW's Princess' New Clothes (runtime/zgw_clothes.c, set new_clothes)
#   +0x7f0..0x7ff   the line of Hero's Path in the mirrored world (runtime/ui_layout.c, set ui_layout)
#   +0xc00..0xcff   host calls of Descend (runtime/descend.c, set descend_own), also +0xd20..0xd3f
#   +0xd40..0xd6f   the moved menu panels (runtime/ui_layout.c, set ui_layout)
#   +0xd70..0xd7f   the head turn's host call (runtime/photo_look.c, set photolook)
#   +0xd80..0xd9f   host calls of the armour effects (runtime/armor_effects.c, set armor_effects)
#   +0xda0..0xdbf   host calls of the armor look (runtime/armor_look.c, set armor_look)
#   +0xdc0..0xdcf   the animation player's host call (runtime/anim_player.c, set anim_player)
#   +0xde0..0xdef   the Master Sword's recharge (runtime/sword_recharge.c, set sword_recharge)
#   +0xe40..0xe5f   host calls of auto-attach (runtime/auto_attach.c, set auto_attach), also +0xf00..0xf1f
#   +0xe90..0xebf   host calls of the ragdoll button (runtime/ragdoll.c, set ragdoll)
#   +0xec0..0xeef   host calls of the heap watch (runtime/heap_watch.c, set heapwatch)
#   +0xf80..        the camera load sites' host call (runtime/mouse_cameras.c, set mouse_direct)
# Online co-op's host calls are in the page after it, at +0x1400..0x1dbf (runtime/coop_hooks.c).
PAGE = 0x1000
PICK_MAX = 255   # ordered sets on one site: rt_patch_pick is a byte, and 0 is none


class PatchError(ValueError):
    pass


# ---------------------------------------------------------------- instructions

TRAMP_LDAR = 0xC8DFFE1E   # ldar x30, [x16], the third word of ZGW's trampoline


def adrp(pc, target, rd):
    """The word `adrp x<rd>, target` at pc."""
    pages = (target >> 12) - (pc >> 12)
    if not -(1 << 20) <= pages < 1 << 20:
        raise PatchError(f'{pc:#x}: patch page {target:#x} out of ADRP range')
    return 0x90000000 | bits(pages, 0, 2) << 29 | bits(pages, 2, 19) << 5 | rd


def branch_link(pc, target):
    """The word `bl target` at pc."""
    words = target - pc >> 2
    if (target - pc) & 3 or not -(1 << 25) <= words < 1 << 25:
        raise PatchError(f'{pc:#x}: {target:#x} is out of reach of a bl')
    return 0x94000000 | bits(words, 0, 26)


def page_load(text):
    """[adrp, ldr] for the text after `@load:`, <w|x><register>+<offset on the patch page>, or None if it is not that."""
    m = re.fullmatch(r'([wx])(\d+)\+([0-9a-f]+)', text)
    if not m:
        return None
    wide, reg, at = m[1] == 'x', int(m[2]), int(m[3], 16)
    if reg > 30 or at >= PAGE or at % (8 if wide else 4) or 0x200 <= at < 0x210:
        return None
    return [('page', reg), (0xF9400000 | at >> 3 << 10 if wide else 0xB9400000 | at >> 2 << 10) | reg << 5 | reg]


def adrp_add(pc, w, w2):
    """The address the words `adrp x16, page; add x16, x16, #offset` at pc make; None for other words."""
    if w & 0x9F00001F != 0x90000010 or w2 & 0xFFC003FF != 0x91000210:
        return None
    return pc_relative(w, pc) + bits(w2, 10, 12)


def trampoline_target(words, pc):
    """(slot, callback) of `adrp x16, page; add x16, x16, #offset; ldar x30, [x16]; b callback` at pc, or None."""
    slot = adrp_add(pc, *words[:2])
    if slot is None or words[2] != TRAMP_LDAR or words[3] >> 26 != 5:
        return None
    return slot, branch_target(words[3], pc + 12)


# region_targets follows constants through these instructions. Each function takes (word, address, the registers whose
# value is known) and changes the registers; a branch gives (kind, target).

def _forgets(w, a, known):
    known.clear()


def _b(w, a, known):
    if w >> 31:
        known.clear()   # the callee may change any register
    return 'bl' if w >> 31 else 'b', branch_target(w & ones(31), a)


def _conditional(w, a, known):
    return 'bcond', branch_target(w, a)


def _through_register(w, a, known):
    target = known.get(bits(w, 5, 5))
    known.clear()
    if target is not None:
        return 'blr' if bits(w, 21, 1) else 'br', target


def _adr(w, a, known):
    if w & 31 != 31:
        known[w & 31] = pc_relative(w, a) & ones(64)


def _add_sub(w, a, known):
    value, number = known.get(bits(w, 5, 5)), bits(w, 10, 12) << 12 * bits(w, 22, 1)
    if value is None or w & 31 == 31:   # 31 is SP here, which is never known
        known.pop(w & 31, None)
    else:
        known[w & 31] = value + (-number if bits(w, 30, 1) else number) & ones(64)


def _move_wide(w, a, known):
    rd, opc, shift, number = w & 31, bits(w, 29, 2), 16 * bits(w, 21, 2), bits(w, 5, 16)
    width = 64 if w >> 31 else 32
    if opc == 1:   # unallocated
        known.clear()
    elif rd == 31:
        return
    elif shift >= width:   # unallocated too
        known.clear()
    elif opc != 3:   # MOVN, MOVZ
        known[rd] = (number << shift) ^ (0 if opc else ones(width))
    elif rd in known:   # MOVK
        known[rd] = (known[rd] & ~(0xFFFF << shift) | number << shift) & ones(width)


FOLLOWED = Encodings([(0x7C000000, 0x14000000, 'b', _b), (0xFF000010, 0x54000000, 'b.cond', _conditional),
                      (0x7E000000, 0x34000000, 'cbz', _conditional), (0x7E000000, 0x36000000, 'tbz', _conditional),
                      (0xFFDFFC1F, 0xD61F0000, 'br', _through_register), (0xFFFFFFFF, 0xD503201F, 'nop', lambda *_: None),
                      (0x1F000000, 0x10000000, 'adr', _adr), (0xBF800000, 0x91000000, 'add', _add_sub),
                      (0x1F800000, 0x12800000, 'mov', _move_wide), (0, 0, 'any other', _forgets)])


def region_targets(words, resets=()):
    """{address: (kind, target)} of the branches in words, {address: instruction word}: new code a plugin wrote. kind is b,
    bl or bcond, and br or blr where the words before it say what its register holds. That is only followed through
    words in a row that move and add constants; another one may write any register. resets: addresses other code
    branches to, where the registers may hold something else."""
    found, known, following = {}, {}, None
    for a in sorted(words):
        if a != following or a in resets:
            known.clear()
        following = a + 4
        branch = FOLLOWED.translate(words[a], a, known)
        if branch:
            found[a] = branch
    return found


# ---------------------------------------------------------------- the table

@dataclass
class Table:
    """What a patch table says. Offsets are in their module; sets go by their index. What the Emitter takes from here is
    in inputs_for, and so a new kind of line it reads has to go there."""
    sets: list = field(default_factory=list)           # [(name, variable in the environment, default)]
    ordered: set = field(default_factory=set)          # the sets the player orders
    under: set = field(default_factory=set)            # the sets that can run beneath a hook
    sites: dict = field(default_factory=dict)          # {module: {offset: [(set, [word], original)]}} in file order; a
                                                       # word is a number, ('page', register) or ('call', module, offset)
    codes: dict = field(default_factory=dict)          # {module: {offset: [(set, new word, old word)]}}
    page: int = 0                                      # the patch page's address
    spins: dict = field(default_factory=dict)          # {module: {offset of the branch: that of the loop's head}}
    hooks: dict = field(default_factory=dict)          # {module: {function offset}}
    hooks_off: bool = False                            # `hook none`
    entries: dict = field(default_factory=dict)        # {module: {offset}}
    # {module: {'set', 'sha256', 'image', 'expect': [(module, offset, old, new)], old and new None for `* *`, 'stubs': {offset},
    # 'seeds': {offset}, 'origs': {trampoline: (module, function)}, 'tramps': {trampoline: (slot, callback)}}}
    plugins: dict = field(default_factory=dict)
    pre_init_origs: dict = field(default_factory=dict)   # {module: {function offset}}: the `orig` functions of plugins
                                                         # that for_pre_init_plugins dropped
    replaces: list = field(default_factory=list)       # [replace.Replacement] in file order
    build_ids: dict = field(default_factory=dict)      # {module: build id}
    bases: dict = field(default_factory=dict)          # {module: base} of the layout

    def for_module(self, name, base, bases=None):
        """{address: [(set, [word])]} of the module's sites. A word is an instruction, or ('call', address) or, on the patch
        page, ('host', address). bases: {module: base} for the calls, by default those of the layout."""
        bases = bases or self.bases

        def word(w, a):
            if not isinstance(w, tuple):
                return w
            if w[0] == 'page':
                return adrp(a, self.page, w[1])
            if w[0] == 'bl':
                return branch_link(a, self.page + w[1])
            _, module, offset = w
            if module not in bases:
                raise PatchError(f'{name}+{a - base:#x}: @call into {module}, which is not in the layout')
            target = bases[module] + offset
            return 'host' if self.page and target & -PAGE == self.page else 'call', target

        return {base + offset: [(k, [word(w, base + offset) for w in words]) for k, words, _ in choices]
                for offset, choices in self.sites.get(name, {}).items()}

    def inputs_for(self, name, base):
        """What an Emitter (recomp/emit.py) gets from the table, by its arguments, and with it the key of the lift cache."""
        return {'patched': self.for_module(name, base), 'picks': self.picks_for(name, base), 'codes': self.codes_for(name, base),
                'under': self.under_for(name, base),
                'spins': self.spins_for(name, base), 'hooks': self.hooks_for(name, base), 'hooks_off': self.hooks_off,
                'origs': self.origs_for(name, base), 'tramps': self.trampolines_for(name, base),
                'replaced': self.replaced_for(name, base)}

    def under_for(self, name, base):
        """{address: [set]}: the `under` sets that patch the site there"""
        found = {base + offset: [choice[0] for choice in choices if choice[0] in self.under]
                 for offset, choices in self.sites.get(name, {}).items()}
        return {a: sets for a, sets in found.items() if sets}

    def codes_for(self, name, base):
        """{address: [(set, new word)]}"""
        return {base + offset: [choice[:2] for choice in choices] for offset, choices in self.codes.get(name, {}).items()}

    def picks(self):
        """[(module, offset, [ordered set])]: the sites that need an rt_patch_pick byte, by its number. The byte is 1 for
        the first set of the list. A set with a `code` word there counts, after those of the site: in its copy of the
        function the others test the byte, and its own word runs if none of them is picked."""
        picks = []
        for name, sites in sorted(self.sites.items()):
            for offset, choices in sorted(sites.items()):
                sets = [choice[0] for choice in (*choices, *self.codes.get(name, {}).get(offset, ()))
                        if choice[0] in self.ordered]
                if len(sets) > PICK_MAX:
                    raise PatchError(f'{name}+{offset:#x}: {len(sets)} ordered sets, at most {PICK_MAX}')
                if len(sets) > 1:
                    picks.append((name, offset, sets))
        return picks

    def picks_for(self, name, base):
        """{address: (number of its byte, {set: the value that picks it})}"""
        return {base + offset: (n, {k: value for value, k in enumerate(sets, 1)})
                for n, (module, offset, sets) in enumerate(self.picks()) if module == name}

    def spins_for(self, name, base):
        """{address of the branch: that of the loop's head}"""
        return {base + branch: base + head for branch, head in self.spins.get(name, {}).items()}

    def hooks_for(self, name, base):
        """The addresses of the functions the runtime watches; None if it watches all."""
        if self.hooks or self.hooks_off:
            return {base + offset for offset in self.hooks.get(name, ())}
        return None

    def replaced_for(self, name, base):
        """{address: index in replaces}"""
        return {base + r.offset: n for n, r in enumerate(self.replaces) if r.module == name}

    def origs_for(self, name, base):
        """The addresses of the module's functions that need a copy without the patch on their first word."""
        functions = set(self.pre_init_origs.get(name, ()))
        for plugin in self.plugins.values():
            functions.update(offset for module, offset in plugin['origs'].values() if module == name)
        return {base + offset for offset in functions}

    def orig_entries(self, name, bases):
        """{address of a trampoline in the plugin: the function whose copy stands there}"""
        origs = self.plugins[name]['origs'] if name in self.plugins else {}
        return {bases[name] + at: bases[module] + offset for at, (module, offset) in origs.items()}

    def trampolines_for(self, name, base):
        """{address: (slot, callback)}, all absolute."""
        tramps = self.plugins[name]['tramps'] if name in self.plugins else {}
        return {base + at: (base + slot, base + callback) for at, (slot, callback) in tramps.items()}

    def plugin_inputs(self, name):
        """What the lift of a plugin takes from its lines, for the lift cache's key; None for a module of the game."""
        plugin = self.plugins.get(name)
        return plugin and [plugin['image'], plugin['sha256'], *(sorted(plugin[k]) for k in ('stubs', 'seeds', 'origs'))]

    def for_pre_init_plugins(self, names):
        """For the lift that runs the plugins names for the first time (gen.py --pre-init-plugins): forgets what is known
        of them from an earlier run. The lines of the game's modules stay, so that their C is that of the final lift
        and is not compiled twice."""
        for plugin in self.plugins.values():
            for module, offset in plugin['origs'].values():
                self.pre_init_origs.setdefault(module, set()).add(offset)
        self.plugins.clear()
        for of_module in self.sites, self.codes, self.spins, self.entries:
            for name in names:
                of_module.pop(name, None)

    def calls_into(self, names):
        """{module: {function offset}}: what the sites of other modules reach in the modules names by @call."""
        reached = {}
        for name, sites in self.sites.items():
            words = () if name in names else (w for choices in sites.values() for _, words, _ in choices for w in words)
            for w in words:
                if isinstance(w, tuple) and w[0] == 'call' and w[1] in names:
                    reached.setdefault(w[1], set()).add(w[2])
        return reached


# ---------------------------------------------------------------- reading one

class _Reader:
    """Puts the lines of a patch file into a table. A method per kind of line takes its fields after the kind."""

    def __init__(self, mods):
        self.table = Table(bases={name: base for name, base, _ in mods})
        self.index = {}       # {set name: its index}
        self.where = ''       # file and line, for the errors
        self.native = False   # reading the table of gen.py --native

    def error(self, why):
        return PatchError(f'{self.where}: {why}')

    def read(self, name, text, native=False):
        self.native = native
        for n, line in enumerate(text.splitlines(), 1):
            self.where = f'{name}:{n}'
            fields = self.fields(line)
            if not fields:
                continue
            method, least, most = KINDS.get(fields[0], (None, 0, 0))
            if method is None or not least <= len(fields) - 1 <= most:
                raise self.error(f'cannot parse {line!r}')
            method(self, *fields[1:])

    def fields(self, line):
        path = re.match(r'\s*plugin(?:\s+\S+){3}\s+(?=")', line)   # a plugin line with its image as a JSON string
        if not path:
            return line.partition('#')[0].split()
        try:
            image, end = json.JSONDecoder().raw_decode(line, path.end())
        except json.JSONDecodeError as e:
            raise self.error(f'invalid quoted plugin image: {e.msg}') from None
        if not image:
            raise self.error('empty quoted plugin image')
        if line[end:].partition('#')[0].strip():
            raise self.error('unexpected text after quoted plugin image')
        return [*path[0].split(), image]

    # ---- fields

    def number(self, text, base=16):
        try:
            return int(text, base)
        except ValueError:
            raise self.error(f'{text!r} is no number') from None

    def set_named(self, name):
        if name not in self.index:
            raise self.error(f'unknown set {name}')
        return self.index[name]

    def module(self, name):
        if name not in self.table.bases:
            raise self.error(f'module {name} not in the layout')
        return name

    def plugin_named(self, name):
        if name not in self.table.plugins:
            raise self.error(f'{name} has no plugin line before this one')
        return self.table.plugins[name]

    def place(self, text):
        """<module>+<offset>"""
        module, plus, offset = text.partition('+')
        if not plus:
            raise self.error(f'expected <module>+<offset>, not {text!r}')
        return self.module(module), self.number(offset)

    def words(self, texts):
        out = []
        for text in texts:
            kind, colon, rest = text.partition(':')
            if not colon:
                out.append(self.number(text))
            elif kind == '@page' and rest[:1] == 'x':
                out.append(('page', self.number(rest[1:], 10)))
            elif kind == '@call':
                out.append(('call', *self.place(rest)))
            elif kind == '@host':
                at = self.number(rest)
                if at >= 2 * PAGE or at % 16:   # the runtime places its functions 16 bytes apart (co-op has the next page)
                    raise self.error(f'{text}: no place of a host function')
                out.append(('bl', at))
            elif kind == '@load' and page_load(rest):
                out += page_load(rest)
            else:
                raise self.error(f'{text!r} is no word')
        return out

    def choose(self, places, name, offset, choice):
        """Adds choice, (set, ..., original word), to those at a place."""
        choices = places.setdefault(name, {}).setdefault(offset, [])
        if any(k == choice[0] for k, *_ in choices):
            raise self.error(f'{name}+{offset:#x} patched twice by set {self.table.sets[choice[0]][0]}')
        if choices and choices[0][-1] != choice[-1]:
            raise self.error(f'{name}+{offset:#x} expects {choice[-1]:08x}, an earlier line {choices[0][-1]:08x}')
        choices.append(choice)

    # ---- lines

    def set(self, name, env, default, order=None):
        if name in self.index:
            raise self.error(f'set {name} defined twice')
        if order not in (None, 'ordered', 'under'):
            raise self.error(f'{order!r} after a set: only `ordered` or `under` may stand there')
        self.index[name] = k = len(self.table.sets)
        self.table.sets.append((name, env, self.number(default, 10)))
        if order:
            getattr(self.table, order).add(k)

    def site(self, set_name, module, offset, original, *words):
        self.choose(self.table.sites, self.module(module), self.number(offset),
                    (self.set_named(set_name), self.words(words), self.number(original)))

    def code(self, set_name, module, offset, old, new):
        self.choose(self.table.codes, self.module(module), self.number(offset),
                    (self.set_named(set_name), self.number(new), self.number(old)))

    def spin(self, module, head, *branches):
        heads = self.table.spins.setdefault(self.module(module), {})
        for branch in map(self.number, branches):
            if branch in heads:
                raise self.error(f'{module}+{branch:#x} is a back-edge twice')
            heads[branch] = self.number(head)

    def hook(self, module, *functions):
        if module == 'none' and not functions:
            self.table.hooks_off = True
        elif functions:
            self.table.hooks.setdefault(self.module(module), set()).update(map(self.number, functions))
        else:
            raise self.error(f'no function to watch in {module}')

    def entry(self, module, *offsets):
        self.table.entries.setdefault(self.module(module), set()).update(map(self.number, offsets))

    def buildid(self, module, build_id):
        self.table.build_ids[self.module(module)] = build_id.lower()

    def replace(self, set_name, module, offset, original, symbol, signature, calls=None):
        at = self.module(module), self.number(offset)
        if at in ((r.module, r.offset) for r in self.table.replaces):
            raise self.error(f'{module}+{offset} is replaced twice')
        if not replace.SYMBOL.fullmatch(symbol):
            raise self.error(f'{symbol!r} is no C function name')
        try:
            result, arguments = replace.parse_signature(signature)
        except replace.SignatureError as e:
            raise self.error(e) from None
        if calls is not None and not calls.startswith('calls='):
            raise self.error(f'expected calls=, not {calls!r}')
        called = [self.place(c) for c in calls[6:].split(',')] if calls else []
        self.table.replaces.append(replace.Replacement(self.set_named(set_name), *at, self.number(original), symbol, result,
                                                       arguments, called, self.native))

    def plugin(self, set_name, module, sha256, image):
        if self.module(module) in self.table.plugins:
            raise self.error(f'module {module} has two plugin lines')
        self.table.plugins[module] = {'set': self.set_named(set_name), 'sha256': sha256, 'image': image, 'expect': [],
                                      'stubs': set(), 'seeds': set(), 'origs': {}, 'tramps': {}}

    def expect(self, set_name, module, offset, old, new):
        k = self.set_named(set_name)
        plugin = next((p for p in self.table.plugins.values() if p['set'] == k), None)
        if plugin is None:
            raise self.error(f'set {set_name} owns no plugin')
        if (old == '*') != (new == '*'):
            raise self.error('`*` for one of old and new only')
        words = (None, None) if old == '*' else (self.number(old), self.number(new))
        plugin['expect'].append((self.module(module), self.number(offset), *words))

    def stub(self, module, offset):
        self.plugin_named(module)['stubs'].add(self.number(offset))

    def seed(self, module, *offsets):
        self.plugin_named(module)['seeds'].update(map(self.number, offsets))

    def orig(self, set_name, module, trampoline, function_module, function):
        plugin = self.plugin_named(module)
        if plugin['set'] != self.set_named(set_name):
            raise self.error(f'{module} belongs to another set than {set_name}')
        plugin['origs'][self.number(trampoline)] = self.module(function_module), self.number(function)

    def trampoline(self, module, offset, slot, callback):
        self.plugin_named(module)['tramps'][self.number(offset)] = self.number(slot), self.number(callback)


ANY = 1 << 30
KINDS = {name: (getattr(_Reader, name), least, most) for name, least, most in (   # the number of fields after the kind
    ('set', 3, 4), ('site', 5, ANY), ('code', 5, 5), ('spin', 3, ANY), ('hook', 1, ANY), ('entry', 2, ANY), ('buildid', 2, 2),
    ('replace', 6, 7), ('plugin', 4, 4), ('expect', 5, 5), ('stub', 2, 2), ('seed', 2, ANY), ('orig', 5, 5),
    ('trampoline', 4, 4))}


def load(path, mods, native=None):
    """The Table of the patch file path; mods: [(name, base, size)] from recomp/layout.py. native: (name, text) of the table
    of gen.py --native, read after it; path may be None then."""
    reader = _Reader(mods)
    if path is not None:
        reader.read(path, Path(path).read_text(encoding='utf-8'))
    if native:
        reader.read(*native, native=True)
    table = reader.table
    if table.hooks and table.hooks_off:
        raise PatchError(f'{path}: `hook none` beside a hooked function')
    base, size = next((base, size) for name, base, size in mods if name == 'main')
    table.page = base + size + PAGE - 1 & -PAGE
    if any(base < other < table.page + PAGE for _, other, _ in mods):
        raise PatchError(f'no room for the patch page after main ({table.page:#x})')
    return table


# ---------------------------------------------------------------- against the module

def check(table, mod, name):
    """Raises PatchError unless the module has what the table expects in it."""
    def word(offset, what):
        if not mod.in_text(mod.base + offset):
            raise PatchError(f'{name}+{offset:#x}: {what} outside .text')
        return mod.word(mod.base + offset)

    def expect(offset, want, what, hint=''):
        have = word(offset, what)
        if have != want:
            raise PatchError(f'{name}+{offset:#x}: module has {have:08x}, the {what} expects {want:08x}{hint}')

    build_id, wanted = (text.lower().rstrip('0') for text in (mod.nso.build_id, table.build_ids.get(name, '')))
    if name in table.build_ids and build_id != wanted:
        raise PatchError(f'{name}: the build id is {build_id}, the patch table is for {wanted}: another version of the game')
    for places, what in (table.sites, 'patch site'), (table.codes, 'code word'):
        for offset, choices in places.get(name, {}).items():
            expect(offset, choices[0][-1], what)
    for r in table.replaces:
        if r.module == name:
            expect(r.offset, r.word, f'replacement {r.symbol}', ': another version of the game or a wrong address')
    for branch, head in table.spins.get(name, {}).items():
        if branch_target(word(branch, 'spin wait'), mod.base + branch) != mod.base + head:
            raise PatchError(f'{name}+{branch:#x}: not a direct branch to the spin wait head {name}+{head:#x}')
    for at, places in table.trampolines_for(name, mod.base).items():
        words = [word(at - mod.base + 4 * k, 'trampoline') for k in range(4)]
        if trampoline_target(words, at) != places:
            raise PatchError(f'{name}+{at - mod.base:#x}: the words are no trampoline with the slot {places[0]:#x} and the '
                             f'callback {places[1]:#x}')


# ---------------------------------------------------------------- for the runtime

def header_text(table, marker):
    """patches.h, the table as the runtime sees it: lists as macros that take a macro for each entry."""
    def entries(name, rows):
        return f'#define {name}(X) ' + ' '.join(f'X({", ".join(map(str, row))})' for row in rows)

    def quoted(text):
        return f'"{text}"'

    lines = [f'// {marker}: code patch sets, generated by recomp/gen.py --patches. Do not edit or commit.', '#pragma once', '',
             f'#define RT_PATCH_COUNT {len(table.sets)}', f'#define RT_PATCH_PAGE {table.page:#x}ull',
             '// X(index, name, env switch, default)',
             entries('RT_PATCH_SETS', ((k, name, quoted(env), default) for k, (name, env, default) in enumerate(table.sets))),
             '']
    if table.plugins:
        plugins = sorted(table.plugins.items())
        writes = [(n, quoted(module), hex(offset), f'{old or 0:#010x}u', f'{new or 0:#010x}u', int(old is None))
                  for n, (_, plugin) in enumerate(plugins)
                  for module, offset, old, new in sorted(plugin['expect'], key=lambda write: write[:2])]
        lines += [f'#define RT_PLUGIN_COUNT {len(plugins)}', '// X(index, module, its set, SHA-256 of its .text after the init)',
                  entries('RT_PLUGINS', ((n, quoted(name), plugin['set'], quoted(plugin['sha256']))
                                         for n, (name, plugin) in enumerate(plugins))),
                  f'#define RT_PLUGIN_WRITE_COUNT {len(writes)}',
                  '// X(plugin index, module, offset, old word, new word, 1: any words, matched by place only): what '
                  'the init writes into game modules',
                  entries('RT_PLUGIN_WRITES', writes),
                  '// X(module, offset): the hook entries (seed lines) TOTK_PLUGIN_TRACE counts (runtime/plugin_init.c)',
                  entries('RT_PLUGIN_ROOTS', ((quoted(name), hex(offset)) for name, plugin in plugins
                                              for offset in sorted(plugin['seeds']))), '']
    picks = table.picks()
    if picks:
        lines += [f'#define RT_PATCH_PICK_COUNT {len(picks)}',
                  '// X(index, module, module offset, its ordered sets in the order its C tests them: rt_patch_pick 1 up)',
                  entries('RT_PATCH_PICKS', ((n, quoted(name), hex(offset), *sets)
                                             for n, (name, offset, sets) in enumerate(picks))), '']
    return '\n'.join(lines)
