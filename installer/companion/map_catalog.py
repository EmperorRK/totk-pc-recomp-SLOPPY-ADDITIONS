"""The Compendium's quest log and outfits from the player's RomFS, and what a save says about them. Ported from our own
builder for the old ZGW map (tools/compendium-patcher/lib/build_markers.py: extract_quests, extract_outfits and the
reader in its save-format.mjs), without its Zelda Dungeon and ZGW wiki matching.

Quests: RSDB/Challenge rows listed in the adventure log, their ChallengeMsg/Info_<id> texts, steps and step
destinations. The save keeps each quest's state in the enum Step_<id>: NotReady (locked), Ready (can start),
Complete, or the hash of the current step's name. A quest's DependFlagName is a GameDataList Bool or a BoolExp
program, evaluated here with three-valued logic (None: the save does not say).

Outfits: every armor piece of RSDB/PouchActorInfo with its upgrade ranks (ArmorNextRankActor), the materials and
rupees of each upgrade (the piece's EnhancementMaterial), the shops that sell it (ShopParam GoodsList of NPCs and the
Bargainer statues) and the chests that hold it. The save says which pieces were ever obtained (IsGet.<actor>), which
are carried (Pouch.Armor.Content.Name) and how many of each material the pouch holds.
"""
import math
import re
import struct

from . import map_formats as formats
from .map_places import SHOP_ACTORS
from .saves import murmur3

CATEGORIES = {'Main': 'main', 'ImportantMini': 'side_adventure', 'Sub': 'shrine', None: 'side_quest'}
MAP_CATS = {'main': 'Main Quest', 'side_adventure': 'Side Adventure', 'shrine': 'Shrine Quest', 'side_quest': 'Side Quest'}
NOT_READY, READY, COMPLETE = murmur3('NotReady'), murmur3('Ready'), murmur3('Complete')

ARMOR_SLOTS = {'Head': 'head', 'Upper': 'body', 'Lower': 'legs'}
SETTLEMENTS = ('City', 'District', 'Stable')
# Set names by the armor's SeriesName, and by armor number for pieces without one. Our own English labels.
SERIES = {
    'Hylia': 'Hylian set', 'HyliaArmor': "Soldier's set", 'Climb': 'Climbing set', 'Sheikah': 'Stealth set',
    'NightGlow': 'Radiant set', 'Gerudo': 'Desert Voe set', 'Goron': 'Flamebreaker set', 'Rito': 'Snowquill set',
    'Zora': 'Zora set', 'Rubber': 'Rubber set', 'Power': 'Barbarian set', 'Korok': 'Set of the Wild',
    'RoyalGuard': 'Royal Guard set', 'Ancient': 'Divine Helms', 'Dark': 'Dark set', 'Phantom': 'Phantom set',
    'PhantomGanon': 'Evil Spirit set', 'Tingle': "Tingle's set", 'Kishin': 'Fierce Deity set',
    'OcarinaOfTime': 'Set of Time', 'WindWaker': 'Set of the Wind', 'TwilightPrincess': 'Set of Twilight',
    'SkywardSword': 'Set of the Sky', 'Zelda1': 'Set of the Hero', 'Awakening': 'Set of Awakening',
    'ChemicalFire': 'Ember set', 'ChemicalIce': 'Frostbite set', 'ChemicalElectric': 'Charged set',
    'Diving': 'Glide set', 'LightEmission': "Miner's set", 'MagicArmor': 'Mystic set', 'NotSlippy': 'Froggy set',
    'UnderGround': 'Depths set', 'Yiga': 'Yiga set', 'Zonanium': 'Zonaite set', 'Archaic': 'Archaic set',
}
ID_GROUPS = {
    **{k: 'Gerudo jewelry' for k in ('024', '025', '026', '027', '028', '029')},
    **{k: 'Monster masks' for k in ('045', '055', '056', '1125', '022')},
    **{k: 'Archaic set' for k in ('1043', '1044')},
    **{k: 'Boots' for k in ('049', '141')},
}
EFFECTS = {
    'ResistCold': 'Cold resistance', 'ResistHot': 'Heat resistance', 'ResistElectric': 'Shock resistance',
    'ResistBurn': 'Flame guard', 'ResitLightning': 'Lightning proof', 'SwimSpeedUp': 'Swim speed up',
    'QuietnessUp': 'Stealth up', 'ClimbSpeedUp': 'Climb speed up', 'AttackUp': 'Attack up',
    'AttackUpCold': 'Attack up (cold)', 'AttackUpHot': 'Attack up (heat)', 'AttackUpThunderstorm': 'Attack up (storms)',
    'SandMoveUp': 'Sand speed up', 'SnowMoveUp': 'Snow speed up', 'MiasmaGuard': 'Gloom resistance',
    'NightGlow': 'Glows at night', 'LightEmission': 'Glow', 'DivingMobilityUp': 'Skydive mobility up',
    'NotSlippy': 'Slip resistance', 'RupeeGuard': 'Rupee padding', 'DecreaseZonauEnergy': 'Zonaite charge up',
    'EnableUseSwordBeam': 'Master Sword beam up', 'MaskMoriblin': 'Disguise (Moblins)',
    'MaskLizalfos': 'Disguise (Lizalfos)', 'MaskLynel': 'Disguise (Lynels)', 'MaskAll': 'Disguise (monsters)',
    'MaskBokoblin': 'Disguise (Bokoblins)', 'MaskHorablin': 'Disguise (Horriblins)', 'Disguise': 'Disguise',
}
ARMOR_NAMES, MATERIAL_NAMES, MATERIAL_COUNTS = (murmur3('Pouch.Armor.Content.Name'), murmur3('Pouch.Material.Content.Name'),
                                                murmur3('Pouch.Material.Content.StockNum'))
