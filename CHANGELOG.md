# What's New

## Version 2.2 — December 21, 2026

**Faster heavy stadiums, a sharper picture under load, a rebuilt shader pack, better behaviour after sleep and on stock Vitas, an online security update, and a drop-in update that still plays with `2.0` to `2.1`.**

Drop-in update (`8.5 MiB` VPK, `02.20`): install it over your current version. Your game files, saves and settings are kept.

### Faster Heavy Stadiums & A Sharper Picture
- **Sharper when the game has to lower the resolution.** In **SMOOTH 60** the 3D picture now never goes below `800×544` (it used to drop to `728×512`), and matches start at full native `960×544`.
- **Heavy stadiums run faster.** In our retail-Vita tests *(one Vita with optional plug-ins: CPU at about 480 MHz plus the 4th CPU core; a stock Vita can be slower in the heaviest stadiums; details in [Benchmarks](docs/BENCHMARKS-v2.2.md))*:
  - **Lava Pit** went from about `32.9` fps to **`59.8` fps** and **Sand Tomb** from about `31.8` fps to **`59.1` fps** *(short opening runs)*. In Smooth 60 live play both omit the heat-shimmer ripple: that deliberate cut is what makes them fast (the lava, fire, Thwomps, lighting and shadows are unchanged, and **30 LOCKED** restores the shimmer at `30.0` fps).
  - **The Dump** went from about `34.4` fps to **`50.3` fps median** (`3×` runs: `51.3 / 50.3 / 49.9` fps, up to `59.6` fps; `48.3` fps in **NATIVE 60** at 100% `960×544`). It is still the heaviest stadium and often draws at `800×544` in Smooth 60.
  - **The Vice** **`53.8` fps** (`100%` native `960×544` Direct Display, up to `59.9` fps vs `43.7` fps in 2.1), **Pipeline Central** **`59.1` fps** (`100%` `960×544`, `0.5%` frames `>33.3 ms`), **Crystal Canyon** **`59.8` fps** (`0.0%` `>33.3 ms`), **Bowser Stadium** **`58.2` fps** (`100%` `960×544`).
  - Replays, goal cut-scenes and Mega Strikes still run at 30 fps.
- **Fewer first-time stutters.** The prebuilt shader pack now has **1,516** shaders made on a real Vita (up from 1,307). In our test runs of 7 stadiums almost no shader had to be compiled during play. A rare unseen one still compiles once (a short pause) and is then cached on your memory card.

### Under The Hood
- **Faster game code.** The game and the renderer are optimised as one program and laid out using profiles recorded during real Vita play.
- **A faster memory manager for the game's own heaps.** The game's heap allocator now finds and frees memory in constant time instead of searching a list, which keeps busy moments smoother.
- **Steadier frame pacing.** Fewer graphics stalls, and SMOOTH 60 no longer drops to 30 fps too early around kick-off. The single-player pacing changes are switched off in online and LAN matches, so both Vitas still run the match the same way.

### Sleep, Stock Vitas, Storage & Online
- **Better after sleep.** Your clock plug-in setting (for example a 500 MHz profile) is restored after resume, rumble stops when the Vita goes to sleep, and audio fades back in smoothly.
- **Better on stock Vitas.** On a Vita with 3 CPU cores and no plug-ins the game spreads its work more evenly. **SAFE START** (hold **L + R** at launch) now also turns off the optional plug-in cache-flush call.
- **Game files on a `uma0:` card.** If `ux0:data/mscharged/game/` holds no game, the game looks in `uma0:data/mscharged/game/`. Saves and settings stay on `ux0:data/mscharged/`.
- **Online security update.** The built-in HTTPS library is updated to Mbed TLS 3.6.8, which fixes a TLS client flaw (CVE-2026-115490).
- **Lighter on the online service.** Setting up an online connection no longer waits behind long-running requests, and the game follows the service's pacing hints. The community online service runs on a free daily allowance; on very busy days new online matches can still pause until the allowance resets.

