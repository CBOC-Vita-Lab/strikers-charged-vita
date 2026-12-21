# Controls

The native player defaults to **Modern**. Choose Modern or Classic in the
in-game **VITA SETTINGS** menu (Triangle opens a button guide on the SAFE START
and ONLINE ACCOUNT screens). The tables below follow
`native/platform/sdk/input/np_control_table.h`. Source review does not replace
a complete current-build Vita input test.

## Port Settings

Pause a match and pick **VITA SETTINGS**, or open **OPTIONS** in the main menu
and pick **VITA SETTINGS** in the bottom corner (the button that says DONE on
the other screens; not available while a LAN or online game is running). Every
setting is there. The LiveArea bubble no longer has a Settings tile (an old one
just starts the game). If a setting ever stops the game from starting, hold
**L + R** while it starts: **SAFE START** lets you reset settings. The game
pauses while settings are open.

- **MORE (n/5) bar:** move between the five pages at the bottom of the panel:
  - **MAIN:** All Characters, All Stadiums, Frame Rate, Controls, Language
  - **PICTURE:** Crowd, Sharpness, Blur (Depth of Field), HD Characters *(shown only when an optional HD texture pack `hdtex.pack` is installed)*
  - **TOUCH:** Rear Touch, Mega Save (aim), Save Speed, Touch Strike, Touch Shakedown
  - **MATCH:** Less Shake, Mega Strikes, Game Fixes, Pointer Speed
  - **ONLINE:** Connection, ONLINE ACCOUNT, RESET TO DEFAULTS
- **Cross:** cycle the highlighted option (or open ONLINE ACCOUNT / RESET TO DEFAULTS).
- **Start** or **Circle** *(Square in Classic)*: leave VITA SETTINGS. If you
  changed anything, a popup lets you pick **SAVE**, **SAVE AND START AGAIN**
  (offered from OPTIONS when a change needs a restart), **DON'T SAVE**, or
  **KEEP EDITING**.

**Frame Rate** (MAIN page):
- **SMOOTH 60** *(default)*: up to 60 fps with dynamic 3D resolution between
  native `960×544` and `800×544`, stepping down to a steady 30 fps only when a
  scene is too heavy.
- **NATIVE 60**: up to 60 fps while keeping 3D rendering at full native
  `960×544` everywhere.
- **30 LOCKED**: constant 30 fps at full native `960×544` with `2× MSAA`.

**Language** (MAIN page): **AUTOMATIC** (follows your Vita's system language),
**English**, **Spanish**, or **French**. Changes apply at the next start (both
the game's North American text and the port's own menus, guides, and messages).
In Spanish and French, the game's own tutorial texts still name the Wii's
buttons (see [Known Issues](KNOWN-ISSUES.md)).

To unlock every stadium without changing earned progress, turn **All Stadiums**
(**UNLOCK ALL STADIUMS**) on from the **MAIN** page, then save and restart
(choose **SAVE AND START AGAIN** from OPTIONS). **All Characters** on the same
page works the same way.

## Modern

| Input | With the ball | Without the ball |
| --- | --- | --- |
| Cross | Pass | Switch player; hold for captain |
| Circle | Shoot; hold to charge | Slide tackle |
| Square | Lob pass | Big hit |
| Triangle | Use next item / super ability | Same |
| R | Chip ahead and run | No mapped action |
| R + Cross / Circle | Lob pass / chip shot | No mapped action |
| L | Same modifier as R; L + Circle chips | Switch player; hold for captain |

## Classic

| Input | With the ball | Without the ball |
| --- | --- | --- |
| Cross | Pass | Switch player; hold for captain |
| Square | Shoot; hold to charge | Slide tackle |
| Circle | Use next item / super ability | Same |
| Triangle | Deke | Big hit |
| L | Chip ahead and run | No mapped action |
| L + Cross / Square | Lob pass / chip shot | No mapped action |
| R | Deke toward the stick | Slide toward the stick |

## Both Layouts

Left stick moves. Right-stick flick dekes with the ball; it is not the same
as the D-pad, which dekes with the ball and slide-tackles without it.
Select cycles items. Start pauses/resumes.

Rear touch works only when enabled: left tap cycles items; right tap switches
players when defending and never passes while attacking.

## Mega Strike, Saves And Menus

- **Mega Strike:** with the captain, hold Circle (Modern) or Square (Classic),
  then press that button at each meter mark. Front touch can operate the
  meter when its touch option is enabled.
- **Mega Save:** aim with a stick and block with Cross or R. Front touch is
  available when the touch-save option is enabled.
- **Opponent's Mega Strike:** mash Square, Triangle or Select in Modern;
  Select in Classic. Rear-left taps and front swipes work when their
  respective touch options are enabled.
- **Menus:** Cross confirms; Circle goes back in Modern, Square in Classic.
  D-pad/sticks move and L/R changes page. Front-pointer touch is optional.

## Local Same-Console Multiplayer (PS TV & External Controllers)

Version 2.0.1 supports **2 to 4 players on one console** — both on **PlayStation TV (PSTV)** with paired DualShock 3 / DualShock 4 controllers and on a **handheld PS Vita** using extra paired Bluetooth controllers (such as via `MiniVitaTV`).

- **Plug-and-play hot-plugging:** Controllers can be turned on, paired, disconnected, or reconnected at any time (including on the Choose Sides screen) without restarting the game.
- **DualShock 3 / DualShock 4 triggers:** `L1` / `R1` act as Vita `L` / `R`, **`L2`** acts as `Select` (Cycle Item / Shakedown), and **`R2`** acts as `R` (Chip & Run / Mega Save block). On handheld Vita with `ds34vita`, your mirrored DualShock 3/4 also gets working `L2`/`R2` triggers and vibration with no duplicate Player 2.
- **Per-player rumble:** DualShock 3 and DualShock 4 controllers vibrate independently for each player's tackles, hits, and Mega Strikes. Add `MSC_RUMBLE=0` to `ux0:data/mscharged/np-player.txt` to disable vibration.
- **Online / LAN safety:** Extra local controllers are automatically paused while an Online or Vita-to-Vita LAN session is active so lockstep stays clean (`MSC_MULTIPAD=0` disables local multi-controller mode altogether).

## Camera

Go to **Options > Visual**. Select level 5, then press its button again to
cycle **5 -> 6 -> 7 -> 5**. The label shows the selected level. Auto Zoom
still moves the camera with play. Levels 6 and 7 are closer views; the
computer team's visibility is widened so the closer camera does not simply
hide passing and item opportunities from it.

Existing saves keep their camera choice until changed. The touch, PS TV, and
multi-controller mappings above are backed by automated host tests, though
2–4 player PS TV and Bluetooth multi-controller setups have only had light
hardware testing so far; community feedback across additional DualShock 3/4
and PS TV setups is welcome.
