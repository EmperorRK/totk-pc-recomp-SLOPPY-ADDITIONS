// What the player's devices give the game and the rest of the port: the buttons and sticks of one controller, the mouse
// for the camera, the pointer, gamepads and what they can do. Which file answers is said at each part. Any thread may
// call these unless a part says otherwise.
#pragma once
#include <stdint.h>

#include "motion.h"

struct Cpu;

// ---- the controller (input.c)
//
// Buttons are bits B_* (input_map.h): the console's own numbers, 0 to 15, then the directions of the sticks, 16 to 23,
// set from half way on. Sticks go from -32767 to 32767, x to the right and y up.

// For the game. Nothing while a menu or a text entry of the port is open, and after one closes until all is let go.
void input_poll(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry);
// For the text entry itself (textentry_*.c): never held back.
void input_poll_ui(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry);
uint64_t input_buttons_last(void);      // the buttons of the poll before, from whichever device
void input_block(int open);             // a text entry opens (1) or closes (0)
void input_menu(int open);              // the port's menu does (ui/menu.h). The two do not know of each other
int input_gameplay_active(void);        // the game has keyboard and mouse: window in front, mouse held, no menu
int input_kbm_last(void);               // 1: the player used keyboard or mouse last, 0: the gamepad
void input_record_save(void);           // ends TOTK_INPUT_RECORD's file; again does no harm

// Two pairs of buttons that are the port's own (input_map.c). *held is the caller's to keep between polls. Both return 1
// in the poll in which the pair is complete, and take it out of the buttons.
int input_menu_gate(int *held, int menu_open, uint64_t *buttons, int32_t sticks[4]);   // Minus and Plus: the menu, which leaves nothing while open
int input_overlay_gate(int *held, uint64_t *buttons);                                  // both sticks clicked: the performance overlay

// ---- the mouse for the game's camera (mouse_direct.c)
//
// With mouse_mode = direct the camera takes the mouse's counts as they are, in its own update. The right stick has only
// gamepad and keys then. The ability wheel and the quick strips know sticks only, so there the mouse plays one.
int input_direct_mouse_enabled(void);           // the setting is on and the game's code is patched for it
int input_direct_mouse_active(void);            // the camera has taken counts just now
int input_direct_mouse_selector_active(void);   // the mouse is picking from the wheel or a strip (mouse_stick.c)
// The counts since the last call, a script's too. Without `enabled` only the script's are taken, and dropped. (input.c)
void input_direct_mouse_sample(int enabled, int32_t *dx, int32_t *dy);
// On the wheel the mouse moves a cursor, which stays where it is while the mouse rests. In from -1 to 1 from the middle.
void input_direct_mouse_radial(int32_t dx, int32_t dy, float sensitivity, float cursor[2], int32_t out[2]);
// On a strip it pushes the stick once for each item passed.
typedef struct { float left; int pushes; uint64_t until; } InputMouseRow;   // counts to the next item; the stick now, and how long
void input_direct_mouse_row(int32_t dx, float sensitivity, uint64_t now, InputMouseRow *row, int32_t out[2]);
int input_direct_mouse_shake(void);             // -1 or 1: shaken with an object in Ultrahand's hold, to that side; else 0

// What the camera is doing, as far as its hooks tell
enum {
    INPUT_CAM_UNCLASSIFIED, INPUT_CAM_FREE_ROAM, INPUT_CAM_AIM, INPUT_CAM_SCOPE, INPUT_CAM_LOCK_ON, INPUT_CAM_MENU_WHEEL,
    INPUT_CAM_ABILITY, INPUT_CAM_ULTRAHAND_OBJECT, INPUT_CAM_VEHICLE, INPUT_CAM_DISABLED,
};
int input_camera_context(void);

