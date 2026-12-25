// Host input sampling (runtime/input.c, with input_win.c or input_sdl.c): SDL3 gamepad and the keyboard as one Switch npad.
#pragma once
#include <stdint.h>

// Bits of libnx HidNpadButton (A=0 B=1 X=2 Y=3 StickL=4 StickR=5 L=6 R=7 ZL=8 ZR=9 Plus=10 Minus=11 Left=12 Up=13 Right=14
// Down=15) and the stick directions (StickLLeft..Down 16-19, StickRLeft..Down 20-23, derived from the sticks).
// Sticks are -32767..32767, up is +y. TOTK_INPUT=none reports no input. Callable from any thread.
void input_poll(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry);
// 1 when keyboard and mouse are the device the player used last, 0 when the gamepad is: what is shown for pointing
// (menu_cursor.c shows the pointer in the game's menus only for the keyboard and mouse)
int input_kbm_last(void);
// Finalize held recording segments and close the file before normal shutdown; safe to call more than once.
void input_record_save(void);
// Direct mouse input is consumed by the game's camera-input update, after its stick response. While that update
// accepts camera input, the HID right stick contains only the controller and keyboard. Selectors route mouse input
// separately: a persistent radial cursor for the ability wheel, discrete steps for horizontal quick lists.
int input_direct_mouse_active(void);
int input_direct_mouse_enabled(void);
// A radial selector uses a persistent virtual cursor while its opening button is held.
void input_direct_mouse_radial(int32_t dx, int32_t dy, float sensitivity, float cursor[2], int32_t out[2]);
// Horizontal quick selectors receive short, separated steps instead of a latched radial-cursor direction.
typedef struct { float distance; uint64_t pulse_until, neutral_until; int direction; } InputMouseRow;
void input_direct_mouse_row(int32_t dx, float sensitivity, uint64_t now, InputMouseRow *row, int32_t out[2]);
int input_direct_mouse_selector_active(void);
// Consume direct mouse counts, including one-shot MOUSE events from an input script. enabled=0 discards scripted
// counts while leaving the real mouse for menu input. Live counts require cursor capture and foreground focus.
void input_direct_mouse_sample(int enabled, int32_t *dx, int32_t *dy);
// The buttons (B_* bits) of the last poll, keys and gamepad merged; any thread (mouse_direct.c: ZR for the bow's scale)
uint64_t input_buttons_last(void);
// mouse_direct.c: the right stick's side a mouse shake gives while Ultrahand holds an object (-1 / +1), 0 while the
// mouse does not shake; input.c puts it on the stick
int input_direct_mouse_shake(void);
enum {
    INPUT_CAM_UNCLASSIFIED = 0,
    INPUT_CAM_FREE_ROAM,
    INPUT_CAM_AIM,
    INPUT_CAM_SCOPE,
    INPUT_CAM_LOCK_ON,
    INPUT_CAM_MENU_WHEEL,
    INPUT_CAM_ABILITY,
    INPUT_CAM_ULTRAHAND_OBJECT,
    INPUT_CAM_VEHICLE,
    INPUT_CAM_DISABLED,
};
int input_camera_context(void);
int input_gameplay_active(void);
// menu_cursor.c: the L ability wheel or a D-pad strip has the focus: 1 / 0, -1 with the menu cursor off (not read)
int menu_cursor_shortcut(void);
// menu_cursor.c: the pointer in the game's menus (1.4.3). poll: once per pad read, adds a click's A or B; pointer: a
// menu has the pointer, so the mouse camera's capture is released
void menu_cursor_poll(uint64_t *buttons);
int menu_cursor_pointer(void);
int menu_cursor_map(void);   // the Purah Pad's map is open: the mouse's stick is the left one (its cursor)
// a dialogue box is on screen and TOTK_DIALOGUE_CLICK is on: left click is B, right click A (input.c poll_merged)
int menu_cursor_dialogue(void);
// A menu screen (not the ability wheel, a D-pad strip or the map) has the game's focus box, whichever device was used
// last: input.c turns the scroll wheel into steps of its focus. 0 with the menu cursor off.
int menu_cursor_menu(void);
// A D-pad strip's screen (ShortCut_00) is open; it has no focus box while held. 0 with the menu cursor off.
int menu_cursor_strip(void);
// The Purah Pad's camera is open: its frame and pointer without the map the Scope has. 0 with the menu cursor off.
int menu_cursor_camera(void);
// menu_cursor.c (game thread, 1.4.3): the screen of that layout while it is open, else 0; *cache (0 at first) keeps it
// between calls (coop_menus.c).
uint64_t menu_ui_screen_kept(const char *layout, uint64_t *cache);
// menu_cursor.c, the game's menus by name for quicksave.c (game thread, 1.4.3): a screen of that layout is open; the
// screen with the focus box (its layout name) and the focused node, 0 with none; the focused screen's shown button of
// parts layout parts with root pane root (usable_out: it can be pressed), 0 none; the load list's first entry with a
// save; the focus to node (1 once it is there)
int menu_ui_open(const char *layout);
uint64_t menu_ui_screen(const char *layout);   // the open screen's own object (also 1.2.1), 0 none
// For ui_layout.c, one thread at a time. menu_ui_look once before a round of the two below: it notes changed screens.
void menu_ui_look(void);
// The guest address of a layout's pane by name, whether its screen is open or not; 0 when there is none
uint64_t menu_ui_pane(const char *layout, const char *name);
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
int menu_ui_focus(char *screen, size_t n, uint64_t *node);
uint64_t menu_ui_button(const char *parts, const char *root, int *usable_out);
uint64_t menu_ui_first_save(void);
int menu_ui_focus_to(uint64_t node);
// quicksave.c (TOTK_QUICKSAVE): keys: the keys held now, its two keys (TOTK_QUICKSAVE_KEY, TOTK_QUICKLOAD_KEY) start
// it when pressed and act is set, and are cleared from down either way; request: save (0) or load (1), as the keys
// and the script lines QUICKSAVE / QUICKLOAD do; guest: once per game pad read on the game thread, where quick save
// calls into the game; poll: once per game pad read, 1 while quick load drives the game's load menu with its own
// presses in place of the input; busy: quick load runs
struct Cpu;
int quicksave_on(void);   // TOTK_QUICKSAVE is on and the game is 1.4.3
void quicksave_keys(uint8_t *down, int act);
void quicksave_request(int load);
void quicksave_guest(struct Cpu *c);
void m1_durability_guest(struct Cpu *c);   // m1_wear.c: the durability numbers' GameData lookup
void map_travel_guest(struct Cpu *c);      // map_travel.c: puts Link on the ground after a map stamp travel
void freecam_warp_guest(struct Cpu *c);    // freecam.c: moves Link to the free camera when a teleport was asked for
int quicksave_poll(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry);
int quicksave_busy(void);
// The same for host UI (the text entry): never blocked. input_block(1) while a text entry is open: input_poll then
// reports nothing; input_block(0) when it closes: nothing until all buttons and stick directions are released.
void input_poll_ui(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry);
void input_block(int on);
// The in-game menu (ui/menu.h): input_menu(1) when it opens (input_poll reports nothing, the cursor is released), (0) when
// it closes (nothing until every button and stick direction is released). Independent of input_block.
void input_menu(int open);
// The gamepad alone, for the menu: Switch button bits and the left stick (up +y). 0 without a connected gamepad.
// Minus+Plus combo and the neutral pad while the menu is open (input_map.c, window-system free): *held is the caller's memory
// of the combo, sticks are lx, ly, rx, ry. Returns 1 in the poll where the combo goes down (toggle the menu once).
int input_menu_gate(int *held, int menu_open, uint64_t *buttons, int32_t sticks[4]);
int input_overlay_gate(int *held, uint64_t *buttons);   // L3+R3: 1 in the poll both go down
// A gamepad combo setting: buttons by position joined with '+' (guide+south: Home and the bottom face button, the
// pad: names of the bind_ lines plus guide or home). Bit p is PAD_* p, bit PAD_COUNT the Home button; 0 for an empty
// value or one with a name that is no button, which logs a line naming env.
uint32_t input_pad_combo(const char *env, const char *s);
int input_pad_read(uint64_t *buttons, int32_t *lx, int32_t *ly);
// The gamepad layout in effect (PAD_LAYOUT_*, input_map.h; TOTK_PAD_LAYOUT, live); -1 without a gamepad. Any thread.
int input_pad_layout(void);