# Cece in Hateno's clothes shop raises and lowers the hood of the Hylian Hood Link wears. The two forms are actors of
# their own that name each other (PouchActorInfo ConversionTargetActor); who does it is only in her event flow.
CONVERTER = 'Npc_HatenoVillage019_SisterA'
# Two pieces that no chest or shop has: the event flows of their givers hand them over. Yona repairs the Zora Armor in the
# quest RepairArmor; the Lightning Helm is the top prize of the Yiga arena (SecretBase_MiniGame), whose host stands in the
# Yiga Clan Hideout (location Assassin).
GIFTS = {
    'Armor_006_Upper': {'type': 'quest', 'id': 'RepairArmor', 'how': 'bring Yona an ancient arowana'},
    'Armor_115_Head': {'type': 'prize', 'location': 'Assassin',
                       'how': 'wear the Yiga set and beat nine fighters within a minute of training'},
}
SAVE_POS = murmur3('PlayerStatus.SavePos')


def stem(path):
    return path.rsplit('/', 1)[-1].split('.', 1)[0] if path else ''


def point(v):
    return [round(float(v[0]), 1), round(float(v[1]), 1), round(float(v[2]), 1)]


def _table(rf, prefix, suffix='.byml.zs'):
    hits = rf.find(prefix, suffix)
    return formats.byml(rf.read(hits[-1])) if hits else None


def _names(messages, path):
    blob = messages.get(path)
    return formats.msbt(blob) if blob is not None else {}


# ---- quests