// ---- the window's side of it (input_win.c, input_sdl.c, input_mouse.c; more in input_wsys.h)
int input_cursor_key(void);             // KEY_* that lets the mouse go and takes it again (cursor_key), 0 for none
int input_cursor_released(void);        // the player let it go
void input_cursor_suspend(int on);      // around a change of the window's size or kind: free, then as before
uint32_t input_key_char(int key);       // what is printed on a punctuation key in the player's layout, 0 for other keys
int input_flight_key(void);             // F8, the flight recorder's, which has no KEY_*

// ---- the game's own screens (menu_cursor.c). Without menu_cursor all are 0 unless it says otherwise
int menu_cursor_pointer(void);          // a menu has the pointer, so the mouse is not held
void menu_cursor_poll(uint64_t *buttons);   // once per controller read: a click becomes A or B
int menu_cursor_menu(void);             // a menu with the game's focus frame is open: not the wheel, a strip or the map
int menu_cursor_map(void);              // the map
int menu_cursor_camera(void);           // the Purah Pad's camera
int menu_cursor_strip(void);            // a quick strip, which has no frame while its button is held
int menu_cursor_shortcut(void);         // the ability wheel or a strip has the frame; -1 when menu_cursor is off
int menu_cursor_dialogue(void);         // a dialogue box, with dialogue_click on
// menu_cursor.c (game thread, 1.4.3): the screen of that layout while it is open, else 0; *cache (0 at first) keeps it
// between calls (coop_menus.c).
uint64_t menu_ui_screen_kept(const char *layout, uint64_t *cache);
// For quicksave.c, on the game's thread, 1.4.3: whether a layout's screen is open; the one with the frame (its layout's
// name, and the node framed), 0 for none; a button of that screen by its part's layout and root pane, 0 for none, and
// whether it can be pressed; the first save in the list of loads; moving the frame to a node, 1 once it is there.
int menu_ui_open(const char *layout);
int menu_ui_screen_open(uint64_t scr, const char *layout);   // that object is still there and open
int menu_ui_focus(char *screen, size_t n, uint64_t *node);
uint64_t menu_ui_button(const char *parts, const char *root, int *usable_out);
uint64_t menu_ui_first_save(void);
int menu_ui_focus_to(uint64_t node);
uint64_t menu_ui_made(const char *layout);     // the first screen with that layout, open or not; it looks at them all
uint64_t menu_ui_screen(const char *layout);   // the open screen's own object (also 1.2.1), 0 none
// For ui_layout.c, one thread at a time. menu_ui_look once before a round of the two below: it notes changed screens.
void menu_ui_look(void);
// The guest address of a layout's pane by name, whether its screen is open or not; 0 when there is none
uint64_t menu_ui_pane(const char *layout, const char *name);
// The same below a pane, down to twelve levels; part: only in the part of that name (NULL: anywhere)
uint64_t menu_ui_pane_below(uint64_t pane, const char *part, const char *name);
// Where a visible pane of an open screen is, in fractions of the picture from the top left: box x0 y0 x1 y1 around what
// it and the panes below it show, unit how far one unit of its x and of its y moves it, origin its own origin. 0: not shown.
int menu_ui_panel_place(const char *layout, const char *name, float box[4], float unit[2], float origin[2]);
// For a hook in a screen's own code (armor_effects.c), scr the screen. Where its layout units are in the picture, in
// fractions from the top left: x * map[0] + map[1], y * map[2] + map[3]. And a pane of its layout by name, 0 none;
// part: only in the part of that name (NULL: anywhere).
int menu_ui_map(uint64_t scr, float map[4]);
uint64_t menu_ui_find(uint64_t scr, const char *part, const char *name);
// Bit i is set when names[i] is open. One screen walk for 1 to 31 layout names.
unsigned menu_ui_open_mask(const char *const *names, unsigned n);
void menu_ui_open_names(char *out, size_t cap);     // the open screens' layout names, each after a space
uint64_t menu_ui_open_screen(const char *layout);   // the first open screen of that layout, 0 when none
// What the game draws over the world now (freecam.c freecam_hide_hud_active): MENU_UI_OVER_* bits, as the last poll saw
// them. menu_ui_over_poll: once per game pad read on the game thread.
enum { MENU_UI_OVER_MENU = 1, MENU_UI_OVER_DIALOGUE = 2 };
int menu_ui_over(void);
void menu_ui_over_poll(void);

