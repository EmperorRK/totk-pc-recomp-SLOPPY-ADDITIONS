# Poses and expressions

*F1 › Camera › Poses*, for game 1.2.1 and 1.4.3. Link plays an animation you choose, or holds an expression, while the game
runs on. Nothing plays until you pick something.

## Play an animation

Load a save first: the list is read from the animations your game has loaded for Link, so it includes the ones a mod
such as ZGW adds for Zelda. The names are the game files' own.

1. Shorten the list with **Kind** (the first word of the names: Nml for everyday moves, Sword, Climb, Eat) or type part of a
   name under **Find an animation**.
2. Pick one under **Animation**. It plays at once. Left and right then step through the list.
3. **Repeat**, **Speed**, **Pause** and **Frame** change how it plays. Frame goes to one moment and pauses there.
4. **Stop** gives Link back to the game.

You still control Link while an animation plays, so he slides along if you walk, and falls, fights and takes damage as
always. An animation shows the body only: an attack hits nothing, and a held item appears only if Link holds one. The
game does not animate him while the world is stopped (in its own menus), so a new pose shows when it goes on.

**Save as favorite** keeps the chosen animation for **Favorite animation key** and **Favorite animation button** under
*Controls › Keybinds*. They play it, and stop whatever plays.

## Hold an expression

Pick one under **Expression**. It stays through everything Link does, with or without an animation, until you pick
*The game's own*.

## ZGW's poses

With ZGW, **Next ZGW pose key** and **Next ZGW pose button** under *Controls › Keybinds* step through the poses of ZGW's selfie
camera while you play. Your character holds the pose whenever she stands still with nothing in her hands; after the last one she
stands as in the game again. Neither is set by default.

To keep to a few of them, step to one you like and switch on **Favorite pose** on this page. From then on the key uses the
favorites only, and so do the *Poses when left alone* ([mods.md](mods.md#more-zgw-patches)). **Forget the favorite poses** goes
back to all of them. A pose you pick in ZGW's own menu replaces the key's.

## No idle fidgeting

Left alone, Link yawns, stretches or shakes out his hand now and then. **No idle fidgeting** keeps him in the plain
standing or crouching animation instead, which also keeps a scene still for a long exposure or a comparison.

## How it works

Each step the game's animation controller hands a list of clips, with a weight and a frame each, to the function that
puts them on the skeleton. `runtime/anim_player.c` changes that list for the player: the body's entries, or the face's,
give way to one with the chosen clip. The game's state machine runs on beside it, so stopping needs nothing put back. The
file's first comment has the addresses and layouts.

Small corrections the game adds on top of other animations (names starting with `A_`) are left out of the list, as they
are no poses of their own.

The input script's `ANIM` line ([controls.md](controls.md#scripted-input)) drives it in tests:

```
@4000 ANIM play Nml_Talk_Yes
@6000 ANIM frame 12
@8000 ANIM stop
```