def quests(rf, messages, layer):
    """{'quests': [...], 'logic': {'exprs', 'bools', 'enums'}}. layer(x, y, z) -> 'S', 'G' or 'U'."""
    rows = _table(rf, 'RSDB/Challenge.Product.', '.rstbl.byml.zs') or []
    gd = (_table(rf, 'GameData/GameDataList.Product.') or {}).get('Data') or {}
    npc = _names(messages, 'ActorMsg/Npc.msbt')
    places = {**_names(messages, 'LocationMsg/Location.msbt'), **_names(messages, 'LocationMsg/Dungeon.msbt')}
    bools = {r['Hash']: int(bool(r.get('DefaultValue', 0))) for r in gd.get('Bool') or []}
    enums = {r['Hash']: {'order': list(r.get('Values') or []), 'default': r.get('DefaultValue')} for r in gd.get('Enum') or []}
    exps = {r['Hash']: [list(op) for op in r['Values']] for r in gd.get('BoolExp') or []}
    step_quest = {murmur3(f'Step_{stem(r["__RowId"])}'): stem(r['__RowId']) for r in rows}
    logic = {'exprs': {}, 'bools': {}, 'enums': {}}

    def requires(flag):
        h = murmur3(flag)
        kind, used = _include(h, exps, bools, enums, logic)
        return {'kind': kind, 'hash': h, 'quests': sorted(step_quest[e] for e in used if e in step_quest)}

    def points(node, out):
        if isinstance(node, dict):
            if all(k in node for k in ('X', 'Y', 'Z')):
                p = point((node['X'], node['Y'], node['Z']))
                if all(math.isfinite(v) for v in p) and p not in out:
                    out.append(p)
                return out
            for v in node.values():
                points(v, out)
        elif isinstance(node, list):
            for v in node:
                points(v, out)
        return out

    def where(p):
        return [p[0], p[1], p[2], layer(*p)]

    clean = lambda text: re.sub(r'\n{3,}', '\n\n', text.replace('\r', '')).strip()
    out = []
    for row in rows:
        qid = stem(row['__RowId'])
        msg = _names(messages, f'ChallengeMsg/Info_{qid}.msbt')
        if row.get('IsListAdventureLog') is False or 'Name' not in msg:
            continue
        giver = stem(row.get('RequestActor'))
        steps, starts = [], []
        for step in row.get('Steps') or []:
            dest = step.get('DestinationPoint')
            steps.append({'name': step['Name'], 'hash': murmur3(step['Name']), 'text': clean(msg.get(step['Name'], '')),
                          'points': [where(p) for p in points(dest, [])]})
            for d in dest or []:
                if isinstance(d, dict) and d.get('Actor') == row.get('RequestActor'):
                    for p in points(d, []):
                        if p not in starts:
                            starts.append(p)
        if 'Complete' in msg and not any(s['name'] == 'Complete' for s in steps):
            steps.append({'name': 'Complete', 'hash': COMPLETE, 'text': clean(msg['Complete']), 'points': []})
        exact = bool(starts)
        start = [where(p) for p in starts] if exact else next((s['points'] for s in steps if s['points']), [])
        region = stem(row.get('RequestLocation'))
        depend = row.get('DependFlagName')
        out.append({'id': qid, 'name': msg['Name'], 'category': CATEGORIES.get(row.get('Category'), 'side_quest'),
                    'sort': row.get('SortIndex', 99999), 'giver': npc.get(f'{giver}_Name', ''), 'giver_actor': giver,
                    'region': places.get(region, region), 'flag': murmur3(f'Step_{qid}'),
                    'start': {'points': start[:4], 'exact': exact}, 'requires': requires(depend) if depend else None,
                    'steps': steps})
    out.sort(key=lambda q: (q['category'], q['sort'], q['name']))
    # Quests of one giver in consecutive sort order follow each other.
    chains = {}
    for q in out:
        if q['giver_actor'].lower().startswith(('npc_', 'subchallnpc')):
            chains.setdefault(q['giver_actor'], []).append(q)
    for chain in chains.values():
        chain.sort(key=lambda q: q['sort'])
        for a, b in zip(chain, chain[1:]):
            if b['sort'] - a['sort'] == 1:
                b['after'] = a['id']
    return {'quests': out, 'logic': logic}