// Free camera (freecam.c, UltraCam-style suite). input.c steps it with TOTK_FREECAM_PAD / TOTK_FREECAM_KEY and,
// while it moves, hands it sticks, triggers, D-pad/Q-E roll, D-pad/wheel FOV, L/R speed clicks, and mouse motion.
typedef struct { float lx, ly, rx, ry, lt, rt, roll, fov; int slow; } FreecamPad;   // slow: the precision button is held
enum { FREECAM_OFF, FREECAM_MOVE, FREECAM_LOCK };
typedef struct {
    int state, started, orbit, path_keys, path_playing;
    double pos[3], yaw_deg, pitch_deg, roll_deg, fov_deg, speed;
    float path_t;
} FreecamTelemetry;
int freecam_available(void);   // game 1.2.1 or 1.4.3 with the freecam patch set on
int freecam_state(void);       // FREECAM_*
unsigned freecam_flight(void); // counts up each time it goes from off to on; 0 before the first time
void freecam_switch(void);     // off to move, then move and lock in turns (freecam_cycle: move, lock, off), with a note; logs
int  freecam_leave(void);      // off from move or lock; 0 when it is off already
void freecam_set_state(int state);
void freecam_pad(const FreecamPad *p);
void freecam_speed_click(int faster);   // R (1) doubles the speed, L (0) halves it
void freecam_mouse(double right_deg, double down_deg);   // a turn from the mouse, added at the next step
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
void vk_itempick_hotkey(void);          // vk_itempick.c: the surface in the middle of the picture to its next gloss (TOTK_GLOSS_PICK_KEY / _PAD)
void vk_dof_measure_hotkey(void);       // vk_dof.c: lock the DoF focus on the frame's centre (TOTK_DOF_MEASURE_KEY / _PAD)
void vk_wlight_hotkey(void);            // vk_wlight.c: set down or take away a placed light (TOTK_WORLD_LIGHT_KEY / _PAD)
void vk_emitters_hotkey(void);          // vk_emitters.c: set down or take away a particle emitter (TOTK_EMITTER_KEY / _PAD)
void freecam_hud_toggle(void);          // flip the manual HUD hide (TOTK_HUD_TOGGLE_KEY / TOTK_HUD_TOGGLE_PAD)
int  freecam_hud_hidden(void);          // the manual HUD hide's state (the menu's status row)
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
struct Cpu;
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
// How far the open gamepad's left (pct[0]) and right (pct[1]) sticks are from the centre now, in percent of full
// deflection, before the dead zone: the menu shows it on the dead zone rows, so a drifting stick's resting value can be
// read off. 0 (and both 0) without a connected gamepad. Any thread.
int input_pad_stick_percent(double pct[2]);
// The label on a face button of the open gamepad (input_map.h PAD_SOUTH..PAD_NORTH, as SDL reports it); PAD_LABEL_NONE for another
// button, an unknown label or no gamepad. Any thread.
enum { PAD_LABEL_NONE, PAD_LABEL_A, PAD_LABEL_B, PAD_LABEL_X, PAD_LABEL_Y, PAD_LABEL_CROSS, PAD_LABEL_CIRCLE,
       PAD_LABEL_SQUARE, PAD_LABEL_TRIANGLE };
