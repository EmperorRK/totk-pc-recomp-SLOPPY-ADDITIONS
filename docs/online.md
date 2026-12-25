# Local co-op test on 1.4.3

Online co-op is not finished, so releases do not have it: no setting and no environment variable turns it on there. Only a game built with `tools/build_game.py --online`, or by a Setup packed with `tools/make_custom_setup.py --online`, can use it. In such a build the Online tab and the chat keys are in the menu with `online_tab = 1` in `totk.ini`. That Setup also makes the mod it needs (CoopPeer), turns the tab on and brings the server program.

This is an experimental build. Use separate copies of the profile and save for every game. Keep testing on loopback while the relay lacks authentication and the mod compatibility check is incomplete.

## Before launch

Build both games from the same 1.4.3 build with ZGW. Use the same mod order in both windows. Generate CoopPeer from the local RomFS with Python 3.14 and place it above ZGW in the mod list.

    python tools/coop/build_mod.py --over <ZGW-romfs> <game-romfs> <output>/mods/CoopPeer

Use a fresh output directory for generation. The game log should list both mods as enabled and CoopPeer overriding ZGW. Regenerate it when the base game or ZGW changes.

## Start a session

For a standalone relay, run the following command and keep its console open.

    totk-coop-server.exe --local-only --stdin-control --port 25578

The local switch binds the game socket to 127.0.0.1 and disables the status and control sockets. Set TOTK_COOP=join:127.0.0.1:25578 for each client. Enter stop in the relay console after closing both games.

For an in-game host, omit the standalone server. Give the first process TOTK_COOP=host:25578 and TOTK_COOP_LOCAL_ONLY=1. The second uses the same join setting as above. The host starts listening after entering the world.

Give each process a different TOTK_COOP_NAME and a different --profile folder. For two controllers, set TOTK_PAD_PATH to the exact SDL_GetGamepadPathForID result for that player's controller. Set TOTK_GAMEPAD_ONLY=1, TOTK_PAD_BACKGROUND=1 and TOTK_ASSUME_FOCUS=1 for both. The assigned path applies to motion as well as buttons. A disconnected controller may get a new path when plugged back in. Restart with the new paths if needed.

## Check the session

Load the same save in both windows. Walk one player forward and sideways while the other stands still. Both characters should appear in the stationary player's view. Check the logs for a received pose and a peer actor with mapped bones. A changed player count alone only proves the relay connection.

For a solo run, leave TOTK_COOP unset. Keep the two-player test saves separate from regular play.

## Characters

