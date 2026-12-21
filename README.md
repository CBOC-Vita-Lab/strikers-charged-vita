# Mario Strikers Charged for PS Vita

**Full-speed, native Mario Strikers Charged in your hands — running smoothly at up to 60 fps with dynamic resolution up to native `960×544`, crisp native `960×544` HUD & menus, and online and local multiplayer.**

This isn't emulation and it isn't streaming. The full Wii game has been rebuilt natively for the PlayStation Vita's processor and graphics chip, with Vita controls, touch support, crash-safe saves, in-game settings, and automatic artwork straight from your own disc.

![Gameplay on a PS Vita](store/screenshots/gameplay-vita.png)

**[Download Version 2.2](https://github.com/CBOC-Vita-Lab/strikers-charged-vita/releases/latest)** ·
[Easy Install](EASY-INSTALL.md) · [Manual Install](MANUAL-INSTALL.md) · [Controls](CONTROLS.md) · [Benchmarks](docs/BENCHMARKS-v2.2.md) · [Live Leaderboard](https://strikers.psvita.dev/leaderboard) · [Full Release Notes](CHANGELOG.md)

> Bring your own Wii USA (Rev 1) disc copy of *Mario Strikers Charged*. No Nintendo game files or artwork are included in the download or VPK (the screenshot above shows the port running with a user's own disc).

---

## What's New In Version 2.2

Drop-in update (`8.5 MiB` VPK, `02.20`): install over any earlier `2.0`–`2.1` build and your game files, saves, and settings stay intact.

- **Smoother heavy stadiums & sharper picture under load.** When **SMOOTH 60** lowers 3D resolution during heavy action, it now stops at crisp **`800×544` (full native 544p vertical)** instead of `728×512`, and matches start directly at full native **`960×544` Direct Display**. In retail-Vita tests *(one Vita with optional plug-ins: CPU at about 480 MHz and the 4th CPU core; see [Benchmarks](docs/BENCHMARKS-v2.2.md))*, **Lava Pit** and **Sand Tomb** jump from ~32 fps to **59.8 / 59.1 fps** *(short opening runs)*, **The Dump** rises from `34.4` fps to **`50.3` fps median** (`3×` runs, `48.3` fps in **NATIVE 60** at 100% `960×544`; still the heaviest stadium), **The Vice** rises from `43.7` to **`53.8` fps** (`100%` native `960×544` Direct Display, up to `59.9` fps), and **Pipeline Central** holds **`59.1` fps** (`100%` native `960×544`). In Smooth 60 live play, Lava Pit and Sand Tomb intentionally omit the heat-shimmer ripple pass to make this speedup possible while keeping the rest of the visuals intact (and **30 LOCKED** restores it).
- **Fewer first-time stutters & faster game code.** The package now includes **1,516** shaders prebuilt on a real PS Vita (up from 1,307). In our test stadiums almost no shader had to be compiled during play; a rare unseen one compiles once (a short pause) and is then cached. The game code is also built and laid out for speed, the game's own memory heaps use a faster allocator, and frame pacing is steadier at kick-offs and in busy moments. *(Developer details in [Technical Notes](docs/TECHNICAL.md).)*
- **Better after sleep, on stock Vitas, and online.** Your clock plug-in setting is restored after sleep, audio fades back in smoothly, and rumble no longer sticks. Stock Vitas (3 CPU cores, no plug-ins) start and run more reliably. The extracted game files can live on a `uma0:` card. Online play gets a security update (Mbed TLS 3.6.8), more reliable connection setup, and fewer requests to the online service.
- **Online & Local cross-compatible with `2.0`, `2.0.1`, `2.0.2`, and `2.1`.** Same match rules and link version as before, checked with automated lockstep tests *(two-Vita cross-version testing is ongoing)*.

## What's New In Version 2.1

- **Native `960×544` Direct Display & major GPU overhaul.** Zero-blit Direct Display presentation at full native `960×544`, hardware stencil shadow volumes, tiled render targets/depth, broad FP16 shaders, and cached vertex fog. In retail PS Vita head-to-head tests vs `2.0.2` ([Benchmarks](docs/BENCHMARKS-v2.1.md)), **Pipeline Central** jumps to **100% native `960×544` Direct Display** at **58.8 FPS steady-state** with **5× fewer dropped frames**, while **The Vice** and **The Dump** also gain smoother pacing and higher 60 Hz frame rates.
- **Full-program PGO, hot-code ordering & slimmer VPK.** Packs 90% of hot code into compact pages, removes unnecessary barriers from hot paths, rebuilds the retail-Vita shader pack (`1,307` shaders), and strips non-runtime debug data to cut the VPK size to ~8.6 MB.
- **Native live online player counts & one-press `△` queue switching.** See live players online, searching Ranked, searching Quick Play, and in matches directly in the native Online menus (English, Spanish & French), and press **Triangle (`△`)** while searching to switch queues cleanly when someone is waiting in the other mode — plus TURN relay refresh, TLS 1.3, 3-server STUN, and OLED-safe movie keep-awake fixes.
- **Online & Local cross-compatible with `2.0`–`2.0.2`** — installs directly over previous versions without touching saves, settings, or game files.

## What's New In Version 2.0.2

- **Online Matchmaking reliability & live player activity.** Shows a live `MM:SS` search timer, players in queue, and live matches directly on the matchmaking screen, Online hub, and **[strikers.psvita.dev/leaderboard](https://strikers.psvita.dev/leaderboard)** — plus fixes ghost queue tickets, `No Mega Strikes` queue isolation, join-ack hangs, and faster cross-region pairing.
- **PS TV & multi-controller hardening.** Sticky player slots, cleaner hot-plug and rumble shutoff across 2–4 paired controllers, Player 2 pause/menu fixes, and automatic Online/LAN slot compaction.
- **Cutscene, movie & Settings stability.** Hardens opening movie skips, **VITA SETTINGS** open/close transitions, and scene cross-fades against menu crashes and input-lock leaks.
- **Online & Local cross-compatible with `2.0` and `2.0.1`** — update seamlessly without losing saves, settings, or matchmaking compatibility.

## What's New In Version 2.0.1

- **2–4 player same-console local multiplayer *(lightly tested)*** on **PlayStation TV (PSTV)** and **handheld PS Vita** with extra paired Bluetooth controllers (e.g. `MiniVitaTV`), with **live hot-plugging and reconnection** — no restart needed.
- **DualShock 3 / DualShock 4 `L2`/`R2` triggers & per-player rumble** (`L2` = Cycle Item / Shakedown, `R2` = Chip & Run / Mega Save block, independent vibration per controller; handheld + `ds34vita` supported with no ghost Player 2).
- **Online & Local cross-compatible with `2.0`** — update seamlessly over 2.0 without losing saves, settings, or matchmaking compatibility.

## Highlights — What's New In Version 2.0

Version 2.0 is the biggest leap since launch — transforming how the game looks, feels, and plays on PS Vita (and rolling in every improvement from the withdrawn 1.2 preview).

### Smooth 60 FPS & Crisp Dynamic Resolution
- **Smooth 60 fps right out of the box.** **SMOOTH 60** is the default: matches run cleanly at **60 frames per second** with dynamic 3D resolution that scales up to full native **`960×544`** whenever GPU headroom allows, while keeping the **2D HUD, menus, Title screen, and Mega Saves locked at full native `960×544`**.
- **Automatic pacing & locked 30 option.** When a scene gets too heavy, the game drops cleanly to a steady 30 fps (`60 → 30`) instead of stuttering — and climbs back to 60 fps once the action clears. Prefer max sharpness everywhere? Switch to **30 LOCKED** anytime in **VITA SETTINGS** for locked 30 fps at **full native `960×544` with `2× MSAA`** (or **NATIVE 60** to keep `960×544` everywhere at up to 60 fps).
- **Built for speed.** Deep engine, graphics, and compiler optimizations squeeze maximum performance from the Vita while automatically setting optimal clocks during play.

### First-Ever Online & Local Multiplayer on PS Vita *(Beta)*
- **Play friends anywhere with a room code.** Host a private match in seconds and share a short invite code, or jump straight into public matchmaking with **PLAY WITH ANYONE** (unranked) and **RANKED MATCH** (with season and daily leaderboards — view the live web leaderboard anytime at **[strikers.psvita.dev/leaderboard](https://strikers.psvita.dev/leaderboard)**).
- **Face-to-face local play.** Challenge another Vita next to you with **Same Wi-Fi** or **Nearby** local multiplayer.
- **Built for real-world play.** Clear connection status, live partner wait feedback, instant disconnect handling, and built-in **REPORT A PROBLEM** and **ONLINE ACCOUNT** tools right in the Multiplayer menu. *(Multiplayer is marked **Beta** while two-Vita field testing continues. The community online service runs on a free-tier daily request capacity, so heavy traffic spikes may briefly pause new online matches until the daily allowance resets.)*

### Stutter-Free Play From Your Very First Kickoff
- **Precompiled retail-Vita shader pack included.** Shaders prebuilt on a real PS Vita for the stadiums, captains, power-ups, menus, replays, Mega Strikes, and Mega Saves — greatly reducing first-time shader freezes mid-match while keeping boot warm-up fast.
- **Razor-sharp Mega Strikes & Mega Saves.** Mega Strikes hold steady without mid-scene blur or resolution bounces, and Mega Save gloves, balls, and the Title screen stay crisp at full native resolution.
- **Big stadium upgrades.** **Pipeline Central** and **The Dump** got dedicated graphics and performance passes — fixing rain/shadow flicker, kickoff hitches, and heavy reflective floors.

### Polished, One-App Handheld Experience
- **One VPK, redesigned in-game VITA SETTINGS.** Pause any match and choose **VITA SETTINGS**, or open **OPTIONS > VITA SETTINGS** on the main menu — five clean pages (`MAIN`, `PICTURE`, `TOUCH`, `MATCH`, `ONLINE`) with clear descriptions, one-tap reset, and no separate Settings app or extra LiveArea tile. *(Hold **L + R** on launch for **Safe Start** if needed.)*
- **Automatic artwork from your own disc.** On first launch, the game automatically creates its own *Mario Strikers Charged* loading screen, LiveArea background, START gate, launch splash, and circular Home bubble right on your Vita from your disc files — with zero game artwork bundled in the download and without overwriting custom icons. *(LiveArea and loading screen update right away; on manual VPK installs, reboot your Vita once to refresh the Home bubble — or use CBOC Vita Installer to brand it before install.)*
- **English, Español & Français.** Pick your language in **VITA SETTINGS** (`AUTOMATIC`, `English`, `Español`, or `Français`) and both the game's North American text and every Vita menu, guide, loading screen, and online screen switch together.
- **Rock-solid saves, audio & stability.** Crash-safe atomic saves with automatic backup, cleaner audio recovery after sleep/resume, software fallback if a video stalls, and dozens of crash and progression fixes (Unlock All defaults to OFF, and every locked stadium unlocks cleanly).

See the [full changelog](CHANGELOG.md) for the complete history.

## What To Expect

| | |
|---|---|
| **Matches** | **SMOOTH 60** up to 60 fps with dynamic 3D resolution (`800×544` to full native **960×544** Direct Display, native **960×544** HUD; **NATIVE 60** keeps `960×544` everywhere; **30 LOCKED** runs native **960×544 + 2× MSAA**). Replays, cut-scenes, and Mega Strikes run at 30 fps; The Dump is the heaviest stadium. |
| **Multiplayer *(Beta)*** | **Online** (Friend Room Codes, Quick Play, Ranked [Leaderboard](https://strikers.psvita.dev/leaderboard)) and **Local** (Same Wi-Fi & Nearby). Two-Vita field testing is ongoing; online service runs on a free-tier daily capacity. |
| **Mega Strikes & Mega Saves** | Smooth, steady 30 fps Mega Strikes without mid-scene resolution jumps; Mega Save gloves and balls sharp at full **960×544**. |
| **Loading & Stutters** | **1,516** prebuilt retail-Vita FP16 shaders included — almost no compiles during play in our test stadiums; any rare unseen shader compiles once and is cached. |
| **Controls** | Modern & Classic layouts, tuned Mega Save aiming, optional touch and rear-touch, plus **2–4P same-console PS TV / external Bluetooth controllers *(lightly tested / beta)*** with DualShock 3/4 `L2`/`R2`, rumble & hot-plug. |
| **Artwork & Languages** | Auto-generated loading screen, LiveArea & Home bubble from your own disc; full English, Spanish, and French UI (`AUTOMATIC` follows Vita language). |
| **Saves & Updates** | Crash-safe atomic saves with backup; drop-in updates preserve saves, settings, and game files (optional `uma0:` fallback for game data). |

Prefer a locked 30 fps? Pause a match and pick **VITA SETTINGS** (or **OPTIONS > VITA SETTINGS** in the main menu) and set **Frame Rate** to **30 LOCKED**; the default is **SMOOTH 60**. Known limits and workarounds are in [Known Issues](KNOWN-ISSUES.md).

## Recommended Plug-ins For Best 60 FPS Performance *(Optional)*

The game runs on a **stock 3-core homebrew Vita with no plug-ins** — it requests the Vita's highest built-in clocks automatically (`444 MHz` CPU / `222 MHz` GPU & bus) and tunes its threading for 3 cores; expect lower frame rates in the heaviest stadiums than our published numbers. For the **most 60 fps headroom** (especially in heavy stadiums like The Dump and Bowser Stadium — our published benchmarks were measured with these enabled), two optional open-source plug-ins help:

- **Overclocking — [PSVshell](https://github.com/Electry/PSVshell) / [PSVshellPlus](https://github.com/GrapheneCt/PSVshellPlus) (`500 MHz` CPU):** Unlocks the PS Vita's **500 MHz CPU** (alongside **222 MHz GPU**, **222 MHz BUS**, and **166 MHz XBAR**). The game automatically detects your overclock profile, leaves it untouched, and restores it after sleep/resume.
- **4th CPU Core — [CapUnlocker](https://github.com/GrapheneCt/CapUnlocker):** Unlocks the Vita's 4th system CPU core for games. The game **detects and uses it automatically** (no config edits needed) to offload audio, background jobs, and rendering tasks, and safely stays on 3 cores if the plug-in isn't installed.

*Plug-ins are completely optional and never bundled in the VPK. See [Optional Plug-ins](docs/PLUGINS.md) for install notes and safety tips.*

## Install

### Requirements & Updating

- **PS Vita / PS TV** on firmware **3.60–3.74** with HENkaku/Ensō and VitaShell;
- your own **Mario Strikers Charged, Wii, USA (Rev 1, `R4QE01`)** disc, as an **ISO, RVZ, or WBFS (or any format Dolphin opens)**, or an already-extracted folder;
- `libshacccg.suprx` in `ur0:data/` or `ur0:data/external/` (most homebrew-ready Vitas already have it — if not, run **ShaRKBR33D** from VitaDB on your Vita to extract it);
- about **3 GB** of free space on `ux0:` (or store the extracted game files on `uma0:data/mscharged/game/`; saves and settings stay on `ux0:`).
- Optional plug-ins (`PSVshellPlus`, `CapUnlocker`) are not required.

### Easy way: CBOC Vita Installer

[CBOC Vita Installer](https://github.com/CBOC-Vita-Lab/vita-installer/releases/latest)
does everything for you on Windows, Mac or Linux. Open it, press SELECT in
VitaShell, click **Get** next to Mario Strikers Charged, choose your disc and
click **Install**. [Step-by-step guide](EASY-INSTALL.md).

### Manual way

1. Download **[Strikers-Charged-Vita.vpk](https://github.com/CBOC-Vita-Lab/strikers-charged-vita/releases/latest/download/Strikers-Charged-Vita.vpk)**.
2. Extract your disc with Dolphin (or `PREPARE-GAME.py`) to get its `sys` and `files` folders
   ([how](MANUAL-PREPARE-GAME.md)).
3. Copy `sys` and `files` to `ux0:data/mscharged/game/` (or `uma0:data/mscharged/game/`) on the Vita, and the
   VPK to `ux0:VPK/`.
4. Install the VPK in VitaShell and launch the bubble.

The [full install guide](MANUAL-INSTALL.md) covers USB, FTP and memory card transfers
and what to do if something doesn't start.

**Updating from an earlier version?** Just install the new VPK over the old
one (nothing needs to be rebuilt on first launch; reboot once after a manual
install if you want the Home screen bubble to refresh). Your game files, saves,
and settings stay put.

## Playing

The default **Modern** layout:

- **Cross** passes, or switches player on defence.
- **Circle** shoots (hold to charge), or slide-tackles.
- **Square** lobs, or lays on a big hit.
- **Triangle** uses your item.

Prefer the original feel? Switch to **Classic** in **VITA SETTINGS**. Mega
Saves work with touch or either stick.

Pause a match and pick **VITA SETTINGS** (not during an online or LAN match),
or open **OPTIONS** in the main menu and pick **VITA SETTINGS** in the bottom
corner, to change controls, picture, touch, match, and online options across
its five pages (`MAIN`, `PICTURE`, `TOUCH`, `MATCH`, `ONLINE`). **Language**
(`AUTOMATIC`, English, Spanish, or French) and **All Characters / All Stadiums**
are on the first (**MAIN**) page. Camera zoom is in the game's own Options >
Visual. [All controls](CONTROLS.md).

## Download Contents

| File | What it is |
|---|---|
| `Strikers-Charged-Vita.vpk` | The game. This is all most people need. |
| `Strikers-Charged-Vita-install.zip` | The VPK plus guides, checksums and full source (attached on the GitHub Releases page) |

## If The Game Crashes / Reporting A Problem

If the game crashes, freezes, or misbehaves, please [open a GitHub issue](https://github.com/CBOC-Vita-Lab/strikers-charged-vita/issues) with:

- your **game version and build** (hold **L + R** at launch to view **SAFE START**);
- your **Vita model** (1000 / 2000 / PS TV), **firmware**, and any **plug-ins** (`PSVshellPlus`, `CapUnlocker`, `kubridge`, etc.);
- the **stadium/mode** and what happened;
- **for crashes:** the newest `ux0:data/psp2core-*.psp2dmp` crash dump, plus `ux0:data/mscharged/log.txt` if it exists (release builds only write a few lines there when the game stops on an error; logging builds write more). With the optional `kubridge` plug-in (0.3.1 or newer) a crash also shows an on-screen report — a photo of it helps;
- **for online/LAN issues:** use **VITA SETTINGS > ONLINE ACCOUNT > SEND A REPORT** (or **SAVE A REPORT** and attach `ux0:data/mscharged/mp-report.txt`).

## For Developers

The full source is here and builds with VitaSDK.

| | |
|---|---|
| [Building](docs/BUILDING.md) | Toolchain, dependencies, build and packaging |
| [Technical notes](docs/TECHNICAL.md) | How the port and renderer work, settings |
| [Diagnostics](docs/DIAGNOSTICS.md) | Logs and performance tools |
| [Source record](docs/SOURCE.md) | What each release was built from |

`native/` holds the game code and Vita platform layer, `renderer/` the
graphics translation layer, and `dependencies/vitaGL/` our patched vitaGL.

## What A Problem Report Contains

VITA SETTINGS > ONLINE ACCOUNT > SEND A REPORT (or REPORT A PROBLEM in the Multiplayer menu, or the offer after a game that went wrong) sends one report to the online service, only
when you press SEND on the screen that lists it. It holds:

- your online name (the one on the rankings);
- the last lines of the game's multiplayer log (about 8 KiB), your last connection check, and the multiplayer events of this run;
- anonymous numbers from your last online game: how long it lasted, the input delay, reconnects, packet loss, whether it ended with an error;
- what kind of game it was (online, Same Wi-Fi or Nearby; ranked, quick or a friend's room), how far it got (sign-in, queue, match found, connecting, the match, the result
  upload), the errors on the way, counts of the online requests and connections, whether the two Vitas got out of step (and at which step), the longest wait for the other
  player, and whether the other Vita had the same game version;
- the game version and build.

Without an online account on the Vita (Nearby or Same Wi-Fi only) a report cannot be sent; it is saved as `ux0:data/mscharged/mp-report.txt` instead, so you can attach it to a
message.

IP addresses, MAC addresses, account ids, tokens, invite codes and your friend list are never in it: the game removes anything that looks like one before sending, and the
service removes it again when it arrives. A report is at most 48 KB, you can send 3 a day, and the service deletes it after 30 days. VITA SETTINGS > ONLINE ACCOUNT > DELETE MY ONLINE
ACCOUNT removes your name, friends, invitations and reports from the service at once. Online games also leave the same anonymous numbers (no name, no address) at the end of a
session so the owner can see how often games end badly; nothing else about you is kept with them. Single player and LAN play send nothing.

## Credits

Built by AI coding agents (Claude, with help from other assistants), directed
and play-tested on real hardware by a human. It stands on the shoulders of the
[mscharged-decomp](https://github.com/yannicksuter/mscharged-decomp)
decompilation, [vitaGL](https://github.com/Rinnegatamante/vitaGL), VitaSDK and
the other projects in [Credits](CREDITS.md) and the
[third-party notices](THIRD_PARTY_NOTICES.md).

This is an unofficial fan project, not affiliated with or endorsed by Nintendo
or Sony. Mario Strikers Charged is © Nintendo.