// ---- quick save (quicksave.c)
int quicksave_on(void);                             // the setting, and a game version it knows
void quicksave_keys(uint8_t *down, int act);        // takes its two keys out of down; with act they work
void quicksave_request(int load);                   // as the keys do: 0 save, 1 load
void quicksave_request_load_dir(const char *dir);   // load an archived checkpoint folder via the Load menu
int quicksave_busy(void);                           // a load is on its way through the game's menus
int quicksave_poll(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry);   // 1: these are its presses, not the player's

// ---- work that has to be done inside the game's code: once per controller read (ov_input.c), on that thread
void quicksave_guest(struct Cpu *c);
void m1_durability_guest(struct Cpu *c);   // m1_wear.c: the durability numbers' GameData lookup
void map_travel_guest(struct Cpu *c);      // map_travel.c: puts Link on the ground after a map stamp travel
void freecam_warp_guest(struct Cpu *c);    // freecam.c: moves Link to the free camera when a teleport was asked for

// ---- the free camera (freecam.c). freecam_input.c flies it
enum { FREECAM_OFF, FREECAM_MOVE, FREECAM_LOCK };   // locked: it stays where it is and Link moves again
int freecam_available(void);   // game 1.2.1 or 1.4.3 with the freecam patch set on
int freecam_state(void);
unsigned freecam_flight(void);  // counts up each time it goes from off to on; 0 before the first time
void freecam_set_state(int state);
void freecam_switch(void);     // off to move, then move and lock in turns (freecam_cycle: move, lock, off), with a note; logs
int  freecam_leave(void);      // off from move or lock; 0 when it is off already
// One poll's flying: sticks and turns from -1 to 1, triggers from 0. slow: the precision button is held
typedef struct { float lx, ly, rx, ry, lt, rt, roll, fov; int slow; } FreecamPad;
void freecam_pad(const FreecamPad *p);
void freecam_mouse(double right_deg, double down_deg);   // turned by the mouse, on top of the next step
void freecam_speed_click(int faster);                    // twice as fast, or half
typedef struct {
    int state, started, orbit, path_keys, path_playing;
    double pos[3], yaw_deg, pitch_deg, roll_deg, fov_deg, speed;
    float path_t;
} FreecamTelemetry;
void freecam_wheel(int notches);        // mouse wheel zooms live FOV while in FREECAM_MOVE
void freecam_reset_pose(void);          // reset roll/FOV and snap back to game camera on next frame
void freecam_reset_roll(void);          // zero Dutch roll angle
int  freecam_warp_request(void);         // while flying: teleport Link to the camera and switch it off; 1 when asked
void freecam_put_link(struct Cpu *c, const float to[3]);   // bench_flight.c: Link to there now, on the pad-reading thread
int  freecam_warp_undo(void);            // Link back to where he was before the last teleport; 0 when there is none to undo
int  freecam_warp_can_undo(void);        // 1 until the undo is used, Link travels or a place loads
int  freecam_back(void);                 // while flying: the camera back to Link; 0 otherwise
int  freecam_teleport(const double pos[3]);   // an input script's TELEPORT: Link to pos at the next pad read
int  freecam_place(const double eye[3], const double target[3]);   // an input script's CAMERA: the free camera there, on
int  freecam_hide_hud_active(void);     // 1 when game HUD draws after tonemap should be suppressed
void vk_dof_measure_hotkey(void);       // vk_dof.c: lock the DoF focus on the frame's centre (TOTK_DOF_MEASURE_KEY / _PAD)
void vk_itempick_hotkey(void);          // vk_itempick.c: the surface in the middle of the picture to its next gloss (TOTK_GLOSS_PICK_KEY / _PAD)
void vk_wlight_hotkey(void);            // vk_wlight.c: set down or take away a placed light (TOTK_WORLD_LIGHT_KEY / _PAD)
void vk_emitters_hotkey(void);          // vk_emitters.c: set down or take away a particle emitter (TOTK_EMITTER_KEY / _PAD)
void freecam_hud_toggle(void);          // flip the manual HUD hide (TOTK_HUD_TOGGLE_KEY / TOTK_HUD_TOGGLE_PAD)
void freecam_get_telemetry(FreecamTelemetry *out);
// Keyframe spline paths (freecam-paths/*.path, up to 64 keys)
int  freecam_path_add_key(void);
int  freecam_path_del_last(void);
void freecam_path_clear(void);
int  freecam_path_count(void);
void freecam_path_play(int on);
int  freecam_path_playing(void);
int  freecam_path_save(const char *name);
int  freecam_path_load(const char *name);
int  freecam_path_list(char (*names)[64], int cap);
// The path as a sequence (freecam_seq.inc). Keys count from 0; a call with a key the path does not have does nothing.
enum { FREECAM_PATH_KEYS = 64, FREECAM_PATH_FINE = 16, FREECAM_KEY_SECONDS = 120 };
typedef struct {
    int keys, selected, playing, paused;
    int timed;                 // a key has a time or a curve of its own
    double at, seconds;        // where playback is and how long the whole path takes
    struct { double at, seconds; int curve; } key[FREECAM_PATH_KEYS];   // when it is passed; seconds 0 = none of its own
    double root[3], moved[4];  // the root point; the whole path's move (x, y, z) and turn (degrees)
    int root_set;              // 0: the root is the middle of the keys
    unsigned edits;
} FreecamPathInfo;
void freecam_path_info(FreecamPathInfo *out);
void freecam_path_select(int key);
int  freecam_path_play_part(int from, int to);   // to -1: to the end
void freecam_path_pause(int on);
void freecam_path_seek(double second);
void freecam_path_goto(int key);
void freecam_path_set_seconds(int key, double seconds);
void freecam_path_set_curve(int key, int curve);
int  freecam_path_reorder(int key, int by);
int  freecam_path_take_view(int key, int insert);
int  freecam_path_drop(int key);
void freecam_path_move(const double moved[4]);
int  freecam_path_bring(void);
int  freecam_path_set_root(int at);              // 0 the middle of the keys, 1 Link, 2 the camera
void freecam_path_command(const char *line);     // the input script's PATH line
int  freecam_path_line(float (*out)[3], int cap, unsigned *edits);
// Saved views (freecam-views.txt), slots 0..FREECAM_VIEWS-1
enum { FREECAM_VIEWS = 5 };
int  freecam_view_saved(int slot);      // 1 when the slot holds a view
int  freecam_view_save(int slot);       // the flying or locked camera's pose; 0 with the camera off or a failed write
int  freecam_view_go(int slot);         // the camera there, switched on when off; 0 for an empty slot
int  freecam_view_next(void);           // the next saved view; its slot, -1 with none saved
int  freecam_view_save_free(void);      // saves into the first empty slot; the slot, -1 with none empty or a failed write
// Who the camera follows, aims at, orbits and focuses on besides Link, a recorded flight and the readout (freecam_more.inc)
int  freecam_subject_toggle(void);       // while flying: lock on to the character in the middle, or back to Link
int  freecam_subject_locked(void);
void freecam_subject_guest(struct Cpu *c);   // once per game pad read (ov_input.c npad_states)
int  freecam_flight_record(int on);      // 0 when the free camera is off
int  freecam_flight_play(int on);        // 0 when there is no flight
typedef struct { int recording, playing; double at, seconds; } FreecamFlightInfo;   // seconds 0: none recorded
void freecam_flight_info(FreecamFlightInfo *out);
typedef struct {
    FreecamTelemetry tm;
    int has_subject;
    double distance;        // metres to the subject
    char subject[96];       // its name, "" for Link
} FreecamReadout;
void freecam_readout(FreecamReadout *out);   // tm.started 0: the free camera is off
float freecam_link_depth(void);         // metres to Link along the free camera's view; 0 when that cannot be told
// ---- gamepads (gamepad*.c). Several can be there; the port plays with one
int input_pad_layout(void);             // where its A, B, X and Y are: PAD_LAYOUT_*, -1 without a gamepad
enum { PAD_LABEL_NONE, PAD_LABEL_A, PAD_LABEL_B, PAD_LABEL_X, PAD_LABEL_Y, PAD_LABEL_CROSS, PAD_LABEL_CIRCLE,
       PAD_LABEL_SQUARE, PAD_LABEL_TRIANGLE };