def _include(h, exps, bools, enums, logic):
    """Add flag h, a BoolExp with every sub-expression, bool and enum it reads, or a plain bool, to logic.
    Returns (kind 'exp', 'bool' or 'unknown', the enum hashes it compares)."""
    if h in exps:
        used, todo, seen = set(), [h], set()
        while todo:
            cur = todo.pop()
            if cur in seen or cur not in exps:
                continue
            seen.add(cur)
            logic['exprs'][str(cur)] = exps[cur]
            for op in exps[cur]:
                arg = op[1] if len(op) > 1 else None
                if op[0] == 0 and arg in bools:
                    logic['bools'][str(arg)] = bools[arg]
                elif op[0] in (1, 12) and arg in enums:
                    logic['enums'][str(arg)] = enums[arg]
                    used.add(arg)
                elif op[0] == 10 and arg is not None:
                    todo.append(arg)
        return 'exp', used
    if h in bools:
        logic['bools'][str(h)] = bools[h]
        return 'bool', set()
    return 'unknown', set()


def flag_logic(rf, names):
    """{'exprs', 'bools', 'enums'} for the GameDataList flags names (Bools or BoolExps), for flag_value."""
    gd = (_table(rf, 'GameData/GameDataList.Product.') or {}).get('Data') or {}
    bools = {r['Hash']: int(bool(r.get('DefaultValue', 0))) for r in gd.get('Bool') or []}
    enums = {r['Hash']: {'order': list(r.get('Values') or []), 'default': r.get('DefaultValue')} for r in gd.get('Enum') or []}
    exps = {r['Hash']: [list(op) for op in r['Values']] for r in gd.get('BoolExp') or []}
    logic = {'exprs': {}, 'bools': {}, 'enums': {}}
    for name in names:
        _include(murmur3(name), exps, bools, enums, logic)
    return logic


def flag_value(progress, logic, name):
    """True or False for the flag name in this save, None when neither the save nor the game data says."""
    h = murmur3(name)
    if str(h) in logic['exprs']:
        return _bool_exp(h, progress, logic, {})
    v = _value(progress, h)
    if v is None:
        d = logic['bools'].get(str(h))
        return None if d is None else bool(d)
    return v != 0


def _value(progress, h):
    v = progress.get(h)
    return int(v) if isinstance(v, bool) else v


def _bool_exp(key, progress, logic, cache):
    """A BoolExp program: 0 push a bool, 10 push a sub-expression, 1 (equal) or 12 (later than) then 2 compare an
    enum with a value, 3 and, 4 or, 5 not. None is unknown and propagates as in three-valued logic."""
    if key in cache:
        return cache[key]
    program = logic['exprs'].get(str(key))
    if program is None:
        return None
    cache[key] = None
    stack, pending = [], None
    for op in program:
        code, arg = op[0], op[1] if len(op) > 1 else None
        if code == 0:
            v = _value(progress, arg)
            if v is None:
                d = logic['bools'].get(str(arg))
                stack.append(None if d is None else bool(d))
            else:
                stack.append(v != 0)
        elif code == 10:
            stack.append(_bool_exp(arg, progress, logic, cache))
        elif code in (1, 12):
            pending = (code, arg)
        elif code == 2 and pending:
            kind, h = pending
            pending = None
            info = logic['enums'].get(str(h)) or {}
            cur = _value(progress, h)
            cur = info.get('default') if cur is None else cur
            if cur is None:
                stack.append(None)
            elif kind == 1:
                stack.append(cur == arg)
            else:
                order = info.get('order') or []
                stack.append(order.index(cur) > order.index(arg) if cur in order and arg in order else None)
        elif code in (3, 4) and len(stack) >= 2:
            b, a = stack.pop(), stack.pop()
            if code == 3:
                stack.append(False if a is False or b is False else None if a is None or b is None else True)
            else:
                stack.append(True if a is True or b is True else None if a is None or b is None else False)
        elif code == 5 and stack:
            v = stack.pop()
            stack.append(None if v is None else not v)
        else:
            stack.append(None)
    cache[key] = stack[-1] if stack else None
    return cache[key]


