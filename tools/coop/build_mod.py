"""Builds the mod CoopPeer from the player's own game files: the actors that stand for the other players and their horses in
online co-op, and the story characters a player can be drawn as (the setting coop_character).

    python tools/coop/build_mod.py [--over <mod romfs>]... <romfs> <output folder>

A Setup for testing online co-op runs it (installer/core/modparts.py, Coop) with ZGW's files as --over: the mod adds rows to the
game's actor tables, and those have to be ZGW's tables when ZGW is played. Python 3.14. Nothing from the game is in this repository.

What it makes, under <output folder>/romfs:

A figure for another player, CoopPeer_link and CoopPeer_<character>. The game has no actor that looks like Link and can
stand in the world without being the player: PouchPlayer (the Link in the inventory) has his model, animations, clothes
and cloth, but only the inventory draws him; Tulin the sage is drawn in the world, has a body and can be placed. So a figure is
PouchPlayer's looks on Tulin's body. Everything that would make it act (schedule, perception, voice, life, ragdoll, looking
around) is left out: the network moves it.

A horse for another player, CoopPeer_horse<_kind>. The game's mannequin horse of each kind has the looks of a horse and none of
the riding, but nothing that can be moved either: it gets the figure's body. Its own behaviour stays, as the game starts
no animation without one, and without an animation there is no skeleton to pose.

For the player drawn as a character (runtime/char_model.c): the character's model is that figure's, and two members of the player's
own pack are laid out in CoopPeer/ for the game to swap in.
"""
import copy
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import characters  # noqa: E402
import gamefiles as gf  # noqa: E402

BODY, LOOKS, PLAYER = 'Npc_Tulin_Sage', 'PouchPlayer', 'Player'
FIGURE = 'CoopPeer_'
HORSES = ('', '_00L', '_01L', '_Epona', '_Gold', '_SpPattern', '_Zelda')   # the game's kinds of horse, as its names end
LINK_MODEL = 'Link.Link_RaulSkin'
SPARE = 4096   # bytes added to every size entry

# The parts of a figure (its components). SensorHitRef makes a figure notice that it was hit, which friendly fire needs; it has
# no life, so nothing comes of the hit here.
LOOKS_PARTS = ('AIInfoRef', 'ASInfoRef', 'ASRef', 'ActorLogicNodeRef', 'AnimationRef', 'ChemicalRef', 'EventMemberRef',
               'GameLifeConditionRef', 'LODRef', 'LifterRef', 'ModelBindRef', 'ModelInfoRef')
BODY_PARTS = ('AffiliationRef', 'PreActorSettingRef', 'SensorHitRef', 'SoundOcclusionRef', 'SystemSetting', 'WorldInfoRef')
# The player's own effects, sounds and sparks of a hit: runtime/coop_effects.c starts them as they start on the player.
VOICE_PARTS = ('ELinkRef', 'ReactionRef', 'SLinkRef', 'XLinkRef')
# Parts of a mannequin horse that would take hits, burn, or be asked for by an event
HORSE_WITHOUT = ('AffiliationRef', 'ChemicalRef', 'ConditionRef', 'EventMemberRef', 'NavMeshObjectRef', 'SensorHitRef', 'SoundFootStepRef')
# What is taken from a body so that it only stands there
CALM = ('EyeTextureScrollNamePathAry', 'LookIKControllerNamePathAry', 'LookingControllerNamePathAry', 'RagdollReaction', 'RagdollStructure')
SENSORS = ('CColSensorNamePathAry', 'ControllerSensorNamePathAry', 'RigidBodySensorNamePathAry')
CLOTH = ('Cloth', 'ClothList', 'ClothReaction', 'HelperBoneList')
# Never removed for being far away
RADII = ('DeleteRadiusOffset', 'DisplayDistanceType', 'DisplayRadius', 'LoadRadius', 'UnloadRadiusOffset')


def actor(name): return f'Actor/{name}.engine__actor__ActorParam.bgyml'
def phive(kind, name): return f'Phive/{kind}/{name}.phive__{kind}.bgyml'
def source(member): return 'Work/' + member.removesuffix('.bgyml') + '.gyml'   # how one member names another
def texts(value): return [value] if isinstance(value, str) else [t for v in (value.values() if isinstance(value, dict) else value if isinstance(value, list) else ()) for t in texts(v)]
def member(ref): return ref.removeprefix('?').removeprefix('Work/').removesuffix('.gyml').removesuffix('.bgyml') + '.bgyml'