int input_pad_label(int pad);           // what is printed on a face button (PAD_SOUTH to PAD_NORTH), NONE when that is not known
// Buttons and left stick after bindings and dead zone, for the port's menu. 0 without a gamepad. (input.c)
int input_pad_read(uint64_t *buttons, int32_t *lx, int32_t *ly);
// How far left and right stick are out, before the dead zone, so that the menu can show where a worn stick rests. (input.c)
int input_pad_stick_percent(double percent[2]);
// The buttons of a hotkey, "guide+south" for example: bit PAD_* for each, bit PAD_GUIDE for Home. 0 for nothing, or when
// a name is wrong, which is logged with the setting's name. (hotkeys.c)
uint32_t input_pad_combo(const char *setting, const char *text);

// Vibration, 1 when a gamepad plays it. The two motors, strong and weak, 0 to 65535, for so many milliseconds
int input_rumble(uint16_t low, uint16_t high, uint32_t ms);
// Nintendo's controllers have the actuators the game was made for. They take its own values, four bytes for each side
// (rumble.c makes them), left first; all silent stops them. After 250 ms without new ones they are silenced, so that a
// frozen game does not buzz on. ready: 1 both sides, 2 a single Joy-Con, which plays one; 0 for other gamepads, for
// Steam's stand-in and after a refusal. Whether rumble_hd wants them is the caller's question.
int input_rumble_hd_ready(void);
int input_rumble_hd(const uint8_t data[8]);