int input_pad_label(int pad);
// The menu's remapping rows (Controls tab). input_map_snapshot copies the tables in effect (after any changed TOTK_BIND_* line).
// input_capture polls the keys, the mouse buttons and the gamepad for a press: reset 1 takes what is held now as the
// start (a held key counts once released and pressed again) and returns NONE; then it returns KEY or PAD with *id the
// key or pad id (input_map.h) pressed since the last call, or CANCEL for Esc. Keys count only while the game window is in front.
enum { INPUT_CAPTURE_NONE, INPUT_CAPTURE_KEY, INPUT_CAPTURE_PAD, INPUT_CAPTURE_CANCEL };
struct InputMap;   // input_map.h (not included here: swkbd_win.c has button names of its own)
void input_map_snapshot(struct InputMap *m);
int input_capture(int reset, int *id);
// The character on a punctuation key (KEY_MINUS..KEY_GRAVE) in the keyboard layout in use, 0 for another key.
uint32_t input_key_char(int key);
// F8, the flight recorder's key (no KEY_ id), held while the game window is in front.
int input_flight_key(void);

// Mouse camera and cursor (input_win.c, Win32 window thread). The window procedure calls input_window_msg first for raw
// mouse input, cursor hiding and confinement; it returns 1 with *res set when the message is handled. input_cursor_suspend(1)
// releases the cursor around an F11 window change, (0) captures it again once the client area has its new size.
void input_cursor_suspend(int on);
int input_cursor_released(void);   // Esc or a non-client activation released the cursor (probe)
int input_cursor_key(void);        // TOTK_CURSOR_KEY as a KEY_* (0 none): frees the cursor and captures it again