ANIMATION = 'Component/AnimationParam/{}.engine__component__AnimationParam.bgyml'
PHYSICS = 'Component/Physics/{}.engine__component__PhysicsParam.bgyml'
MODEL_INFO = 'Component/ModelInfo/{}.engine__component__ModelInfo.bgyml'
EQUIPMENT = 'Component/EquipmentUserParam/{}.game__component__EquipmentUserParam.bgyml'


class Builder:
    def __init__(self, romfs):
        self.romfs = romfs
        self.out = {}     # path: contents, unpacked
        self.sizes = {}   # a model's path: its size entry
        self.actors = []  # (name, 'figure' or the horse it is made from)
        self.packs = {}
        self.table = gf.SizeTable(romfs.read(romfs.newest('System/Resource/ResourceSizeTable.')))
        body = self.pack(BODY)
        self.body_physics = self.read(body, PHYSICS.format('Npc_Rito_Moto_Young'))
        self.body_controllers = self.read(body, phive('ControllerSetParam', 'Npc_Rito_Moto_Young'))

    def pack(self, name):
        if name not in self.packs:
            self.packs[name] = gf.sarc_read(self.romfs.read(f'Pack/Actor/{name}.pack.zs'))
        return self.packs[name]

    @staticmethod
    def read(members, name):
        return gf.byml_read(members[name])

    def body(self, members, name, controllers):
        """Gives the actor the shared body with these controllers; the reference to it."""
        path = phive('ControllerSetParam', name)
        members[path] = gf.byml_write(controllers)
        members[PHYSICS.format(name)] = gf.byml_write(self.body_physics | {'ControllerSetPath': source(path)})
        return '?' + PHYSICS.format(name)

    def add(self, name, kind, members, param):
        members[actor(name)] = gf.byml_write(param)
        self.out[f'Pack/Actor/{name}.pack.zs'] = gf.sarc_write(members)
        self.actors.append((name, kind))

    # ---- players

    def figure(self, who):
        name, looks, body = FIGURE + who, self.pack(LOOKS), self.pack(BODY)
        members = {path: data for path, data in (body | looks).items() if not path.startswith('Actor/')}
        looks_param, body_param = (self.read(p, actor(n))['Components'] for p, n in ((looks, LOOKS), (body, BODY)))
        parts = {k: looks_param[k] for k in LOOKS_PARTS if k in looks_param} | {k: body_param[k] for k in BODY_PARTS if k in body_param}

        player = self.pack(PLAYER)
        for key in VOICE_PARTS:
            parts[key] = self.inherited(player, actor(PLAYER), key)
            members.update(self.with_all(player, member(parts[key])))

        def own(key, path, content):
            members[path] = content if isinstance(content, bytes) else gf.byml_write(content)
            parts[key] = '?' + path
        # Every figure has a model of its own: the player's model file may be another character's in this very game.
        own('ModelInfoRef', MODEL_INFO.format(name), {'FmdbName': characters.NEW_NAME, 'ModelProjectName': name, 'ModelVariationAnims': []})
        if who != 'link':
            own('AnimationRef', ANIMATION.format(name), self.keep_proportions())
        # The clothes draw themselves, as an NPC's do; the player's are drawn by the player's code, which is not here.
        own('EquipmentUserRef', EQUIPMENT.format(name), {
            '$parent': source(EQUIPMENT.format(LOOKS)), 'IsDrawByUser': False})
        # Arrows as the player has them. PouchPlayer has a single one, and puts it into the inventory's picture.
        own('ShooterRef', f'Component/ShooterParam/{name}.game__component__ShooterParam.bgyml', {
            'IsDeleteShootableActorsOnDelete': True, 'ShootableActorSettings': [{
                'Actor': source(actor('NormalArrow')), 'CreateMethod': 'OnInitialization', 'CreateNumOnInitialization': 1,
                'CreatePriority': 'High', 'IsAttachInitAllCreate': False, 'IsMakeReserveActor': True, 'IsMakeReserveActorShooting': True,
                'IsWaitCreationChangeReadyState': True, 'KeyHash': 0, 'MaxActors': 8, 'ParamNum': 12}]})

        controllers = copy.deepcopy(self.body_controllers)
        mine = self.read(looks, phive('ControllerSetParam', 'PauseMenuPlayer'))
        controllers.update({key: mine[key] for key in CLOTH})
        controllers.update({key: [] for key in CALM})
        # Things pass through the body. The network puts it where its player is, so to anything it stands on it would be a weight that
        # cannot be lifted: a platform could not rise below another player.
        weight = dict(controllers['MatterRigidBodyNamePathAry'][0])
        path = phive('CharacterMatterRigidBodyParam', name)
        members[path] = gf.byml_write({'$parent': weight['FilePath'], 'LayerEntity': 'NoHit'})
        controllers['MatterRigidBodyNamePathAry'] = [weight | {'FilePath': source(path)}]
        # What can hit it: as an NPC, players' arrows and blades included; Tulin lets those through.
        path = phive('ContactCollectionSensorParam', 'CoopPeerReceipt')
        members[path] = gf.byml_write({'LayerHitMask': 'NPCReceipt', 'SortTypePoint': 'DistanceFromOtherLastPosition'})
        target, = (sensor for sensor in controllers['CColSensorNamePathAry'] if sensor['Name'] == 'Tgt')
        target['FilePath'] = source(path)
        parts['PhysicsRef'] = self.body(members, name, controllers)
        self.add(name, 'figure', members, {'Category': 'NPC', 'Components': parts})

    def model(self, who, data, own, size, own_size):
        """A figure's model; the game needs for it what it needs for the character's own, and more by as much as it grew."""
        path = f'Model/{FIGURE}{who}.{characters.NEW_NAME}.bfres.mc'
        self.out[path] = data
        self.sizes[path] = self.table.get(f'Model/{own}.bfres') * size / own_size * 1.1

    def link(self):
        self.figure('link')
        self.model('link', self.romfs.raw(f'Model/{LINK_MODEL}.bfres.mc'), LINK_MODEL, 1, 1)

    def character(self, who):
        own = '{0}.{0}'.format(characters.MODELS[who])
        theirs = self.romfs.raw(f'Model/{own}.bfres.mc')
        print(who)
        data = characters.make(theirs, self.romfs.raw(f'Model/{LINK_MODEL}.bfres.mc'))
        self.figure(who)
        self.model(who, data, own, characters.unpacked_size(data), characters.unpacked_size(theirs))

    def keep_proportions(self):
        """The player's animations, set so that a model keeps its own bones' lengths (as NPCs have it); Link moves the same
        either way. Without it a character has Link's hip height and eyes inside the head."""
        param = self.read(self.pack(PLAYER), ANIMATION.format(PLAYER))
        for project in param['AnimationResources']:
            if f"Model/{project['ModelProjectName']}.Skeleton.bfres.mc" in self.romfs:   # else it moves materials or a face only
                project.update(IsRetarget=True, RetargetModel='Skeleton')
        return gf.byml_write(param)

    def show_everything(self):
        """The player's equipment settings with the lists of what a hat or a mask hides naming nothing. They name materials of
        Link's (hair, eyes, face), and a character has materials with the same names."""
        param = self.read(self.pack(PLAYER), EQUIPMENT.format(PLAYER))
        for group in param['HiddenMaterialGroupList']:
            group['MaterialNameList'] = [name + '_Link' for name in group.get('MaterialNameList', [])]
        return gf.byml_write(param)

    # ---- horses

    def horse(self, kind):
        name, model = f'{FIGURE}horse{kind}', 'Animal_Horse_A' + kind
        looks, horse = self.pack(LOOKS), self.pack(model)
        members = {path: data for path, data in self.pack(BODY).items() if not path.startswith('Actor/')} | horse
        members.update({path: data for path, data in looks.items() if path.startswith('Component/LODParam/') and path not in members})
        physics = self.read(members, member(self.inherited(members, actor(model), 'PhysicsRef')))
        own = self.read(members, member(physics['ControllerSetPath']))
        controllers = copy.deepcopy(self.body_controllers)
        controllers.update({key: own[key] for key in (*CLOTH, 'ClothReactionDefault') if key in own})   # mane and tail
        controllers.update({key: [] for key in SENSORS + CALM})
        parts = dict.fromkeys(HORSE_WITHOUT, '')
        parts['LODRef'] = self.read(looks, actor(LOOKS))['Components']['LODRef']   # as a figure's: it is not slowed down far away
        parts['PhysicsRef'] = self.body(members, name, controllers)
        self.add(name, model, members, {'$parent': source(actor(model)), 'Category': 'NPC', 'Components': parts})

    def inherited(self, members, path, key):
        while True:
            param = self.read(members, path)
            if key in param.get('Components', {}):
                return param['Components'][key]
            path = member(param['$parent'])

    def with_all(self, members, path):
        """A parameter file and all the ones it names, as far as they are in the pack."""
        found, left = {}, [path]
        while left:
            path = left.pop()
            if path in members and path not in found:
                found[path] = members[path]
                left += [member(text) for text in texts(self.read(members, path))]
        return found

    # ---- the tables

    def rows(self):
        for table, make in (('ActorInfo', self.info_row), ('GameActorInfo', self.game_row)):
            path = self.romfs.newest(f'RSDB/{table}.Product.')
            rows = gf.byml_read(self.romfs.read(path))
            known = {row['__RowId']: row for row in rows}
            new = [make(known, name, kind) | {'__RowId': name} for name, kind in self.actors]
            if any(row['__RowId'] in known for row in new):
                raise ValueError(f'{path} already has co-op actors: is CoopPeer among the --over folders?')
            self.out[path] = gf.byml_write(sorted(rows + new, key=lambda row: row['__RowId']))

    @staticmethod
    def info_row(known, name, kind):
        looks, body = known[LOOKS], known[BODY]
        row = dict(body if kind == 'figure' else known.get(kind, {}))
        for key in ('ActorName',) + (('ASInfoAutoPlayMaterials', 'IsEventHideCharacter', 'ModelVariationFmabName') if kind == 'figure' else ()):
            row.pop(key, None)
        row.update({key: known[PLAYER][key] for key in RADII if key in known[PLAYER]})
        if kind == 'figure':
            row.update({key: looks[key] for key in ('AnimationResources', 'FmdbName', 'ModelAabbMax', 'ModelAabbMin')}, ModelProjectName=name)
        else:
            row['Category'] = 'NPC'
        for key in ('InstanceHeapSize', 'PreActorRenderInfoHeapSize'):   # room for parts the original does not have
            if key in row:
                row[key] = type(row[key])(2 * (max(body[key], looks[key]) if kind == 'figure' else row[key]))
        return row

    @staticmethod
    def game_row(known, name, kind):
        row = {'DefaultAffiliation': known[BODY]['DefaultAffiliation'], 'MaxLife': 100} if kind == 'figure' else dict(known.get(kind, {}))
        return row | {'CreatePriority': 'High', 'IsAreaCullingDisable': True, 'MainRigidBodyLayer': 'NoHit'}

    def size_table(self):
        table = self.table
        for path, data in self.out.items():
            name = path.removesuffix('.zs').removesuffix('.mc')
            if path in self.sizes:
                table.raise_to(name, self.sizes[path] + SPARE)
            elif name.endswith('.pack'):
                table.raise_to(name, 1.5 * len(data) + SPARE)
                for inner, content in gf.sarc_read(data).items():
                    if inner not in table:   # the game sizes a pack's members one by one
                        table.raise_to(inner, 5200 + 4 * len(content) + SPARE)
            elif path.endswith('.byml.zs'):
                table.raise_to(name, table.get(name) + 3 * max(0, len(data) - len(self.romfs.read(path))) + SPARE)
        self.out[self.romfs.newest('System/Resource/ResourceSizeTable.')] = table.write()

    def write(self, folder):
        for path, data in self.out.items():
            if path.endswith('.zs'):
                data = self.romfs.pack(data, path if path in self.romfs.files else f'Pack/Actor/{BODY}.pack.zs')
            (folder / path).parent.mkdir(parents=True, exist_ok=True)
            (folder / path).write_bytes(data)
        print(f'{len(self.actors)} actors, {len(self.out)} files')


def main(args):
    over = []
    while args[:1] == ['--over'] and len(args) > 1:
        over.append(args[1])
        args = args[2:]
    if len(args) != 2:
        sys.exit(__doc__)
    if gf.zstd is None:
        sys.exit('This needs Python 3.14 or newer.')
    build = Builder(gf.RomFS(args[0], over))
    build.link()
    for who in characters.MODELS:
        try:
            build.character(who)
        except (ValueError, LookupError, FileNotFoundError) as problem:   # a mod changed the model: the others still work
            print(f'  left out: {problem!r}')
    for kind in HORSES:
        build.horse(kind)
    build.rows()
    build.size_table()
    build.out['CoopPeer/Player.AnimationParam.bgyml'] = build.keep_proportions()
    build.out['CoopPeer/Player.EquipmentUserParam.bgyml'] = build.show_everything()
    build.write(Path(args[1]) / 'romfs')


if __name__ == '__main__':
    main(sys.argv[1:])
