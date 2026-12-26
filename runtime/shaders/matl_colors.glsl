// The colours of the material view, one line per kind of vk_matlayer.h, linear. Read by the shader that paints them
// (cel_off.glsl) and by the menu's legend (vk_matlayer.c), each with a MATL_COLOR of its own.
// tests/matl_colors_check.py keeps any two of them apart to the eye.
MATL_COLOR(0, 0.02, 0.02, 0.02)     // a gloss of its own, no material: near black
MATL_COLOR(1, 0.08, 0.25, 0.90)     // cloth: blue
MATL_COLOR(2, 0.38, 0.13, 0.02)     // leather: brown
MATL_COLOR(3, 0.95, 0.20, 0.55)     // silk: pink
MATL_COLOR(4, 0.95, 0.65, 0.02)     // metal: yellow
MATL_COLOR(5, 0.08, 0.65, 0.20)     // fur: green
MATL_COLOR(6, 0.95, 0.52, 0.36)     // skin: peach
MATL_COLOR(7, 0.90, 0.06, 0.05)     // thin skin: red
MATL_COLOR(8, 0.12, 0.17, 0.28)     // rubber: slate
MATL_COLOR(9, 0.40, 0.05, 0.90)     // latex: purple
MATL_COLOR(10, 0.03, 0.42, 0.55)    // plastic: petrol
MATL_COLOR(11, 0.45, 0.95, 0.05)    // gem: lime
MATL_COLOR(12, 0.35, 0.85, 1.00)    // glass: ice blue
MATL_COLOR(13, 0.01, 0.20, 0.15)    // scales: dark teal
MATL_COLOR(14, 0.01, 0.03, 0.40)    // wet: navy
MATL_COLOR(15, 0.32, 0.31, 0.30)    // stone: grey
MATL_COLOR(16, 0.50, 0.38, 0.18)    // bone: sand
MATL_COLOR(17, 1.00, 1.00, 1.00)    // emissive: white