The Character row in F1 → Online → You draws you as one of the story characters, from the next start on. Setup makes the figures from your own game files (`tools/coop/build_mod.py`), over ZGW, and then merges their actor rows with ZGW's. The others see your character when their CoopPeer has it, so an install made by an older Setup has to run Setup again; until then they see Link. A figure made by hand needs the merge too: without its row in the merged actor list the game log says `not in this install's actor list`.

## Map markers and appearance

On the full map, a name above each visible teammate uses the same outline color as the dot. The minimap keeps the dot alone, and a teammate beyond its edge has theirs on the rim. For an overlay test, set TOTK_COOP_SHOT to an existing private capture directory. The regular frame capture excludes the name overlay.

A player's looks (dyes, ZGW's colors and equipment options) travel in the `W` line, which [online-protocol.md](online-protocol.md) lists. They change only that player's figure in the other games: nothing is written to a save or to the options of the game that shows it.

## Online controls

Set Name color in F1 → Online → You: drag in the color field, step the lightness, vividness and hue rows, or type six RGB hex digits. The picker works in OKLCh (`runtime/ui/oklch.h`), so changing the hue keeps the brightness. The other players see that color above the character and on the map. Use automatic color restores the original behavior.

With another player connected, open F1 → Online → Players → Room chat, type a short message and press Enter. The last five lines appear for ten seconds. Enter opens the same line while you play (Esc leaves it).

Both text and voice go to whoever you are talking to: everyone, players near you (within 60 m, on the same map), your team, or one player. `K` turns local chat on and off, and `P` goes through the other players one by one and back to everyone. `O` turns team chat on and off. Talk to on the Players page does the same. While you are not talking to everyone, a line on screen says who hears you. A private message or word is sent only to that player, and the hosting game or server passes it on. Change the keys under Controls → Keybinds (`coop_chat_key`, `coop_local_key`, `coop_private_key`, `coop_team_key`). The same page has gamepad combos, off by default: `coop_local_pad`, `coop_private_pad`, `coop_team_pad`, and `coop_quick_pad`, which opens a list of ready-made messages (up and down choose, A sends, B leaves). They act only while another player is in the room; otherwise the keys keep their normal binding.

Voice chat defaults to off. Enable it on both PCs and hold Right Ctrl with the game focused and F1 closed to speak. Choose Microphone and Voice output in F1 → Online → Voice chat or leave each on the system default. Game audio stays separate. If a selected microphone disconnects, transmission stops until it returns or you choose another input. Text and voice use the existing room connection. Use a private network with trusted players. The relay does not encrypt these messages. A delay on the TCP connection can delay audio too.

F1 → Online → Connection shows connection health per guest on the host and for the server on each guest. One probe per second measures round-trip time (RTT), jitter (smoothed changes in RTT) and the age of the last reply. Warnings begin at 150 ms RTT, 40 ms jitter or three seconds without a reply after measurement starts. An older endpoint may never reply. These readings include game and relay delays and cannot measure packet loss directly.

Remote pose interpolation uses a bounded adaptive delay: it starts at 90 ms, drains toward 65 ms when arrival timing is steady and grows up to 160 ms during bursts. Fast travel and long gaps reset it to 90 ms. All peer timelines (actors, tags, mounts, gliders) use the same delay. The 200 ms extrapolation limit is unchanged.

### Slow connections

Sending never blocks reading, on the host, the server or a guest (`coop_net.h` `coop_send_some`). When a connection cannot take everything, a line that only says how something is now (a pose, an enemy, an object, a lying item, the clock, the weather) replaces the older one of the same thing still waiting, so the delay stays the same however long the connection is slow (`coop_outq.h`). Everything that happened (progress, hits, pickups, defeats) is kept in order, and late voice is left out. If more than 1 MB still waits, that player is disconnected and joins again, which sends the whole state. The host's log line `player N gone (...)` says how much was sent, replaced and still waiting.

A joined game reads after every send, also when a slow frame made building the lines take longer than the time between two sends. Pings are answered before the game lines they came with, and the network threads run at a slightly raised priority.

Things are sent only as often as the others can use them, since every game shows them a moment late and blends between two updates: a player's place 60 times a second; the bones of the body, horse and glider 30 times; an enemy 30 times while it moves and 5 while it stands still, but at once when its life or behaviour changes; a loose moving object 30 times, a held one 60. Bones take most of the traffic. An older build in the room still gets the horse and glider with every pose. The log's `stutter: co-op's average work per frame` line shows what each part of the co-op costs the game.

`python tests/coop_bad_link_test.py <totk-coop-server.exe>` puts a player behind five kinds of bad connection (`tools/coop/bad_link.py`: a good one, Wi-Fi that loses packets, a slow one, ten dark seconds, one that is cut) and fails when what happened gets lost or positions come later than they do now. The proxy works in front of a real game too: `python tools/coop/bad_link.py 25600 127.0.0.1:25565 wifi`, then join `127.0.0.1:25600`.

`python tests/coop_slow_link_test.py <totk-coop-server.exe>` checks this with a player that reads only 80 KB a second while ten enemies move; `tests/coop_outq_test.c` checks the queue itself.

### Connection details

F1 → Online → Connection shows for every player what a delay can come from:

