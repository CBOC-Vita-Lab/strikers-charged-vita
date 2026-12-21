# Known Issues

A few things we're still working on. If you hit something not listed here,
please [open an issue](https://github.com/CBOC-Vita-Lab/strikers-charged-vita/issues)
using the details under [If The Game Crashes / Reporting A Problem](#if-the-game-crashes--reporting-a-problem).

## Performance

- **60 fps depends on the scene and your clocks.** **SMOOTH 60** (default) runs
  matches up to 60 fps with dynamic 3D resolution between native `960×544` and
  `800×544` (with the HUD, menus, and Mega Saves locked at full `960×544`),
  dropping to a steady 30 fps for a moment when a scene is too heavy, then
  returning to 60. If you prefer a constant frame rate everywhere, set
  **Frame Rate** to **30 LOCKED** in **VITA SETTINGS** for native `960×544`
  with `2× MSAA` (or pick **NATIVE 60** to stay at `960×544` everywhere at up
  to 60 fps). Our published frame rates were measured on one retail Vita with
  optional plug-ins (`PSVshellPlus` at about 480 MHz plus `CapUnlocker`'s 4th
  core). The game also starts and plays on a stock Vita with no plug-ins, but
  frame rates there can be lower, especially in the heaviest stadiums.
- **The Dump is still the heaviest stadium.** In our retail-Vita tests it
  averages `50.3` fps median (`3×` runs, up to `59.6` fps; `48.3` fps in
  **NATIVE 60**) and often draws at `800×544` in Smooth 60. Bowser Stadium
  averages `58.2` fps (`100%` `960×544` in short opening runs). Goal replays,
  cut-scenes, and Mega Strikes run at 30 fps (close-up cameras draw far more
  detail than open play; gameplay itself is not affected).
- **Lava Pit and Sand Tomb omit the heat-shimmer ripple in Smooth 60.** Skipping
  that low-resolution distortion copy pass in Smooth 60 live play is an
  intentional trade-off in 2.2 that keeps both stadiums smooth near 60 fps
  (`59.8` / `59.1` fps in short opening runs); lava, fire, Thwomps, lighting,
  and shadows remain intact, and **30 LOCKED** restores the heat-shimmer pass.
- **A rare first-time shader stutter.** The 2.2 package ships **1,516**
  shaders prebuilt on a real Vita. In our test runs of 7 stadiums, almost none
  had to be compiled during play. A combination we never hit in testing still
  compiles once with `libshacccg.suprx` (a short pause, rarely up to about a
  second) and is then cached on your memory card, so it does not happen again.
- **Updating from an older version.** The first start after updating uses the
  shaders inside the 2.2 package. Old compiled-shader folders under
  `ux0:data/mscharged/shadercache/` (from 1.x or 2.0.x) are not migrated or
  reused and can be deleted to free space.

## Gameplay

- **The CPU judges distance a little differently at zoom levels 4 to 7.** It
  now plays as if it could see the standard TV view, so zooming in no longer
  makes it weaker.
- **Spanish and French are menus and text only.** The USA disc carries the North
  American Spanish and French texts, so the game can run in either language
  (**VITA SETTINGS > MAIN > LANGUAGE**, or `MSC_LANGUAGE=es` / `fr` in
  `np-player.txt`; `AUTOMATIC` follows the Vita system language and changes
  apply at next launch). The port's own screens follow it too: Settings, the
  online and local multiplayer menus, the online banner, the loading screen,
  and error messages. The disc has no other voices or movies, so the sound is
  the same in every language. Two things stay English or Wii-worded for now:
  the game's own tutorial and help texts still name the Wii's buttons in
  Spanish and French (button renaming works on the English texts only), and the
  controller picture on the pause menu is English. German and Italian texts are
  also on the disc, but the USA game does not offer them and the port does not
  either.
- **Some settings apply at next launch.** From **OPTIONS > VITA SETTINGS**,
  choose **SAVE AND START AGAIN** when leaving to apply them straight away
  (from the in-match pause menu, save and relaunch the game when you finish).
- **An old LiveArea Settings tile just starts the game.** The tile is gone from
  2.0's bubble; a console that still shows it opens the game normally. All
  settings are inside the game: pause a match (or open **OPTIONS**) and pick
  **VITA SETTINGS**.
- **Settings saved with a 1.1 preset show CUSTOM.** The 1.1 presets fixed the
  picture size, which turned dynamic resolution off. Pick **SMOOTH 60**,
  **NATIVE 60**, or **30 LOCKED** under **Frame Rate** (or use **RESET TO
  DEFAULTS** on the **ONLINE** page) to use the current settings.
- **No Mega Strikes does not apply everywhere.** Strikers 101, the challenges,
  and public Online Ranked / Quick Play matches always keep Mega Strikes on
  (since 2.0.2, having No Mega Strikes enabled no longer isolates you from
  public online queues). In local Wi-Fi / Nearby play and private online rooms,
  both Vitas must use the same setting, and the same goes for **Game Fixes:
  ALL** (which also disables Ranked play and leaderboard uploads).
- **Wider testing needed (Beta / lightly tested).** Two-Vita local/online play,
  2–4 player PS TV and Bluetooth multi-controller setups, the Classic layout,
  rear touch, and long career runs have had limited hardware testing so far.
  Reports are very welcome.

## Local Play And Online

- **2.0 / 2.0.1 / 2.0.2 / 2.1 / 2.2 cross-compatibility (cannot play 1.0 or 1.1).**
  Versions `2.0` through `2.2` share the same match rules and link fingerprint
  (`435ab3e9`), so `2.0`–`2.2` consoles are expected to connect over both Online
  and Local Wi-Fi / Nearby play (verified with automated lockstep tests;
  two-Vita cross-version field testing is ongoing). On `2.0` or `2.0.1`, turn
  **No Mega Strikes** off to queue with `2.0.2`–`2.2` in Ranked/Quick, or
  update to `2.2`. Earlier `1.0` and `1.1` builds use an older link version —
  update both Vitas to connect. Two Vitas with different match rules (**Game
  Fixes: ALL**, or **No Mega Strikes** in local / private rooms) also do not
  pair with each other.
- **Same-console multi-controller play is local-only by default (lightly tested).**
  Extra paired controllers (Players 2–4 on PS TV or handheld with `MiniVitaTV`)
  work in local matches and menus and are paused automatically during Online
  and Vita-to-Vita LAN sessions to keep network lockstep clean
  (`MSC_MULTIPAD=online` overrides).
- **Online play (Beta) needs Wi-Fi, a correct console date/time, and shares a free daily quota.**
  The service is live; MULTIPLAYER offers hosting and joining with a code,
  Quick Play, and Ranked Match. Some networks need a relay, and because the
  community online backend runs on a free-tier daily request allowance, heavy
  launch-day traffic can temporarily pause new online matches or relays until
  the daily quota resets. Two-Vita field testing is ongoing — use **REPORT A
  PROBLEM** in the Multiplayer menu (or **VITA SETTINGS > ONLINE ACCOUNT >
  SEND A REPORT**) if you hit a disconnect or desync.

## Install

- **A missing or cut-short game file stops the game with a message.** It names
  the file and returns to the LiveArea. Copy that file again from your disc.
  The preparation helper checks the file table, sizes, and positions, not every
  byte of every file, so a copy that was damaged in transit can still get
  through to this message.
- **Movie decoding on the Vita's JPEG hardware.** The game compares the first
  frames of each movie with the software decoder and uses software for the rest
  of the session if they differ. If a movie ever looks wrong or stutters
  anyway, please report which one. `MSC_THP_HWJPEG=0` in `np-player.txt` turns
  the hardware decoder off.
- **The desktop installer may take a little while to list a new version.** If
  **Get** offers an older one, use the manual steps in the
  [install guide](MANUAL-INSTALL.md), or try again later.
- You need your own copy of the game and the Vita's shader compiler module
  (`libshacccg.suprx` in `ur0:data/` or `ur0:data/external/`, extractable on
  your Vita with **ShaRKBR33D**). Neither is included.

## If Something Goes Wrong

To force a locked 30 fps, open **VITA SETTINGS > FRAME RATE** and choose
**30 LOCKED**, or open `ux0:data/mscharged/np-player.txt` and add:

```
MSC_FPS=30
```

If a setting ever stops the game from starting, hold **L + R** while launching
(**SAFE START**) to reset your settings to defaults. More switches are listed
in [Technical Notes](docs/TECHNICAL.md#runtime-switches).

**Two failed starts after a Picture or Language change.** If the game does not
start twice in a row after you change a Picture setting (**Frame Rate**,
**Crowd**, **Sharpness**, **Blur / Depth of Field**, or **HD Characters** — shown
only when an optional HD texture pack `hdtex.pack` is installed) or
**Language**, the next start uses the standard defaults for those rows and the
loading screen says `"2 FAILED STARTS: STANDARD PICTURE AND LANGUAGE"` (also in
Spanish and French). Your `np-player.txt` is not overwritten; the standard
values stay active until you change those rows again. The counter lives in
`ux0:data/mscharged/np-change.txt`. Leaving the game within its first 10
seconds twice after a change counts as two failed starts. `MSC_CHANGE_GUARD=0`
in `np-player.txt` turns this check off.

## If The Game Crashes / Reporting A Problem

Please [open a GitHub issue](https://github.com/CBOC-Vita-Lab/strikers-charged-vita/issues)
and include:

1. **Game version and build** (shown on the **SAFE START** screen — hold **L + R** while launching).
2. **Vita model** (1000, 2000, or PS TV), **firmware**, and any **plug-ins**
   you use (`PSVshell` / `PSVshellPlus`, `CapUnlocker`, `kubridge`, `ds34vita`, etc.).
3. **What you were doing** (stadium, mode, single-player / local / online) and
   what happened.
4. **Crash files (for crashes or freezes):** attach the newest Vita crash dump
   (`ux0:data/psp2core-*.psp2dmp`, the newest one by date), plus
   `ux0:data/mscharged/log.txt` if it exists. *(Release builds do not log
   during normal play: `log.txt` only gets a few lines when the game stops on
   an error, and logging builds write more. If you run the optional
   `kubridge` plug-in, version 0.3.1 or newer, a crash also shows an
   on-screen report: take a photo of it.)*
5. **Multiplayer reports (for online or LAN issues):** open **VITA SETTINGS >
   ONLINE ACCOUNT > SEND A REPORT**, or pick **SAVE A REPORT** and attach
   `ux0:data/mscharged/mp-report.txt` (names, IP addresses, codes, and tokens
   are stripped automatically).

Never attach your game disc files or save files (`np-data/NAND/`) to a public
issue.