def quest_states(progress, data):
    """{quest id: [state, step, can start]}: state locked, available, active or done; step the current step's name;
    can start True, False or None (unknown) for an available quest."""
    out, cache = {}, {}
    for q in data['quests']:
        v = _value(progress, q['flag'])
        if v is None or v == NOT_READY:
            out[q['id']] = ['locked', None, False]
        elif v == READY:
            req, can = q.get('requires'), True
            if req and req['kind'] == 'bool':
                b = _value(progress, req['hash'])
                can = b != 0 if b is not None else bool(data['logic']['bools'].get(str(req['hash'])))
            elif req and req['kind'] == 'exp':
                can = _bool_exp(req['hash'], progress, data['logic'], cache)
            elif req:
                can = None
            out[q['id']] = ['available', None, can]
        elif v == COMPLETE:
            out[q['id']] = ['done', 'Complete', None]
        else:
            step = next((s['name'] for s in q['steps'] if s['hash'] == v), None)
            out[q['id']] = ['active', step, None]
    return out


# ---- outfits

def outfits(rf, messages, places, shops):
    """{'sets': [{name, pieces}]}. places: map_places.scan's list (for armor chests and place names); shops: actor ->
    positions of the shop actors the scan saw (map_places.scan, shops=)."""
    items = _names(messages, 'ActorMsg/PouchContent.msbt')
    npc = _names(messages, 'ActorMsg/Npc.msbt')
    pouch = _table(rf, 'RSDB/PouchActorInfo.') or []
    armor = {r['__RowId']: r for r in pouch if r.get('PouchCategory') == 'Armor'}
    label = lambda actor: (items.get(f'{actor}_Name') or '').strip()

    def material(actor):
        if label(actor):
            return actor
        alt = re.sub(r'^(?:Item|Animal)_([A-Za-z]+)_', r'Item_\1Get_', actor)
        return alt if label(alt) else actor

    def pack(actor):
        path = f'Pack/Actor/{actor}.pack.zs'
        if path not in rf.files:
            return {}, {}
        members = formats.sarc(rf.read(path))
        param = next((formats.byml(b) for n, b in members.items() if n.startswith('Component/ArmorParam/')), {}) or {}
        table = next((formats.byml(b) for n, b in members.items() if n.startswith('GameParameter/GameParameterTable/')), {}) or {}
        ref = ((table.get('Components') or {}).get('EnhancementMaterial') or '').lstrip('?')
        return param, (formats.byml(members[ref]) if ref in members else {}) or {}

    towns = [(p['name'], (p['x'], p['y'], p['z'])) for p in places if p.get('kind') in SETTLEMENTS]
    named = [(p['name'], (p['x'], p['y'], p['z'])) for p in places if p.get('location') and p.get('name')]

    def near(pt, town=False):
        pool = [t for t in towns if math.dist(t[1], pt) < 300] if town else []
        best = min(pool or named, key=lambda t: math.dist(t[1], pt), default=None)
        return best[0] if best else ''

    nxt = {a: stem(r.get('ArmorNextRankActor', '')) for a, r in armor.items()}
    upgraded = {n for n in nxt.values() if n}
    order = lambda a: (int(m.group(1)) if (m := re.match(r'Armor_(\d+)', a)) else 10 ** 9, a)
    pieces, by_actor, seen = [], {}, set()
    for base in sorted(armor, key=order):
        name, slot = label(base), ARMOR_SLOTS.get(base.rsplit('_', 1)[-1])
        if base in upgraded or not name or not slot or name in seen:
            continue
        seen.add(name)
        ranks = [base]
        while nxt.get(ranks[-1]) in armor and len(ranks) < 6:
            ranks.append(nxt[ranks[-1]])
        packs = [pack(a) for a in ranks]
        levels = []
        for i, actor in enumerate(ranks):
            mats, rupees = [], None
            if i:
                enh = packs[i - 1][1]
                for m in enh.get('Items') or []:
                    mid = material(stem(m.get('Actor', '')))
                    mats.append([mid, label(mid) or mid, m.get('Number', 1)])
                rupees = enh.get('Price') or None
            levels.append({'actor': actor, 'mats': mats, 'rupees': rupees})
        series = packs[0][0].get('SeriesName') or ''
        price = armor[base].get('BuyingPrice') or 0
        effect = armor[base].get('ArmorEffectType')
        record = {'id': base, 'name': name, 'slot': slot, 'series': series, 'sort': len(pieces),
                  'set': SERIES.get(series) or ID_GROUPS.get(re.match(r'Armor_(\d+)', base).group(1)) or name,
                  'effect': '' if not effect or effect == 'None' else EFFECTS.get(effect, re.sub(r'(?<=[a-z])(?=[A-Z])', ' ', effect)),
                  'price': price if price > 0 else None, 'levels': levels, 'sources': []}
        pieces.append(record)
        for a in ranks:
            by_actor[a] = record

    def attach(actor, src):
        rec = by_actor.get(actor)
        if rec is None:
            return
        key = lambda s: (s['type'], s.get('who'), s.get('place'), tuple((s.get('points') or [[]])[0]))
        if all(key(e) != key(src) for e in rec['sources']):
            rec['sources'].append(src)

    goods_of = {}
    for path in rf.find('Pack/Actor/', '.pack.zs'):
        actor = stem(path)
        if not actor.startswith(SHOP_ACTORS) or actor not in shops:
            continue
        members = formats.sarc(rf.read(path))
        blob = next((b for n, b in members.items() if n.startswith('Component/ShopParam/')), None)
        goods = []
        for g in ((formats.byml(blob) or {}).get('GoodsList') or []) if blob else []:
            item = stem(g.get('Actor', ''))
            if not item.startswith('Armor_'):
                continue
            req = g.get('ReleaseRequirements') or {}
            later = bool(req.get('IsCheckReleaseGameData') and req.get('ReleaseGameData'))
            goods.append((item, bool(req.get('IsCheckGetFlag')) and not later, later, g.get('PriceOffset') or 0,
                          g.get('Currency') or 'Rupee'))
        if goods:
            goods_of[actor] = goods
    statue_goods, statue_pts, vendors = {}, [], []
    for actor in [a for a in goods_of if not a.startswith('Npc_')]:
        for g in goods_of.pop(actor):
            statue_goods.setdefault(g[0], g)
        statue_pts.extend(point(t) for t in shops.get(actor, [])[:1])
    for actor, goods in goods_of.items():
        who = label(actor) or npc.get(f'{actor}_Name') or npc.get(re.sub(r'_[A-Za-z]+\d*$', '', actor) + '_Name') or ''
        vendors.append((who, None, [point(t) for t in shops.get(actor, [])[:4]], goods))
    vendors.append(('Bargainer Statue', '', statue_pts, list(statue_goods.values())))
    for who, place, pts, goods in vendors:
        if not who:
            continue
        if place is None:
            place = ' · '.join(dict.fromkeys(w for w in (near(p, True) for p in pts) if w))
        for item, rebuy, later, offset, currency in goods:
            price = (armor.get(item, {}).get('BuyingPrice') or 0) + offset
            attach(item, {'type': 'shop', 'who': who, 'place': place, 'points': pts, 'price': price if price > 0 else None,
                          'currency': 'poe' if currency == 'MinusRupee' else 'rupee', 'rebuy': rebuy, 'later': later})
    # The lowered hood names the raised one as the actor it stands for (FakeActorName). The game gives both one name, so
    # it is only listed when a mod renames it, as ZGW does. No shop sells it.
    ids = {rec['id'] for rec in pieces}
    for rec in pieces:
        row = armor[rec['id']]
        of = row.get('ConversionTargetActor')
        if of in ids and row.get('FakeActorName') == of:
            rec['price'] = None
            pts = [point(t) for t in shops.get(CONVERTER, [])[:1]]
            attach(rec['id'], {'type': 'convert', 'who': npc.get(f'{CONVERTER}_Name') or 'Cece', 'points': pts,
                               'place': near(pts[0], True) if pts else '', 'of': of, 'ofName': label(of)})
    spots = _names(messages, 'LocationMsg/Location.msbt')
    for actor, gift in GIFTS.items():
        if actor in by_actor:
            by_actor[actor]['price'] = None
            attach(actor, {**gift, 'place': spots.get(gift['location'], '')} if 'location' in gift else
                   {**gift, 'name': _names(messages, f'ChallengeMsg/Info_{gift["id"]}.msbt').get('Name', gift['id'])})
    for p in places:
        if p.get('kind') == 'Chest' and str(p.get('reward', '')).startswith('Armor_'):
            pt = (p['x'], p['y'], p['z'])
            attach(p['reward'], {'type': 'chest', 'place': near(pt), 'points': [point(pt)], 'id': p['id']})
    for rec in pieces:
        rec['sources'].sort(key=lambda s: (0 if s['type'] == 'chest' else 1) + (2 if s.get('rebuy') else 0))
    sets = {}
    for rec in pieces:
        sets.setdefault(rec['set'], []).append(rec)
    return {'sets': [{'name': n, 'pieces': ps} for n, ps in sorted(sets.items(), key=lambda kv: kv[1][0]['sort'])]}