// Rumble: SDL_RumbleGamepad on the open gamepad, low (heavy, left) and high (light, right) motor 0..65535 for ms
// milliseconds. 1 if a gamepad with rumble took it. Callable from any thread.
int input_rumble(uint16_t low, uint16_t high, uint32_t ms);
// Motor value for a normalised amplitude: pow(a, curve) * strength, saturated to 0..65535. Pure.
uint16_t rumble_motor(float a, float curve, float strength);
// TOTK_RUMBLE_TRIGGERS=1: input_rumble also drives the impulse triggers (Xbox) with the high motor's value.
int input_rumble_triggers_enabled(void);
// HD rumble for Nintendo controllers (Switch Pro Controller, a single Joy-Con), which have the same linear actuators the
// game drives on the Switch. input_rumble_hd_ready: nonzero while the open gamepad takes the game's own rumble values (a
// Switch controller with rumble, not Steam's virtual pad, that has not refused one): 1 a Pro Controller, 2 a single
// Joy-Con, which plays one actuator; TOTK_RUMBLE_HD is the caller's to check. input_rumble_hd sends both actuators'
// four bytes (left first, rumble_hd_encode); an all-silent pair stops them. Without an HD send for 250 ms the gamepad
// thread silences them, so a frozen game does not leave the controller buzzing. Callable from any thread.
int input_rumble_hd_ready(void);
int input_rumble_hd(const uint8_t data[8]);
// The Switch HD rumble encoding of one actuator: two bands, amplitude 0..1 and frequency in Hz (the game's
// VibrationValue), into the four bytes of a rumble output report. Amplitudes above 1 are cut to 1 (the actuators' safe
// limit). Pure.
void rumble_hd_encode(float amp_low, float freq_low, float amp_high, float freq_high, uint8_t out[4]);

// DualSense (PS5) status: 1 while a DualSense controller is open and connected (0 for Xbox, Switch or no pad).
// input_dualsense_battery fills *percent (0..100, or -1 if unknown) and *power_state (PAD_POWER_*) from
// SDL_GetGamepadPowerInfo polled on the gamepad thread; returns 1 when a DualSense power state is known. Any thread.
enum { PAD_POWER_NONE = 0, PAD_POWER_BATTERY, PAD_POWER_CHARGING, PAD_POWER_CHARGED };
int input_dualsense_connected(void);
int input_dualsense_battery(int *percent, int *power_state);