// A PlayStation 5 controller (DualSense). battery: 1 when it is known; percent is -1 when only the state is
enum { PAD_POWER_NONE, PAD_POWER_BATTERY, PAD_POWER_CHARGING, PAD_POWER_CHARGED };
int input_dualsense_connected(void);
int input_dualsense_battery(int *percent, int *power_state);
// The light bar of a PlayStation controller that shows Link's hearts (dualsense_led = hearts)
int input_light_hearts_wanted(void);
void input_light_hearts(int quarters, int most);   // what he has of the most he can have; 0, 0: he is not there

// Motion sensors. What they say goes to motion_global() (motion.h)
int input_motion_enabled(void);                 // TOTK_MOTION. Off: the game sees a controller at rest
void input_motion_start(void);                  // the game wants them; from then on they are read
int input_gyro_calibration_enabled(void);       // TOTK_GYRO_CALIBRATION. Off: nothing is measured or taken off, and what is saved stays
void input_motion_calibrate(void);              // the menu's row: measure the drift of the gamepad at rest
int input_motion_calib_state(char *pad, size_t cap);   // MOTION_CALIB_* for that row, and the gamepad's name or ""
// From SDL's axes and units (m/s2, rad/s) to those of the Switch (G as gravity reads, rad/s)
void input_motion_axes(const float sdl_acc[3], const float sdl_gyro[3], double acc_g[3], double gyro[3]);

// ---- the menu's binding rows (input.c)
struct InputMap;   // input_map.h
void input_map_snapshot(struct InputMap *m);    // the bindings in effect
// What was pressed since the last call, with its KEY_* or PAD_* in *id. Escape is CANCEL. With reset nothing is: what is
// held then counts only after it was up. Keys count while the window is in front.
enum { INPUT_CAPTURE_NONE, INPUT_CAPTURE_KEY, INPUT_CAPTURE_PAD, INPUT_CAPTURE_CANCEL };
int input_capture(int reset, int *id);
