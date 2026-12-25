"""The type of item a texture file name tells (runtime/vk_itemtype_name.c). Compiles the function and asks it for names of
every group, and checks that the marks of vk_itemtype.h fit what material.glsl reads.

    python tests/itemtype_check.py [--cc <clang>]
"""
import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HEADER = (ROOT / 'runtime/vk_itemtype.h').read_text(encoding='utf-8')
GLSL = (ROOT / 'runtime/shaders/material.glsl').read_text(encoding='utf-8')
TYPES = [t.lower() for t in re.findall(r'VK_ITEM_(\w+)', re.search(r'enum \{\s*(VK_ITEM_ARMOR.*?)VK_ITEM_TYPES', HEADER, re.S)[1])]
NAMES = {
    'TexToGo/Armor_001_Head_Alb.txtg': 'armor', 'Weapon_Sword_001_Alb.txtg': 'weapon', 'Quiver_A_Alb': 'weapon',
    'Enemy_Bokoblin_Alb': 'enemy', 'Lizalfos_A_Nrm.txtg': 'enemy', 'Npc_Hateno001_Body_Alb': 'people',
    'UMii_Hylia_BodyC_B_001_Body_Nrm.txtg': 'people', 'ZeldaV3_Head_Alb.4.txtg': 'people', 'Horse_A_Alb': 'people',
    'Item_Material_09_Alb': 'item', 'Rock_HugeMazeWall_A_03_Nrm': 'stone', 'FarTex_CmnTex_Rock_ZoraBed_A_Nrm': 'stone',
    'CmnTex_Builparts_HyruleCastle_GateBridge_Floor_A_Alb': 'stone', 'CmnTex_Wall_HatenoHouse_S_Nrm': 'stone',
    'DgnObj_Small_BoxPartsFloor_B_Nrm': 'stone', 'DgnObj_Small_BoardIron_A_04_Nrm': 'metal', 'BoxWood_A_Alb': 'wood',
    'Etc_BaseCampWallWood_A_Alb': 'wood', 'Metal_Gold_A_Alb': 'metal', 'Cloth_AdBalloon_C_Alb': 'cloth',
    'FldObj_FlagLargeCloth_B_Alb': 'cloth', 'Obj_Plant_Agave_A_01_Alb': 'plant', 'Tree5_Leaf_Alb': 'plant',
    'TreeCherry_A_Alb': 'plant', 'DgnObj_Small_Motor_A_Emm': 'object', 'Sand_A_Alb': 'terrain',
    # no type: baked light, glass and liquids, effects, names that are only a number, and words that merely start alike
    'RBake_Model_DgnObj_BoxWood_A_01_d0_t0': None, 'Glass_TempleOfTime_Window_A_Alb': None, 'FldObj_IceWall_A_Brk_Nrm': None,
    'CmnTex_0024e9465041a05feda42fd343cc2754': None, 'Sludge_VillageZora_C_Alb': None, 'Sandworks': None, 'Cloud_00': None,
}


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', default='clang')
    cc = ap.parse_args().cc
    first, count = (int(re.search(rf'{n} = (\d+)', HEADER)[1]) for n in ('VK_ITEM_MARK', 'VK_ITEM_MARKS'))
    bad = [] if first + count == 256 and f'return mark >= {first};' in GLSL and f'mark - {first} : 0, 3)' in GLSL else ['marks']
    with tempfile.TemporaryDirectory() as tmp:
        src, exe = Path(tmp) / 'm.c', Path(tmp) / 'm.exe'
        # vk_itemtype.h names two Vulkan handles; the names need no Vulkan
        (Path(tmp) / 'vulkan').mkdir()
        (Path(tmp) / 'vulkan/vulkan.h').write_text('typedef struct VkImageView_T *VkImageView; typedef struct VkImage_T *VkImage;\n')
        src.write_text('#include <stdio.h>\n#include <string.h>\n#include "vk_itemtype.h"\nint main(void) { char b[512]; while (fgets(b, 512, stdin)) '
                       '{ b[strcspn(b, "\\r\\n")] = 0; printf("%d\\n", vk_itemtype_of_name(b)); } }\n')
        subprocess.run([cc, '-I', tmp, '-I', str(ROOT / 'runtime'), str(src), str(ROOT / 'runtime/vk_itemtype_name.c'), '-o', str(exe)],
                       check=True)
        out = subprocess.run([str(exe)], input='\n'.join(NAMES) + '\n', capture_output=True, text=True, check=True).stdout.split()
    for (name, want), got in zip(NAMES.items(), map(int, out), strict=True):
        is_ = TYPES[got] if got < len(TYPES) else None
        if is_ != want:
            bad.append(f'{name}: {is_}, not {want}')
    print('\n'.join(bad) or f'{len(NAMES)} names, all right')
    return bool(bad)


if __name__ == '__main__':
    sys.exit(main())