// Motion (TOTK_MOTION=0 turns it off, live). input_motion_start starts the sensor thread once: every 4 ms it reads the
// gamepad's gyro and accelerometer (when it has them) and feeds motion_global(). Callable from any thread.
void input_motion_start(void);
// TOTK_MOTION is not "0" (a live setting: read again when cfg_version changes). Off: the sensor reads at rest.
int input_motion_enabled(void);
// The Controls tab's Calibrate gyro row: start a bias measurement on the open gamepad (starts the sensor thread when
// the game has not yet). Callable from any thread.
void input_motion_calibrate(void);
// What the Calibrate gyro row shows (MOTION_CALIB_*): NONE no bias for this controller, COLLECTING, DONE a bias in
// effect (measured in this run or loaded from totk.ini), FAILED the last attempt got no samples and no bias is in
// effect, MOVED the last attempt was rejected because the controller moved. pad receives the name of the controller the
// bias belongs to (empty when none), copied so the caller does not read a buffer another thread may be rewriting.
enum { MOTION_CALIB_NONE, MOTION_CALIB_COLLECTING, MOTION_CALIB_DONE, MOTION_CALIB_FAILED, MOTION_CALIB_MOVED };
int input_motion_calib_state(char *pad, size_t cap);
// The bias's own switch (gyro_calibration, live). Off: no collection, the fusion takes the raw gyro, and the row's
// state reads as before any calibration while the saved keys stay in totk.ini.
int input_gyro_calibration_enabled(void);
// The fusion's own read of the same switch (motion_fusion.c); input.c reaches it for the row's state.
int motion_calibration_enabled(void);
// The drift tracker's switch (gyro_auto_bias, live): the drift left after calibration, learned while the controller
// lies still, is subtracted too.
int motion_auto_bias_enabled(void);
// The roll-free switch (gyro_roll_free, live): the fusion takes each sample as the same motion of a controller that
// is not rolled, so tilting a rolled handheld up or down aims up or down only (motion_fusion.c roll_free).
int motion_roll_free_enabled(void);
// SDL sensor values (accelerometer m/s^2, gyro rad/s, SDL gamepad axes) to the Switch controller frame motion_feed
// takes (acceleration in G as gravity reads, rotation rad/s). The mapping is documented in input_win.c.
void input_motion_axes(const float sdl_acc[3], const float sdl_gyro[3], double acc_g[3], double gyro[3]);

// motion_fusion.c: nn::hid::SixAxisSensorState and the sensor fusion that produces it.
typedef struct {
    int64_t delta_ns, sampling;
    float acc[3], gyro[3], angle[3], dir[9];   // G, revolutions/s, revolutions, controller axes in the reference frame
    uint32_t attributes, reserved;             // bit 0 connected
} MotionState;
_Static_assert(sizeof(MotionState) == 0x60, "SixAxisSensorState ABI");
typedef struct MotionFusion MotionFusion;
MotionFusion *motion_new(void);
MotionFusion *motion_global(void);   // the gamepad's, fed by input_win.c
void motion_feed(MotionFusion *m, const double acc_g[3], const double gyro_rad_s[3], uint64_t now_ns);
int motion_read(MotionFusion *m, MotionState *out, int max, uint64_t now_ns);   // newest first; 0 = none in 200 ms
void motion_restart(MotionFusion *m);   // angle and direction start over at the next sample
// Start a bias measurement at now_ns: samples while the controller rests, then the bias or a rejection (MOTION_CALIB_*).
// pad is the controller's identity, written to totk.ini with the bias.
void motion_calibrate_start(MotionFusion *m, const char *pad, uint64_t now_ns);
int motion_calib_poll(MotionFusion *m, uint64_t now_ns);   // MOTION_CALIB_*; ends an attempt whose samples stopped
void motion_bias_load(MotionFusion *m);    // take the bias from totk.ini (TOTK_GYRO_BIAS_*)
void motion_bias_reset(MotionFusion *m);   // no bias and no attempt (another controller)