def _array(progress, h, size):
    """A str64[] (size 64) or int[] (size 4) value: an offset to a u32 count and the items; [] when absent or damaged."""
    where = progress.index.get(h)
    if not where:
        return []
    at = struct.unpack_from('<I', progress.data, where[1] + 4)[0]
    if at < progress.data_offset or at + 4 > len(progress.data):
        return []
    count = struct.unpack_from('<I', progress.data, at)[0]
    if at + 4 + count * size > len(progress.data):
        return []
    if size == 4:
        return list(struct.unpack_from(f'<{count}i', progress.data, at + 4))
    return [progress.data[at + 4 + i * 64:at + 68 + i * 64].split(b'\0', 1)[0].decode('utf-8', 'replace') for i in range(count)]


def outfit_state(progress, data):
    """{'pieces': {piece id: [highest level ever obtained, level carried now]} (-1: never / not carried),
    'materials': {actor: count}}."""
    carried = set(_array(progress, ARMOR_NAMES, 64))
    names, counts = _array(progress, MATERIAL_NAMES, 64), _array(progress, MATERIAL_COUNTS, 4)
    materials = {}
    for n, c in zip(names, counts):
        if n and c > 0:
            materials[n] = materials.get(n, 0) + c
    pieces = {}
    for s in data['sets']:
        for p in s['pieces']:
            ever = now = -1
            for i, lv in enumerate(p['levels']):
                if _value(progress, f'IsGet.{lv["actor"]}'):
                    ever = i
                if lv['actor'] in carried:
                    now = i
            pieces[p['id']] = [max(ever, now), now]
    return {'pieces': pieces, 'materials': materials}


def save_position(progress):
    """PlayerStatus.SavePos, where the slot was saved, as [x, y, z]; None when absent or implausible."""
    where = progress.index.get(SAVE_POS)
    if not where or where[0] != 'vec3':
        return None
    at = struct.unpack_from('<I', progress.data, where[1] + 4)[0]
    if at + 12 > len(progress.data):
        return None
    p = struct.unpack_from('<3f', progress.data, at)
    if not all(math.isfinite(v) and abs(v) < 20000 for v in p) or not any(p):
        return None
    return [round(v, 1) for v in p]
