"""The swapchain code of runtime/gfx_present.c (build_swapchain and what it needs) with a pretended graphics driver that
keeps the rules of Vulkan and fails at random (swapchain_test.c says how). Needs the Vulkan headers, but no graphics
card, no driver and no game.

    python tests/swapchain_test.py --cc path/to/clang [--deps build-kit/runtime/deps] [--windows N] [--seed S]
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

from runtime_parts import cut

PARTS = ['static VkSwapchainKHR g_sc;', 'static VkFormat g_sc_fmt;', 'static int g_sc_hdr;', 'static VkExtent2D g_sc_ext;',
         'static uint32_t g_sc_n;', 'static VkImage g_sc_img', 'static VkImageView g_sc_view', 'static VkSemaphore g_render_done',
         'static int g_flip_n;', 'static uint32_t g_flip_idx', 'static int g_flip_gen', 'static volatile int64_t g_shown;',
         'static int g_fg_images', 'static int g_fse_active;', 'static int g_fse_refused;', 'static unsigned g_sc_focus_seq;',
         'static volatile int32_t g_fs_got', 'static uint64_t g_blit_pid', 'static uint64_t g_last_pid;',
         'static const char *g_present_got', 'static VkPresentModeKHR pick_present_mode', 'static void present_mode_created',
         'const char *gfx_window_present_mode', 'int vk_present_is_immediate', 'static void exclusive_lost', 'static void flip_one',
         'uint64_t gfx_presents_shown', 'static void flip_locked', 'static void release_exclusive',
         'static void destroy_swapchain_locked', 'static int setup_swapchain_images', 'static int build_swapchain',
         'static int create_swapchain']


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--cc', default=shutil.which('clang') or r'C:\msys64\ucrt64\bin\clang.exe')
    parser.add_argument('--deps', type=Path, help='a folder with include/vulkan, if the compiler has none')
    parser.add_argument('--windows', type=int, default=3000)
    parser.add_argument('--seed', type=int, default=1)
    args = parser.parse_args()
    test = Path(__file__).with_suffix('.c').read_text(encoding='utf-8')
    code = f'static VkSurfaceKHR g_surface;\n{cut("gfx_present.c", *PARTS)}'
    limits = cut('gfx_present.c', '#define MAX_IMAGES')
    with tempfile.TemporaryDirectory(prefix='totk-swapchain-') as temp:
        source, exe = Path(temp) / 'swapchain.c', Path(temp) / 'swapchain.exe'
        source.write_text(test.replace('\nCODE\n', f'\n{code}\n').replace('\nstatic uint64_t seed;', f'\n{limits}\nstatic uint64_t seed;'),
                          encoding='utf-8')
        subprocess.run([args.cc, '-std=gnu2x', '-O1', '-Wall', '-Wno-unused', '-Wno-pointer-to-int-cast', '-Wno-int-to-pointer-cast',
                        *(['-I', str(args.deps / 'include')] if args.deps else []), str(source), '-o', str(exe)], check=True)
        raise SystemExit(subprocess.run([str(exe), str(args.seed), str(args.windows)], timeout=300).returncode)


if __name__ == '__main__':
    main()
