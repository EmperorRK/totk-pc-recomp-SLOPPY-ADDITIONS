# Settings gallery

**Playing an older version?** Its own gallery is at its release tag, such as [1.8.0](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/blob/v1.8.0/docs/settings-gallery.md).

The pictures show **1.9.0** on Windows with game **1.2.1** and ZGW, over black. In play the game stays in view beside the menu.

Press **F1** to open settings. Change tab with **Q / E** or **LB / RB** and page with **PgUp / PgDn** or **LT / RT**. Select any
picture to open it at full resolution. Hardware and installed files can change which rows appear.

[Feature table](../README.md#features-at-a-glance) · [How the menu works](menu.md) · [Every setting and default](settings-menu.md) · [Controls](controls.md)

**[Start](#start)**

**[Graphics](#graphics)** · [Screen](#screen) · [Frame rate](#frame-rate) · [Image quality](#image-quality) · [Cel shading](#cel-shading) · [Lighting](#lighting) · [Placed lights](#placed-lights) · [Ray tracing](#ray-tracing) · [Sky and weather](#sky-and-weather) · [Particles](#particles) · [Effects](#effects) · [Color](#color) · [Look presets](#look-presets) · [Shader manager](#shader-manager)

**[Game](#game)** · [Quality of life](#quality-of-life) · [Teleport](#teleport) · [Gear](#gear) · [Inventory](#inventory) · [HUD](#hud) · [Saves](#saves) · [Cheats](#cheats) · [Amiibo](#amiibo) · [Autobuild](#autobuild) · [Actors](#actors)

**[Controls](#controls)** · [Controller](#controller) · [Motion and rumble](#motion-and-rumble) · [Mouse](#mouse) · [Wheels and map](#wheels-and-map) · [Keybinds](#keybinds)

**[Camera](#camera)** · [Game camera](#game-camera) · [Free camera](#free-camera) · [Camera paths](#camera-paths) · [Photos](#photos) · [Poses](#poses)

**[Mods](#mods)** · [Installed mods](#installed-mods) · [Texture packs](#texture-packs)

**[Companion](#companion)** · [Companion app](#companion-app) · [Live map](#live-map)

**[System](#system)** · [Sound](#sound) · [Language](#language) · [Menu look](#menu-look) · [General](#general) · [Problem reports](#problem-reports) · [Advanced](#advanced)

## Find a setting

[![Search results for fps in the settings menu](images/focus/find-setting.png)](images/focus/find-setting.png)

Press **Ctrl+F** and type `fps`. The results are the settings themselves, so you can change one right there. A shortcut or a phrase
like `photo mode` works too. **Enter** goes to the first result and **Esc** clears the field.

## Start

[![Start page](images/tabs/start.png)](images/tabs/start.png)

**Recommended for this PC** applies the tested resolution, upscaler, shadow and frame-rate preset for this computer. Below it are
the settings people change most, and **Changed by you** lists every setting away from its default. [Rows and defaults](settings-menu/start.md)

## Graphics

### Screen

[![Screen page](images/tabs/screen.png)](images/tabs/screen.png)

Window mode, V-Sync, graphics card, **Game resolution** (type a size such as `2560x1440`, from 1280×720 to 7680×4320), picture
shape and HDR output. [Rows and defaults](settings-menu/graphics.md#screen)

#### Window mode

[![Window mode](images/focus/window-mode.png)](images/focus/window-mode.png)

**Windowed** uses the window size below it. **Borderless fullscreen** fills the screen and switches to other windows
quickly. **Exclusive fullscreen** takes over the screen while the game is in front, which can help if borderless
stutters; where the driver refuses, the window stays borderless. **F11** switches between the window and fullscreen.

### Frame rate

[![Frame rate page](images/tabs/frame-rate.png)](images/tabs/frame-rate.png)

The frame rate limit, frame generation, frame queue and Low Latency, limits for menus, cutscenes and the background, the on-screen
counter and the benchmark. [Rows and defaults](settings-menu/graphics.md#frame-rate)

### Image quality

[![Image quality page](images/tabs/image-quality.png)](images/tabs/image-quality.png)

The 3D scene upscaler and render scale, SMAA, MSAA, sharpening, texture filtering and distances. The description shows what
higher MSAA levels cost. [Rows and defaults](settings-menu/graphics.md#image-quality)

#### Type an exact render scale

[![Type an exact render scale](images/focus/scale.png)](images/focus/scale.png)

Select **Exact 3D render scale**, type a percentage from 25 to 400 and press Enter. Restart to apply it. This changes scene detail independently of the interface.

#### Draw distance

[![Draw distance set to Balanced on the Image quality page](images/focus/draw-distance.png)](images/focus/draw-distance.png)

**Draw distance** keeps rocks, trees, ruins and other scenery drawn further out: **Subtle** 1.20×, **Balanced** 1.35×
or **Extended** 1.50×, with a wider middle level of detail. It adds 32 or 64 MiB to the actor heaps, counted in the
same memory budget as the shadow map, grass range and texture heap. Off by default; restart to apply.

### Cel shading

[![Cel shading page](images/tabs/cel-shading.png)](images/tabs/cel-shading.png)

Turn the game's cel shading off and tune how skin, hair, cloth, leather, metal, satin and fur take light. [Rows and defaults](settings-menu/graphics.md#cel-shading)

### Lighting

[![Lighting page](images/tabs/lighting.png)](images/tabs/lighting.png)

Shadows, ambient occlusion, bounce light, reflections and Radiant armor. [Rows and defaults](settings-menu/graphics.md#lighting)

### Placed lights

[![Placed lights page](images/tabs/placed-lights.png)](images/tabs/placed-lights.png)

[![The color field and the settings of a selected spotlight](images/focus/placed-lights.png)](images/focus/placed-lights.png)

Lamps and spotlights you set down in the world. [Rows and defaults](settings-menu/graphics.md#placed-lights)

1. Press **F3** to place a light above Link. For a floating light, fly the free camera to the spot and press **F3**.
   The row **Place a light here** does the same.
2. Open **F1 → Graphics → Placed lights**. The new light is selected: change its colour, brightness, reach and shape and
   watch it change. **Light to change** selects another one, which blinks.
3. For a spotlight, set **Light shape** to **Spotlight** and use **Point where the camera looks**, **Point at the
   character** or **Follow the character**. With the free camera, look at what you want lit before you press **F3**.

Up to 32 lights survive restarts; one more replaces the oldest. Switch **Placed lights** off to hide them temporarily
or choose **Remove all placed lights** to clear them. [Change the shortcut](#place-light-shortcut)

### Ray tracing

[![Ray tracing page](images/tabs/ray-tracing.png)](images/tabs/ray-tracing.png)

The level sets everything below it. The page appears only on graphics cards that support ray queries. [Rows and defaults](settings-menu/graphics.md#ray-tracing)

#### Hardware ray tracing

[![Lighting with experimental hardware ray tracing set to High](images/focus/ray-tracing.png)](images/focus/ray-tracing.png)

**Hardware ray tracing (experimental)** is off by default. Select a level and restart once to enable it. After that you can change levels while playing.

| Level | What to look for |
|---|---|
| **Low** | Sun shadows meet objects more closely. Walls and characters cast shadows from placed lights that have shadows enabled. |
| **Medium** | Adds ambient occlusion around nearby surfaces. Areas sheltered from the sky, such as under roof eaves, receive less sky light. |
| **High** | Adds bounce light. A sunlit floor can brighten a nearby wall and tint it with the floor’s colour. |

Use the rows below the level to fine-tune the effects. If the combination no longer matches a preset,
the level reads **Custom**. [Every row](settings-menu/graphics.md#ray-tracing) · [GPU costs and limitations](graphics-suite.md#hardware-ray-tracing-experimental)

### Sky and weather

[![Sky and weather page](images/tabs/sky-and-weather.png)](images/tabs/sky-and-weather.png)

Daylight and night light, sun rays and light beams, wet ground and puddles, water, fog, sky and environment color, and clouds.
**Fog** changes the view at once: lower it to 0% to clear the haze or raise it for thicker fog. [Rows and defaults](settings-menu/graphics.md#sky-and-weather) · [Wet surfaces](graphics-suite.md#wet-surfaces) · [Realistic water](graphics-suite.md#realistic-water)

#### Clouds

[![Cloud speed and cloud layer settings](images/focus/clouds.png)](images/focus/clouds.png)

Change cloud cover, opacity, size or speed, then restart. Set **Cloud speed** to 0% to stop the clouds,
or enable **Higher clouds** to move the layer higher.

### Particles

[![Particles page](images/tabs/particles.png)](images/tabs/particles.png)

Fireflies, butterflies, falling leaves, embers and snowflakes in the air, drops on the lens in the rain, and particles you place
yourself. All off by default. [Rows and defaults](settings-menu/graphics.md#particles)

### Effects

[![Effects page](images/tabs/effects.png)](images/tabs/effects.png)

Bloom, lens flare, motion blur, vignette, film grain, chromatic aberration, watercolor, distance fog and adaptive exposure. Turn
the camera with **Motion blur** at 50% to soften the scenery while characters stay sharp. [Rows and defaults](settings-menu/graphics.md#effects)

### Color

[![Color page](images/tabs/color.png)](images/tabs/color.png)

Grade the picture with the sliders or a `.cube` LUT, and hold **Compare with the game's colors** against your own. SDR and HDR keep
separate values. [Rows and defaults](settings-menu/graphics.md#color)

#### Change one colour at a time

[![Colour ranges with Green hue moved](images/focus/colour-ranges.png)](images/focus/colour-ranges.png)

Under **Colour ranges** in SDR, turn the hue of red, yellow, green, cyan, blue or magenta and set how strong it is; the
other colours stay as they are. Most of Hyrule's grass lies between yellow and green, so move both.

#### Split toning

[![Split toning with the shadows at 25%](images/focus/split-toning.png)](images/focus/split-toning.png)

Give the shadows and the highlights a colour of their own. Start with a low strength, such as 25%. With **Monochrome**
on, this tones a black-and-white picture.

#### Save a colour preset

[![Save a colour preset](images/focus/preset.png)](images/focus/preset.png)

Choose **Save user preset** to store both SDR and HDR settings under the next available name. Load a saved profile to reuse it.

### Look presets

[![Look presets page](images/tabs/look-presets.png)](images/tabs/look-presets.png)

Save your picture settings under a name, share the small text file and load one somebody shared. Turn on **Switch presets
by themselves** to use one preset by day, one by night and others in the sky, the Depths, caves and shrines. Your own
settings come back when you turn it off. [Rows and defaults](settings-menu/graphics.md#look-presets)

### Shader manager

[![Shader manager page](images/tabs/shader-manager.png)](images/tabs/shader-manager.png)

Take grass, water, clouds, gloom, bloom and other groups of the game's own shaders out of the picture to compare or for a
photo. Nothing here is saved: everything is on again at the next start.
[Rows and defaults](settings-menu/graphics.md#shader-manager)

## Game

### Quality of life

[![Quality of life page](images/tabs/quality-of-life.png)](images/tabs/quality-of-life.png)

Descend and the higher Ultrahand limit start on. Everything else starts off, among it **Free Autobuild**, a **Bigger dream home**
and ZGW's chests on the map. [Rows and defaults](settings-menu/game.md#quality-of-life)

#### Quick fast travel

[![Quick fast travel turned on under Exploration](images/focus/quick-travel.png)](images/focus/quick-travel.png)

Link leaves and arrives in about a second each instead of about five. The loading in between stays the same. Restart to
apply it.

#### Travel to a map stamp

**Travel to map stamps** is available on game 1.2.1. Turn it on, then hold the left stick
click or **Left Ctrl** and press **A** on a map stamp or pin. Press **A** alone to open the stamp menu.

#### Faster quick menus

[![Faster quick menus](images/focus/fast-quick-menu.png)](images/focus/fast-quick-menu.png)

Turn on **Faster quick menus** and restart. The d-pad menus for weapons, bows, shields and materials open without
their opening animation, and they and the ability wheel close as soon as you let go of the d-pad.

#### Descend conflicts

If **Descend** is greyed out, select it to see which mod takes priority. For example, Ultimate Ascend
can replace built-in Descend.
To use the built-in version, disable the named mod in **Mods** and restart. [Check bindings and logs](controls.md#descend-with-remapped-controls).

### Teleport

[![Teleport page](images/tabs/teleport.png)](images/tabs/teleport.png)

Type the three numbers the minimap shows, or save the spot Link stands on and go back to it later. **Go back** undoes the last
trip. The places are plain text in `teleports.txt`, so you can share them.

### Gear

[![Gear page](images/tabs/gear.png)](images/tabs/gear.png)

Weapon durability, auto-attach, hidden fuses, armor sets and dyes. [Rows and defaults](settings-menu/game.md#gear)

#### Weapon durability

[![Weapon durability set to 3×](images/focus/durability.png)](images/focus/durability.png)

Weapons, bows and shields wear out up to **10 times** slower and still break. **1×** is the game's own wear. The change
counts from the next hit.

#### Armor sets

[![Armor sets turned on](images/focus/armor-sets.png)](images/focus/armor-sets.png)

Turn on **Armor sets**, then save what Link wears as one of up to **50 sets**. Sets 1 to 9 are the quick sets.
Choose a saved outfit to wear it or assign it to the Depths. [Change outfits with F4 and F2](#armor-shortcuts).

**Set bonus needs** is a separate setting. Keep the usual two stars per piece, require one star or
allow a full matching set with no upgrades. Restart to apply the change.

### Inventory

[![Inventory page](images/tabs/inventory.png)](images/tabs/inventory.png)

**Inventory+** switches the inventory camera, your own layout, trying armor on and the armor browser on or off together.
[Inventory+ guide](inventory-plus.md) · [Rows and defaults](settings-menu/game.md#inventory)

#### Inventory camera

[![The Inventory camera rows on Inventory+](images/focus/inventory-camera.png)](images/focus/inventory-camera.png)

Turn on **Inventory camera** (game 1.2.1 and 1.4.3) and the inventory's Link is framed by the item under the cursor: the
camera looks at the middle of the weapon, bow or shield he holds or carries, and at his head, upper body or legs for
the armour piece under the cursor. **L3** (Left Ctrl) switches between
the item's shot and the whole of Link. **Show item after** moves the camera on its own once an item has stayed under
the cursor that many seconds (10 by default, 0 for L3 only); **Show items at once** skips the wait. **Camera glide
time** sets how long a change of shot takes (350 ms, 0 cuts at once).

#### Try on armor

[![Try on armor turned on](images/focus/try-on.png)](images/focus/try-on.png)

On the inventory's armor tab, Link shows the piece under the cursor before you equip it. **ZL** pins a piece so it stays
on while you try others, holding **ZL** unpins all, and **ZR** equips everything you pinned. Moving on or closing the
inventory brings your own outfit back. [More on trying armor on](inventory-plus.md#try-armour-on)

#### Inventory layout

[![Edit with the mouse under Inventory layout](images/focus/inventory-layout.png)](images/focus/inventory-layout.png)

Open the inventory, then this menu, and choose **Edit with the mouse**. Drag a panel to move it, pull an edge or corner
to stretch it and save the result. **Layout** switches between your layouts and the game's own.
[How to edit a layout](inventory-plus.md#move-and-stretch-the-inventorys-panels)

### Outfits

[![Outfits page](images/tabs/outfits.png)](images/tabs/outfits.png)

Make an outfit card, a portrait of Link that carries the outfit in the strip along its bottom edge, or copy the outfit as an `OUTFIT1:` code. The name, creator and note go along, and so do the dyes and ZGW's body colors if you choose. Paste a card or code, or pick one from the outfits folder, then try it on in the inventory, put it on or save it as an armor set. *Share on Discord* copies the card for the server's outfit forums. [Rows and defaults](settings-menu/game.md#outfits) · [Guide](outfits.md)

### HUD

[![HUD page](images/tabs/hud.png)](images/tabs/hud.png)

Hide single parts of the game's screen, and add readouts such as enemy health and a stamina bar. [Rows and defaults](settings-menu/game.md#hud)

#### Hide pickup popups

[![Pickup popups with the rupee popup hidden](images/focus/pickup-popups.png)](images/focus/pickup-popups.png)

Hide the rupee counter, the Poe counter or the item name that pops up when you pick something up, each on its own. You
still get the items. The rows under **On screen** do the same for the hearts, minimap, clock and more.

### Saves

[![Saves page](images/tabs/saves.png)](images/tabs/saves.png)

Quick save and load (game 1.4.3) and how many save backups to keep. [Rows and defaults](settings-menu/game.md#saves)

### Cheats

[![Cheats page](images/tabs/cheats.png)](images/tabs/cheats.png)

The port's own cheats, all off at first, on game 1.2.1 and 1.4.3, with Link's speeds and size, the spawner, the randomizer and the
world's time and weather. Mod cheats follow them. [Rows and defaults](settings-menu/game.md#cheats) · [Randomizer guide](randomizer.md)

#### Actor spawner

[![The Spawn group on the Cheats page](images/focus/spawner.png)](images/focus/spawner.png)

Pick a **Category** and an **Actor**, set how many and how far away, and choose **Spawn now**: enemies, weapons, food,
Zonai devices, animals and more appear in front of Link. Enemies can get a weapon, shield and bow. **Insert** repeats the
last spawn, and **Take away spawned actors** removes them. [Spawner guide](spawner.md)

#### Time and weather

[![World controls for time of day, weather and the Blood Moon sky](images/focus/weather.png)](images/focus/weather.png)

Under **World**, hold the current time or pick an hour. **Weather** keeps your chosen conditions until
you switch back to the game's weather. **Blood Moon sky** changes the sky's colour without triggering
a Blood Moon.

#### Zero shield-surf friction

[![Zero shield-surf friction under Native cheats](images/focus/shield-surf.png)](images/focus/shield-surf.png)

Under **Native cheats**, **Zero shield-surf friction** keeps your speed while shield surfing, with every shield.
Slopes, collisions and other forces still act on you.

### Amiibo

[![Amiibo page](images/tabs/amiibo.png)](images/tabs/amiibo.png)

Select a dump from your own collection, tap it and lift it from the reader. [Rows and defaults](settings-menu/game.md#amiibo)

### Autobuild

[![Autobuild page](images/tabs/autobuild.png)](images/tabs/autobuild.png)

Paste a share code (`AUTOBUILD1:...`) or add a `.cai` / `.txt` build file, and the build becomes the newest card in Autobuild's History. *Read history* lists your own builds so you can copy one as a share code or save it as a `.cai` file. [Rows and defaults](settings-menu/game.md#autobuild)

### Actors

[![Actors page](images/tabs/actors.png)](images/tabs/actors.png)

Turn on **Actor watcher** to list everything the game has loaded around Link, with its distance and health. Pick an actor to follow it on the screen, freeze it, hide it, move it or delete it. Off by default. [Rows and defaults](settings-menu/game.md#actors)

## Controls

### Controller

[![Controller page](images/tabs/controller.png)](images/tabs/controller.png)

Button layout, button prompts, dead zones and DualSense features. [Rows and defaults](settings-menu/controls.md#controller)

#### Button layout

[![Button layout set to Western on Controls](images/focus/button-layout.png)](images/focus/button-layout.png)

**Button layout** sets which physical button is the Switch's A. **Nintendo** keeps the Switch positions, **Xbox** puts
A on the bottom and B on the right, and **Western** does the same for A and B but keeps attack on the left button (X on
Xbox, □ on PlayStation) and jump on the top one. **Automatic** picks Nintendo for a pad with Nintendo labels and Xbox
for the others. With **Button prompts** set to Xbox or PlayStation, the game's prompts follow the layout from the next
start, ZGW installed or not.

#### Gamepad only

[![Gamepad only turned on on Controls](images/focus/gamepad-only.png)](images/focus/gamepad-only.png)

With **Gamepad only** on, the keyboard and mouse no longer reach the game while a controller is connected, and the
pointer stays free, so a stray click or key press does nothing. Unplug the controller and they work again. Off by
default.

#### DualSense

[![The DualSense section on Controls: battery status and Adaptive triggers](images/focus/dualsense.png)](images/focus/dualsense.png)

With a PS5 DualSense, **Adaptive triggers** adds resistance: ZR tightens as the bow draws and ZL resists lightly
while the shield is up. Set the strength (70% by default) and the **Lightbar colour** below it. The battery row shows
the charge, or *Not connected* as here. Other controllers ignore these rows.

### Motion and rumble

[![Motion and rumble page](images/tabs/motion-and-rumble.png)](images/tabs/motion-and-rumble.png)

Gyro aiming and its calibration, vibration strength and HD rumble. [Rows and defaults](settings-menu/controls.md#motion-and-rumble)

### Mouse

[![Mouse page](images/tabs/mouse.png)](images/tabs/mouse.png)

The mouse camera, its speed and the pointer in the game's menus. [Rows and defaults](settings-menu/controls.md#mouse)

#### Mouse capture

[![Mouse capture set to On under Mouse and pointer](images/focus/mouse-capture.png)](images/focus/mouse-capture.png)

**On** (the default) keeps the cursor in the window and turns the camera with the mouse. **Off** never captures the
cursor, so it stays free for a companion app. **Automatic** frees it while you play with a gamepad and captures it again
when you use the keyboard or click in the window.

### Wheels and map

[![Wheels and map page](images/tabs/wheels-and-map.png)](images/tabs/wheels-and-map.png)

The mouse wheel in Ultrahand and the quick menus, and the map cursor. [Rows and defaults](settings-menu/controls.md#wheels-and-map)

### Keybinds

[![Keybinds page](images/tabs/keybinds.png)](images/tabs/keybinds.png)

Every shortcut of the port and the Switch buttons, with a warning when two clash. Remapped face buttons follow the button layout. [Rows and defaults](settings-menu/controls.md#keybinds)

#### Teleport to the camera

[![Keybinds showing the teleport shortcut and controller combo](images/focus/camera-teleport.png)](images/focus/camera-teleport.png)

Turn on **Free camera** under **Camera › Free camera** and restart. While flying, press **T** or hold **ZL + ZR** and press the bottom face button.
Link moves to the camera's position and the free camera switches off. Fly close to the ground first
to avoid fall damage. [Camera controls](controls.md)

#### Armor shortcuts

[![Next armor set on F4 and Previous outfit on F2](images/focus/armor-keys.png)](images/focus/armor-keys.png)

With [Armor sets](#armor-sets) enabled, press **F4** to wear the next saved set. **F2** restores the previous
outfit. Press it again to swap back. Both controller shortcuts start off.

#### Place light shortcut

[![Keybinds showing the controller and keyboard shortcuts for placing lights](images/focus/place-light-key.png)](images/focus/place-light-key.png)

Change **Place light key** to rebind **F3**. **Place light button** starts off. Assign a controller shortcut
here to [place or remove lights](#placed-lights) without a keyboard.

#### Ragdoll button

[![Ragdoll button and key on Keybinds](images/focus/ragdoll.png)](images/focus/ragdoll.png)

Pick a key or controller button that makes Link go limp and tumble the way he was moving. It does no damage by itself,
though a fall still hurts, and he gets up on his own. No button is set until you choose one.

#### Hide the HUD

[![Hide and show HUD shortcut on Keybinds](images/focus/hide-hud.png)](images/focus/hide-hud.png)

Press **F12**, set a controller button or combo on this page, or set *Hide game HUD* on *Camera › Free camera*. Hearts, the map,
the icons, text and the prompts near objects disappear, at the game's own resolution as well as a raised one. The
inventory and map menus stay whole while the HUD is hidden.

## Camera

### Game camera

[![Game camera page](images/tabs/game-camera.png)](images/tabs/game-camera.png)

The field of view in normal play, camera speeds, first person, and a view of Link beside this menu. [Rows and defaults](settings-menu/camera.md#game-camera)

#### First-person camera

Turn on **First-person camera** (game 1.2.1 and 1.4.3). The camera moves to Link's eyes and **Hide Link in first
person** keeps his body out of the view. **First-person FOV** starts at 75°; **Eye height offset** and **Eye forward
offset** move the eye in centimetres if the view clips. The normal camera returns for bow aim, the Purah Pad scope,
dialogue, menus, cutscenes and the free camera.

[![First-person camera](images/focus/first-person.png)](images/focus/first-person.png)

**View direction** points the view where the camera looks, where Link runs, or locks it to his head. To turn first
person on and off in play, set **First-person camera key** or **First-person camera button** on **Controls › Keybinds**.

### Free camera

[![Free camera page](images/tabs/free-camera.png)](images/tabs/free-camera.png)

Fly the camera, pause the world, stop at walls, lock on to a character and slow time down. [Rows and defaults](settings-menu/camera.md#free-camera) · [Camera controls](controls.md#free-camera)

#### Let the camera follow Link

[![Travel with Link turned on under Flight](images/focus/camera-follow.png)](images/focus/camera-follow.png)

**Travel with Link** moves the free camera along with him. **Keep aiming at Link** turns it towards him, **Look at the camera** has the player look at it with the eyes or the head and eyes, and **Orbit mode**
with a **Turntable speed** circles him by itself. **Saved views** keeps five camera positions to return to.

### Camera paths

[![Camera paths page](images/tabs/camera-paths.png)](images/tabs/camera-paths.png)

Keyframes the camera flies along, and recorded flights. [Rows and defaults](settings-menu/camera.md#camera-paths)

#### Record a camera path

[![Record a camera path](images/focus/path.png)](images/focus/path.png)

Move to each position and choose **Add spline keyframe**, or press `K` (hold both triggers and press D-pad up). Preview the move with **Play / Stop spline path**, or press `P` (both triggers and the top face button). Set the duration and save the path. **Even speed** keeps the camera at one speed however far apart the keyframes are.

### Photos

[![Photos page](images/tabs/photos.png)](images/tabs/photos.png)

Photo size and shape, self-timer and depth of field. [Rows and defaults](settings-menu/camera.md#photos)

#### Take photos

[![The Photos page](images/focus/photos.png)](images/focus/photos.png)

While the free camera flies, **A** takes a photo, **Y** steps through your colour looks and **X** through the framing
guides. **Photo size** can save the game's own resolution when that is above your window's, **Photo shape** cuts to square,
4:5, 9:16, 4:3 or 21:9, and **Self-timer** waits up to 10 seconds. **Clean photos** leaves out the port's own overlays except Inventory+ screens,
such as the FPS counter. **Full-size Purah Pad photos** also saves the photos you keep on the Purah Pad at the game's resolution. To place the camera exactly, press **L** to halve its speed (**R** doubles it), or hold the left
stick's click or **Left Shift** for slow, fine movement.

#### Set depth of field

[![Set depth of field](images/focus/depth.png)](images/focus/depth.png)

Choose **In Free Camera** for photo-only blur, then one of five blur styles.

[![Measure focus distance](images/focus/measure-focus.png)](images/focus/measure-focus.png)

Press **F5** or choose **Measure focus distance** to lock the centre distance. Reframe the shot, then measure again or choose Auto to resume autofocus. **Reset focus distance** restores 8 m. Smaller f-numbers give a shallower focus range.

### Poses

[![Poses page](images/tabs/poses.png)](images/tabs/poses.png)

Play an animation on Link, hold it on one frame or change its speed. [Rows and defaults](settings-menu/camera.md#poses)

## Mods

### Installed mods

[![Installed mods page](images/tabs/installed-mods.png)](images/tabs/installed-mods.png)

Enable or disable a mod, then restart. Higher entries win when two mods replace the same file. **Built-in fixes** lists the port's own patches, and on game 1.4.3 **Flowing garments**. A mod with options shows **Configure options**, and a single choice says *Choose one*. [Mod guide](mods.md) · [ZGW setup](zgw.md#player-guide) [Rows and defaults](settings-menu/mods.md)

### Texture packs

[![Texture packs page](images/tabs/texture-packs.png)](images/tabs/texture-packs.png)

Choose **Get it on Nexus Mods** for HDPacks, then **Import a downloaded pack** for a ZIP, 7z or RAR. Restart to apply it. Leave **Extra texture heap** at 0 for HDPacks, including with ZGW. Other mods take priority over packs, and the page counts the files they supply; open **Mods** to see which ones. In this example no pack is installed yet. [Mod guide](mods.md) · [Rows and defaults](settings-menu/mods.md#texture-packs)

#### Make a 1440p copy

Install the HDPacks 4K pack to see **Make a 1440p copy**. When the copy finishes, the 4K pack switches off.
Restart to load the smaller textures. Keep only one version enabled under **Installed texture packs**.
[Space requirements and pack switching](mods.md#hd-texture-packs)

## Companion

### Companion app

[![Companion app page](images/tabs/companion-app.png)](images/tabs/companion-app.png)

Open the TotK Companion or go straight to its map, saves, mods, ZGW wiki or problem report page. [Companion guide](companion.md)

#### TotK Companion

[![The Companion page showing its tools and Report a problem](images/focus/companion.png)](images/focus/companion.png)

Choose **F1 → Companion → Open the Companion** (or **Open map**), then open [Compendium](companion.md#compendium).
Pick a save and select **Hide done** to see which chests and Koroks remain. Use **Settings** to resize markers,
show place names or display Korok paths. **Hero's Path** replays your route at 1× to 200× and marks deaths.

Select **Temples** to browse floor maps for four temples and Hyrule Castle. **Map as the chosen save shows it**
follows your regional quest progress. [Map walkthrough](companion.md#story-progress-on-the-map)

**Report a problem** opens a diagnostic preview. For screenshots and optional video, use [Ctrl+F8](tester-guide.md#save-a-problem-report).

### Live map

[![Live map page](images/tabs/live-map.png)](images/tabs/live-map.png)

Send Link's position to the Companion's map while you play. [Rows and defaults](settings-menu/companion.md#live-map)

## System

### Sound

[![Sound page](images/tabs/sound.png)](images/tabs/sound.png)

Separate volumes for music, effects and voices, the output device and switches for single sounds. Restart after changing a mute. [Rows and defaults](settings-menu/system.md#sound)

#### Master volume

[![Master volume set to 200% on Sound](images/focus/volume.png)](images/focus/volume.png)

The screenshot shows the maximum, **200%**. The default is **100%**. Loud sounds can distort above 100%.

### Language

[![Language page](images/tabs/language.png)](images/tabs/language.png)

The menu's language, the game's language and translations by the community. [Rows and defaults](settings-menu/system.md#language) · [Translate the menu](translating.md)

### Menu look

[![Menu look page](images/tabs/menu-look.png)](images/tabs/menu-look.png)

Theme, font and background picture of this menu. [Rows and defaults](settings-menu/system.md#menu-look)

#### Menu themes

| Default | Zonai | Sheikah |
|---|---|---|
| [![Default theme](images/tabs/screen.png)](images/tabs/screen.png) | [![Zonai theme](images/focus/theme-zonai.png)](images/focus/theme-zonai.png) | [![Sheikah theme](images/focus/theme-sheikah.png)](images/focus/theme-sheikah.png) |
| **Blood Moon** | **Light** | **Ryan Keijzer** |
| [![Blood Moon theme](images/focus/theme-blood-moon.png)](images/focus/theme-blood-moon.png) | [![Light theme](images/focus/theme-light.png)](images/focus/theme-light.png) | [![Ryan Keijzer theme](images/focus/theme-rk.png)](images/focus/theme-rk.png) |

Choose **Menu theme**: Default (black pyramid), Zonai, Sheikah, Blood Moon, Light or Ryan
Keijzer. The change is immediate and **Reset** returns to Default. **Custom** shows ten colour rows below the theme row;
pick each colour, save the set as a palette in `menu-presets\`, load it later, and choose a menu font from the `fonts`
folder beside `totk.exe`.

#### Menu backgrounds

[![General showing the background fit, darkening and blur controls](images/focus/background.png)](images/focus/background.png)

Place a PNG, JPG, BMP or TGA in `backgrounds` beside the executable. Choose **Reload list** and pick the picture under **Background image**.
**Cover** fills the screen and crops the edges. **Contain** keeps the entire image visible with bars as needed.
**Stretch** fills the screen by changing the proportions. Adjust **Darken** and **Blur** to keep text readable.
Choose **Off** to return to the game view.

### General

[![General page](images/tabs/general.png)](images/tabs/general.png)

Updates, Discord Rich Presence and running without focus. On Windows, automatic updates are optional; [Linux updates](../README.md#updating) use the
AppImage. [Rows and defaults](settings-menu/system.md#general)

#### Read What’s new

[![The Updates group on General](images/focus/notes.png)](images/focus/notes.png)

After an update check, select **What's new** to see changes since the installed release.

### Problem reports

[![Problem reports page](images/tabs/problem-reports.png)](images/tabs/problem-reports.png)

Save a report with the log and settings, and keep the last 20 seconds of video ready. [Problem report guide](tester-guide.md#save-a-problem-report)

### Advanced

[![Advanced page](images/tabs/advanced.png)](images/tabs/advanced.png)

For testing and troubleshooting. Write down the original value before changing one. [Rows and defaults](settings-menu/system.md#advanced)