### Compatibility & Testing
- **Plays with `2.0`, `2.0.1`, `2.0.2` and `2.1`** online and over Same Wi-Fi / Nearby. The match rules and link version are unchanged and were checked with automated lockstep tests; two-Vita testing across versions is ongoing.
- **Still lightly tested:** two-Vita play, and 2–4 players on one console (PS TV or extra Bluetooth controllers). Reports are welcome.
- Known limits, and what to send if the game crashes: [Known Issues](KNOWN-ISSUES.md#if-the-game-crashes--reporting-a-problem). Developer details: [Technical Notes](docs/TECHNICAL.md).

## Version 2.1 — December 14, 2026

**Major PS Vita GPU, CPU, shader-pack, and Online UX performance update — delivering Direct Display `960×544` zero-blit presentation, hardware stencil shadow volumes, broad FP16 SGX543 TEV shaders, full-game PGO + hot-code I-cache ordering, native live online player counts with one-press queue switching, and 100% Online & LAN compatibility with `2.0`–`2.0.2`.**

### Major GPU & Rendering Overhaul (60 FPS Headroom at Native `960×544`)
- **Direct Display native `960×544` zero-blit presentation (`VP28_DIRECT_DISPLAY`).** When gameplay runs at full native `960×544`, the renderer flips straight from the `960×544` EFB texture to the Vita display without an extra upscale scene — eliminating ~2–3 ms of SGX543 GPU overhead per frame. Live play now starts directly at native `960×544` Direct Display with tuned Smooth 60 anti-flap thresholds (`MSC_LOCK60_LATEAT=1.30`, `startGrace`).
- **Hardware `DF32M_S8` stencil shadow volumes + `MASKFULL` + `HSR_FACTS` + `TILED_RT` + `TILED_DEPTH` + `ValidRegion`.** Moves shadow-volume passes onto native hardware stencil, tiles offscreen color and non-sampled depth targets (`32×32` SGX543 tiles), restricts atlas tile loads/stores via `ValidRegion`, and preserves depth/scissor masks cleanly across scene boundaries.
- **Broad FP16 TEV fragment shaders (`MSC_VGX_FS_HALF=3`), `TEV_CANON=2`, and cached vertex fog (`MSC_VGX_FOGVTX=2`).** Moves 90.3% of fragment shaders onto SGX543 FP16 ALU pipes while mathematically guarding wide S10 TEV registers (`<= 4/255` over `[-4.0157, 4.0118]`), canonicalizes TEV equations, and offloads perspective fog to vertex shaders with an exact 4-slot register-word memo (`FogLinearCached`, recovering `-2.54 ms` on Core 2 front-end). In head-to-head retail PS Vita A/B tests (`v2.0.2` vs `v2.1`, see [Benchmarks](docs/BENCHMARKS-v2.1.md)):
  - **Pipeline Central:** **100.0% native `960×544` Direct Display** (`1,103/1,103` live frames vs `v2.0.2`'s `728×512`), **58.8 FPS steady-state** (`57.3 / 58.5 / 59.6 / 59.7` vs `55.4 FPS`), **5× fewer dropped frames** (`1.6%` vs `8.0%`), and **`13.10 ms` GPU** (`11.5–12.3 ms` steady vs `17.16 ms` — **`-23.7%` GPU at +76% pixels**).
  - **The Vice:** Faster across every lane (`game -0.89 ms`, `fe -0.57 ms`, `be -0.12 ms`, open-play GPU `10.5–11.7 ms` at `960×544` Direct Display, up to `59.7 FPS`).
  - **The Dump:** `+1.15 FPS` overall (`53.7 FPS` peak vs `51.1 FPS`), **`+24.3%` more 60 Hz 1-vblank frames**, `17.4%` native `960×544` Direct Display, and `-0.80 ms` Core 1 backend CPU (`MSC_FX_TIGHT` kept at `0` after hardware bisect).
- **Rebuilt full-game retail-Vita shader pack (`dec22718.pack`, 1,307 shaders).** Pre-compiled on real retail PS Vita hardware across all 17 stadiums, 12 captains, 11 power-ups, Mega Strikes, menus, and all 60-row `PALMERGE=2` skinned character twins — delivering **~380 ms** boot warm-up and **0 mid-match shader compiles**.

### Core 0–3 CPU, Memory & Toolchain Speedups
- **Full-program Clang ThinLTO + PGO (`NP_PGO_ALL=1`) + `NP_MTX_LTO=1` + hot-code I-cache ordering (`NP_ORDER`).** Packs 90% of hot execution weight into compact 64 KiB pages (`1,315/1,315` statements matched, 100% `.text.hot.` recovery on `libvgx` and Core 0), slashing Core 0 game thread and Core 2 front-end latency across every stadium.
- **Zero-DMB fast TLS, NEON & hot-path CPU optimizations.** Moved single-publish `np_tls_fast_init()` and `NpRenderNeonInit()` ahead of worker creation to eliminate `dmb ish` hardware barriers from `__getreent`, `pthread_getspecific`, `__emutls_get_address`, `BuildNodeMatricesImpl`, and `DrawableCharacter::Blend` (`0 dmb` verified in ELF), added NEON uniform copies, unified `sceKernelGetProcessTimeWide` timing, `NpTexPretouchStep` O(1) generation fast-path, and kept `MSC_SKIN_POSE_PAR_AVOID=12` (hardware-proven Core 0/3 balance).
- **Slimmer VPK.** Stripped non-runtime DWARF debug info before `vita-elf-create`, cutting `eboot.bin` in half (38 MB → 18.6 MB uncompressed) with zero launch decompression penalty.

### Native Live Online Player Counts, One-Press Queue Switch & Netcode Hardening
- **Live player counts inside native menus (English, Spanish & French).** The Online hub (`QUICK PLAY`, `RANKED MATCH`, `PRIVATE ROOM`) and matchmaking screens show live counts of players online, searching Ranked, searching Quick Play, and in matches directly in the native UI without overflowing or shifting popups.
- **One-press `△` queue switching.** While searching Ranked or Quick Play, if someone is waiting in the other queue, press **Triangle (`△`)** to switch cleanly via an atomic server-side `DELETE /v1/ranked/queue?switch=1` handshake — without voiding an already-paired match or corrupting Ranked leaderboards.
- **Online & hardware stability fixes.** Fixed >5-minute relayed match drops (`TURN 438` stale nonce refresh), TLS 1.3 `NewSessionTicket` idle-connection draining on Cloudflare, 3-server STUN fast completion (300 ms grace once 2 distinct IPs reply, eliminating 7.25 s stalls), DNS cache invalidation on network/TLS faults, OLED-safe movie keep-awake watchdog (never dims during active cutscenes, releases on pause/loop/stall), and 500 MHz overclock detection alignment.

### Compatibility & Drop-In Upgrade
- **100% `2.0 ↔ 2.0.1 ↔ 2.0.2 ↔ 2.1` Online & Local cross-compatibility.** Preserves the exact simulation and lockstep link fingerprint (`435ab3e9`) and server `MIN_APP_VERSION = 2.0.0`, so `2.0`–`2.1` consoles play seamlessly together online and over local Wi-Fi / Nearby play.
- **Clean `2.1` (`02.10`) drop-in update.** Installs directly over `2.0`–`2.0.2` via VPK or CBOC Vita Installer without touching your game files, saves, or settings.

## Version 2.0.2 — December 1, 2026

**Online Matchmaking reliability & live player activity update, plus PS TV multi-controller hardening and cutscene / Settings menu crash fixes — staying 100% Online & LAN compatible with 2.0 and 2.0.1.**

### Online Matchmaking Reliability & Live Activity Status
- **Live matchmaking status & player counts in-game and on the web.** The Ranked Match and Quick Play search screen now shows a live `MM:SS` search timer plus real-time activity counts (**players in queue**, **live matches**, and **recently active players**) alongside clear region/skill expansion status — and the Online hub and **[strikers.psvita.dev/leaderboard](https://strikers.psvita.dev/leaderboard)** now display live online activity at a glance so you always know whether opponents are searching.
- **No more silent ghost queues or endless hangs.** Fixed multiple matchmaking state-machine bugs that could leave players searching indefinitely:
  - Setting **No Mega Strikes** in Vita Settings no longer isolates Ranked / Quick Play players into an empty queue bucket (since Mega Strikes are always on in online ranked/quick matches).
  - Recovering from a paired-room join acknowledgment timeout now cleanly re-enters the queue instead of hanging on an expired match.
  - Cancelling a search now properly removes your queue ticket on the server, and re-entering matchmaking cleanly leaves any stale session instead of wedging.
  - Faster cross-region pairing (instant for Quick Play, 5 seconds for Ranked) with a wider Elo pairing window and a longer 15-second join-ack window to absorb brief Vita Wi-Fi hiccups.
  - Quick Play matches now auto-close their server room on completion instead of lingering as stale active rooms, and transient server/edge busy errors retry cleanly instead of silently failing.

### PlayStation TV & Multi-Controller Hardening
- **Rock-solid 2–4 player PS TV & handheld multi-controller support.** Fixed controller slot assignment stability (sticky player slots across brief reconnects), reliable port scanning across all Vita / PS TV ports, consistent per-epoch pad-presence and hot-plug reporting across all Wii remote APIs, clean vibration shutoff on reassignment, and `ds34vita` `L2`/`R2` trigger latching.
- **Multi-player pause & menu control polish.** Fixed Player 2 unpausing and pointer restoration on the pause/post-game menu, per-player shake-hold timers across all 4 slots, and automatic local-controller compaction when entering Online or LAN sessions.

### Cutscenes, Movies & Settings Menu Stability
- **Opening cutscenes & Settings crash fixes.** Fixed null-pointer crashes and input-lock leaks when skipping opening movies, rapidly opening/closing **VITA SETTINGS** or popups, backing out during stadium/scene cross-fades, or navigating screens with empty/uninitialized widgets across 15+ frontend screens.
- **Safe bounded text copies across menus & overlays.** Replaced unsafe fixed-buffer string copies with bounded copies across menus, HUD overlays, credits, and movie playback.

### Maintenance & Compatibility
- **Full `2.0 ↔ 2.0.1 ↔ 2.0.2` Online & Local cross-compatibility.** Keeps the exact same simulation and lockstep link fingerprint (`435ab3e9`) as `2.0` and `2.0.1`, so `2.0`, `2.0.1`, and `2.0.2` consoles connect seamlessly over Online and Local Wi-Fi / Nearby play.
- **Clean `2.0.2` version reporting & drop-in update.** Displays `02.02` (`2.0.2`) in LiveArea / VitaDB and installs directly over `2.0` or `2.0.1` without touching your game files, saves, or settings.

## Version 2.0.1 — November 27, 2026

**PlayStation TV & local multi-controller update — adding 2–4 player same-console multiplayer, DualShock 3/4 L2/R2 trigger bindings, per-player rumble, and live controller hot-plugging, while staying 100% Online & LAN compatible with 2.0.**

### 2–4 Player Same-Console Multiplayer (PS TV & Handheld)
- **Full 2–4 player local multiplayer on one console.** Play head-to-head or co-op on **PlayStation TV (PSTV)** with up to 4 paired DualShock 3 / DualShock 4 controllers — or on a **handheld PS Vita** with extra paired Bluetooth controllers (e.g. `MiniVitaTV`) — across Choose Sides, menus, matches, and Mega Saves.
- **Live controller hot-plugging & reconnection.** Turn on, pair, disconnect, or reconnect DualShock controllers 2–4 at any time (including mid-menu or on Choose Sides) and the game picks them up immediately without needing a restart.
- **DualShock 3 / DualShock 4 `L2`/`R2` trigger bindings & per-player rumble.** Maps `L1`/`R1` to Vita `L`/`R`, `L2` to `Select` (Cycle Item / Shakedown), and `R2` to `R` (Chip & Run / Mega Save block), with independent per-player DualShock 3/4 vibration (`sceCtrlSetActuator`; disable anytime with `MSC_RUMBLE=0`). Handheld Vita players using `ds34vita` also get `L2`/`R2` triggers and vibration on Player 1 with zero duplicate ghost Player 2.
- **Zero regressions for handheld Vita & Online/LAN.** Handheld Player 1 keeps the exact same input path (full compatibility with remap plugins like `reVita`), and extra local controllers automatically pause during Vita-to-Vita Online and LAN sessions so lockstep stays clean (`MSC_MULTIPAD=0` disables multi-controller mode).

### Maintenance & Compatibility
- **Full `2.0 ↔ 2.0.1` Online & Local cross-compatibility.** Keeps the exact same simulation and link fingerprint as 2.0, so 2.0 and 2.0.1 consoles connect seamlessly online and over local Wi-Fi / Nearby play.
- **CI & automated test suite fixes.** Resolved all automated host and 32-bit test suite regressions and added dedicated C++ unit tests for slot routing, `ds34vita` deduplication, `L2`/`R2` mapping, rumble gating, and controller hot-plugging.
- **Clean `2.0.1` version reporting.** Displays `02.01` (`2.0.1`) in LiveArea / VitaDB and installs cleanly right over 2.0 without touching your game files, saves, or settings.

## Version 2.0 — November 27, 2026

**Our biggest update yet — bringing smooth 60 fps gameplay with crisp dynamic resolution, the first-ever local and online multiplayer for Mario Strikers Charged on PS Vita, a complete stutter-free shader pack, automatic on-device artwork, Spanish & French support, and redesigned in-game settings.** *(Version 1.2 was shared briefly and withdrawn, so 2.0 includes every improvement from 1.2 along with months of new speed, visual, and stability work.)*

### Smooth 60 FPS & Crisp Dynamic Resolution
- **Smooth 60 fps with dynamic resolution up to native `960×544`.** **SMOOTH 60** is now the default: matches run cleanly at **60 fps** using a dynamic 3D resolution ladder that climbs up to full native **`960×544`** whenever GPU headroom allows while keeping the **HUD, menus, Title screen, and Mega Saves locked at full native `960×544`**. In the heaviest chaos it drops cleanly to a steady 30 fps (`60 → 30`) and climbs back to 60 fps once the action clears. Prefer max sharpness everywhere? Pick **30 LOCKED** anytime in **VITA SETTINGS** for locked 30 fps at **full native `960×544` with `2× MSAA`**.
- **Complete full-game shader pack (4,281 shaders).** Prebuilt on a real PS Vita across all 17 stadiums, all 12 captains, all 11 power-ups, menus, character select, tackles, goals, replays, Mega Strikes, and Mega Saves — virtually eliminating mid-match shader compile freezes while keeping startup warm-up quick (~1.2 s).
- **Razor-sharp Mega Strikes, Mega Saves & Title screens.** Mega Strikes run smoothly without distracting mid-scene resolution jumps, while Mega Save gloves, balls, and the Title / Game Start screen stay crisp at full native **960×544**.
- **Pipeline Central & The Dump overhauled.** Pipeline Central runs much smoother with a tuned reflective floor and mist profile, while The Dump's rain, shadow flicker, kickoff hitch, and 30-fps recovery edge cases are fixed.
- **Faster from top to bottom.** Rebuilt with profile-guided Vita optimizations for extra 60 fps headroom, automatic high-performance Vita clock tuning, and keep-awake protection so the screen never dims mid-match or during loading.
- **Recommended optional plug-ins for maximum 60 fps.** Works great with zero plug-ins, and **automatically supports [CapUnlocker](https://github.com/GrapheneCt/CapUnlocker)** (unlocks the Vita's 4th CPU core for extra headroom with zero configuration) and **[PSVshell](https://github.com/Electry/PSVshell) / [PSVshellPlus](https://github.com/GrapheneCt/PSVshellPlus)** (`500 MHz` CPU / `222 MHz` GPU & bus overclock — automatically detected and preserved). See [Optional Plug-ins](docs/PLUGINS.md) for details.

### First-Ever Online & Local Multiplayer on PS Vita *(Beta)*
- **Play online with friends or rivals.** Create a private room and share a short invite code, jump straight into unranked **PLAY WITH ANYONE**, or climb the season and daily leaderboards in **RANKED MATCH** (live web rankings at **[strikers.psvita.dev/leaderboard](https://strikers.psvita.dev/leaderboard)**).
- **Local multiplayer anywhere.** Play another Vita head-to-head over **Same Wi-Fi** or **Nearby** local play.
- **Smoother connections & clearer status.** Improved Vita network compatibility, clearer online name feedback, a live **"Waiting for the other player..."** timer during hiccups, instant cleanup when a partner disconnects, and built-in **REPORT A PROBLEM** and **ONLINE ACCOUNT** management.
- *Note: Multiplayer is marked **Beta** while two-Vita field testing continues. Version 2.0 uses an updated link protocol — update both Vitas to connect.*

### One App, Automatic Artwork & Redesigned In-Game Settings
- **Clean in-game VITA SETTINGS.** Pause any match and choose **VITA SETTINGS**, or open **OPTIONS > VITA SETTINGS** from the main menu — five tidy pages with plain-English help, **RESET TO DEFAULTS**, and **ONLINE ACCOUNT**. No separate Settings download or extra LiveArea tile needed; hold **L + R** at launch for **SAFE START** if a setting ever prevents boot.
- **Automatic first-boot loading screen, LiveArea & Home bubble.** On first launch, the game automatically builds its own *Mario Strikers Charged* loading screen, Mario vs. Bowser LiveArea background, fiery START gate, launch splash, and circular Home screen bubble straight from your own disc files on your Vita — with zero copyrighted art bundled in the download and without ever overwriting custom artwork. *(LiveArea and loading screen appear immediately; on manual VPK installs, reboot your Vita once to refresh the Home bubble, or use CBOC Vita Installer to brand before install. Offline `tools/brand-from-disc.py` is still included too.)*
- **Natural game progression.** Unlock All now defaults to OFF so you can earn trophies and stadiums normally (or toggle it back on anytime in VITA SETTINGS), and all locked stadiums work cleanly.
- **Clean `2.0` version reporting.** Displays `02.00` (`2.0`) properly on the Vita system and VitaDB.

### Play in English, Español & Français
- Switch to **Spanish** or **French** in **VITA SETTINGS** and everything switches together: the North American disc's own game text plus every Vita Settings page, control guide, loading screen, error screen, and online menu.

### Stability, Saves & Under-the-Hood Polish
- **Crash-safe saves & cleaner I/O.** Saves, settings, and online account files now write safely with automatic backup and damaged-save recovery (`Strikers2.bad`), alongside full multi-thread file protection.
- **More resilient matches, movies & sleep/resume.** Prevents out-of-memory crashes (`C2-12828-1`) during heavy stadium intros, automatically falls back to software decoding if the Vita's hardware video decoder stalls during a cutscene, and recovers audio cleanly after long frames or suspend/resume.
- **Drop-in update.** Install 2.0 right over 1.0 or 1.1 — your disc files, saves, and settings stay intact, and older shader caches migrate automatically on first boot.

For developer notes and build provenance, see [Technical Notes](docs/TECHNICAL.md) and [Source Record](docs/SOURCE.md).

## Version 1.1 — October 24, 2026

The performance update.

**Smoother play**
- Matches run at up to 60 fps. The Frame Rate setting is now **AUTO** by
  default: 60 when the Vita can keep up, a smooth 30 when it can't. Prefer a
  locked 30? Choose **30 FPS** in Settings.
- Mega Strikes run at a steady 30 fps at full resolution (about 15 fps
  before). Their glowing haze is drawn at a lower resolution and blended over
  the sharp, full-size scene.
- Snappier controls: a third less delay from button to screen, about a
  tenth of a second in normal play. Stick and touch respond faster in Mega
  Saves and other heavy scenes too.
- The picture size adapts to the load: effects soften first and the scene
  only slightly, so the frame rate holds without the game looking rough.
- Fewer hitches from those size changes: they now happen at the cuts into
  and out of a Mega Strike, not a few seconds into play, and a size used
  recently is switched back to quickly.

**Better picture**
- A light sharpening filter is on by default (Settings > Sharpness: SMOOTH).
  OFF, CRISP and CRISP+ are still there.
- SMOOTH also softens jagged character outlines, at almost no cost.
- Optional HD characters and ball: sharper faces, kits and ball in close-ups
  (Mega Strikes, celebrations, menus), made on your computer from your own
  game files with `tools/hdtex` and copied to `ux0:data/mscharged/hdtex.pack`.
  In normal play the game draws the same detail as before, so it costs no
  frame rate.
- When there's time to spare, the game is drawn above native resolution for
  cleaner edges.
- New optional **Distant Textures** setting for sharper ground and walls at an
  angle (experimental, off by default).

**Controls and gameplay**
- Tap anywhere on the title screen to start.
- All seven camera zoom levels are on the Options > Visual slider.
- The CPU plays just as well when your camera is zoomed in close.
- Quick screen taps are never missed, and button presses are never lost or
  repeated after a system pop-up.
- The stick moves the glove three times faster in Mega Saves by default, so
  you can reach the far side of the goal in time (Settings > Mega Save Speed:
  3x, 4x, 2x or ORIGINAL). Optional rear-touch aiming is in Settings too.

**Under the hood**
- Fixed a crash when starting a match after the picture size had changed a
  few times: unused graphics buffers are now freed, and the game only draws a
  larger picture when there is graphics memory to spare.
- Mega Strikes no longer drop to a low resolution when that would not make
  them any faster.
- More of the game's graphics come prebuilt, so a goal replay no longer stops
  for a loading bar the first time.
- Fixed new graphics effects never being built on the console (a fault in
  the shader cache code), which kept the sharpening and the lighter Mega
  Strike glow from switching on.
- More reliable shader cache and graphics memory recovery.
- Faster texture uploads and less background CPU use.
- The game's 3D models are rebuilt less often after loading screens and
  pauses.
- Players' faces in celebrations, replays and cut-scenes are skinned on the
  graphics chip like the rest of the body, so those scenes give the CPU less
  to do.

Technical details for developers are in
[Technical Notes](docs/TECHNICAL.md#version-11-changes).

## Version 1.0 — October 2026

The first public release of the native PS Vita port, and the updates that followed it in its first week.

**Launch**
- First public release of the native PS Vita port.

**Easier setup (October 18)**
- Simple copy-and-install steps, with Dolphin extraction instructions.
- Optional one-command game preparation helper.
- Full source, build instructions and license notices.

**Movies and a quieter start (October 19)**
- Smoother intro and stadium-preview movies with their audio intact.
- Faster start-up with no debug output.

**Settings in the LiveArea (October 19)**
- Open Settings from the LiveArea while the game is running, then jump back
  into your match.
- Save changes for next launch, or apply them now with Save and Restart.
- The game pauses while Settings is open.