- **fps**, and **held up**: the longest their network thread waited for their own game in the last second; also whether a game menu is open there.
- **Traffic** (your own connection, or on the host each guest's): KB a second in and out, KB waiting, old updates skipped (also normal above 60 fps, where things move more often than they are sent), the network's own round trip and the KB sent again.
- **Seen here**: updates a second (about 60), the longest gap, how late they come compared with the best of the session, and the smoothing added on purpose. A growing "late" means updates queue somewhere on the way.
- A line with the likeliest cause when something is wrong.

**Copy connection report** copies all of it as text. The same numbers are written every second to `coop-net.csv` in the log folder (the run before: `coop-net.1.csv`), without names, addresses or the password. A player on an older build shows no fps, held up or menu.

### Shrines

A shrine is a map of its own with coordinates near 0,0. While a player is in one, the Party HUD says `in a shrine` in place of the distance, for you too, and the map keeps their dot where they went in, with `(in a shrine)` after the name. Name tags, voice by distance and rescues only work between players in the same place. A ping or waypoint you set in a shrine goes to its entrance; if the game was loaded inside the shrine, the entrance is not known and none is set. Each game says its place in its ground line (`f <player> <ground> <map>`); an older build in a shrine shows as `in another area`.

### Everyone's ping

F1 → Online → Connection lists every player's connection to the room: round trip, jitter, slow replies (300 ms or more) in the last minute, and what the problem usually means. `coop_ping_hud` shows the ping during play: `always` (default), `problems` (only while something is wrong) or `off`. It adds a row for you and works with the Party HUD off too. Green is good, yellow starts at 150 ms, 40 ms jitter or two slow replies, red at 300 ms, six slow replies or no reply for three seconds. The player hosting the room shows Host.

Each game sends its own reading in the optional eighteenth field of its pose line (`runtime/coop_netstat.h`), so it passes through older hosts and servers. A player on an older build shows no ping, except on the host, which measures its guests itself. A game that is loading sends no pose and no reading. Two guests reach each other through the room, so the delay between them is about the sum of both pings.

### Party HUD

F1 → Online → Playing together → Party HUD toggles the teammate panel. HP is measured in hearts, including quarter hearts. The bar turns red at a quarter or less and gold for bonus hearts. A missing health reading leaves the name and distance visible. After a second without movement updates the panel says Waiting until the player returns or their tag expires.

### Who is where, who comes and goes

An arrow near the edge of the window points to every teammate who is out of view, with the name and distance (`coop_arrows`, on by default). Names that would cover each other move apart. A message says who joined or left the room.

Effects and sounds the game makes on a player, such as steps, landings, voice and sparks of a hit, also play on their figure in the other games. The glow of the abilities is left out. With Teammate rescue on, a fallen player lies limp until somebody helps them up.

A horse turns its head to the closest player within 9 m while it stands still.

### Shared progress (experimental)

Off by default (`coop_progress = 0`, F1 → Online → Playing together). Turning it on takes a second press, because it changes the save for good. When everyone enables it, what one player does in the world is done for all: quests, shrines, Lightroots, Koroks, story items, abilities, Sage's Wills and the stamps and pins on the map. The others get the rewards too. It writes into every player's own save, so copy the save first. How two different saves become one is at the top of `runtime/coop_progress.c`.

### Voice, map and travel controls

In F1 → Online → Voice chat, start Microphone test to see the raw local input peak for 15 seconds. It shows the microphone level before gain, compression and limiting, so a clipping input reaches 100 percent. Mono microphones on stereo Windows interfaces are downmixed by their loudest channel instead of averaged, so they also reach full scale. Closing the menu or losing focus stops capture for the test. The test sends no audio. A talking label appears over a teammate while their audible voice is active. Each visible teammate has local mute and volume controls from 0 to 150 percent. They follow the room slot for this game session. Proximity voice fades received speech from full volume at 10 metres to silence at 60 metres. Other players still receive your transmission.

Ping my location marks your current position for 15 seconds. Share waypoint here marks it for 10 minutes. Both use the same marker per player. Clear my marker removes it. Open the full map on the matching layer to see the marker. Only players in the room at the time receive it.

Request teleport asks to travel to the selected player. They have 30 seconds to accept or decline in F1 → Online → Players. Stand on safe ground and stay visible until arrival. The game uses the teammate's most recent position and does not check the landing surface. After approval the teleporter charges for 0.7 seconds with a cyan light column and expanding rings, then jumps in a second beam lasting about 1.5 seconds; other players see the same effect and a [Teleporting] tag through the pose stream.

The graph shows the last 60 round-trip measurements. Guests reconnect automatically on a dropped connection or after 15 seconds with no incoming data. A version mismatch stops retries.

Update all clients and the standalone relay together. Older relays ignore chat. The reference sends the World menu weather override, Blood Moon sky strength and clock hold with the shared forecast. Disconnecting restores the local menu choices. Each region retains its own climate. Local scripted events can still override weather.

### Voice activation, rescue and emotes

Voice activation opens the microphone during focused gameplay and transmits above the chosen threshold (default 3 percent RMS). Background noise gate reduces quiet audio below the threshold before Opus encoding. Push-to-talk (Right Ctrl) remains the default and also works while voice activation is on. Microphone gain (0 to 400 percent) trims the input before the voice gate. Auto gain and compressor are on by default: auto gain moves the gain toward a steady speech level (up to about 21 dB of boost or 20 dB of cut, only while speech is present) and the compressor reduces peaks above -12 dBFS at 3:1; the always-on limiter keeps the encoded signal below 0.95 full scale. Both auto gain and the compressor can be turned off, and the limiter stays on. Voice settings, gain, auto gain, compressor, the threshold slider and the noise gate are under F1 → Online → Voice chat.

Teammate rescue (experimental, off by default) must be enabled by everyone in a player-hosted room. A lethal hit puts Link down for 30 seconds; a living teammate within 3 metres for 3 seconds revives them with at least 3 hearts. Either player moving more than 0.5 metres starts the three seconds over. When the 30 seconds run out, or somebody has been gone for five seconds, Link dies as he otherwise would.

Dying shows the game's own Game Over. Continue brings Link back to the last save's place with that save's hearts (at least 3); the world and everything he found since stay. `TOTK_COOP_GAME_OVER=1` leaves Continue to the game, which loads the save.

A plugin or patch-version difference is shown as a warning in Online and prevents rescue in that room.

Player duels (experimental, off by default) lets other players hurt this Link: melee weapon strikes within reach and arrows from another player pass through the game's own damage reaction, with raised shields blocking melee strikes and no deaths (a lethal blow or arrow leaves one quarter heart and refills the hearts 1.2 seconds later). A one-handed weapon, a spear and an arrow take one heart, a two-handed weapon one and a half; armour does not change that. How far a strike reaches is measured along the weapon that is really held, with what is fused to it: a spear hits from farther than a sword, a long fused weapon farther still. Both players must enable it to hit each other; with it off, other players' melee strikes and arrows are ignored. Team, above Player duels, puts you in the red, blue, green or yellow team, at once and without a restart. Members of a team cannot hurt each other with weapon strikes or arrows, everyone else still can; their names, arrows and map dots take the team's colour in place of their own, and Who is here on the Room page names the team. Each player picks their own.

Player bumping (experimental, off by default) makes other players' copies block this Link at about 0.7 metres, pushing him aside instead of walking through; both players enable it for mutual bumping.

Hold Right Alt during focused online play and press 1–5 for the emote wheel: Wave, Cheer, Bow, Point and Laugh. The same five emotes are buttons under F1 → Online → Players. Other players see the gesture above the player's name for three seconds. Damage, movement over 1.5 metres or going down cancels it. Emotes are local overlays; the body pose continues to follow the existing pose stream.

### Material trading (experimental)

Material trading is off by default (`coop_trading = 0`). When enabled for everyone, F1 → Online → Trading lists stackable materials and quantities from your pouch. Sending an offer shows it to the other player for review; they accept or decline, and the sender must confirm before items move. The sender removes the offered count, the receiver uses the game's own pouch add after its room check, and the receiver returns a receipt. A rejection after deduction returns the items. Trades use unique transaction IDs and a durable journal in `<profile>/coop-trades.txt`; interrupted deductions are queried again when the peer is online. Keep profile/save backups until live inventory and rollback checks have been completed. Weapons, armour and fused equipment are not traded.
