# Source Record

Versions are plain numbers: the game's `APP_VER` is `02.20` for 2.2, `cboc-release.json` says `"version": "2.2"`,
and the release is tagged `v2.2`. Every release is one VPK, `Strikers-Charged-Vita.vpk`, with Settings inside the
game (the in-game Settings screen, opened from the pause menu's VITA SETTINGS or OPTIONS > VITA SETTINGS, title ID `MSCN00003`).

## Version 2.2 (`strikers-v2.2`)

| Item | Value |
| --- | --- |
| Package | `Strikers-Charged-Vita.vpk` (`8,940,887 B`) |
| Title ID | `MSCN00003` (same app as every earlier release; installs as an update) |
| `APP_VER` | `02.20` |
| Executable SHA-256 | `b9df505a70f4ad5a4273384da09567b4e95e862bc901ab441f79434149f6bd44` |
| VPK SHA-256 | `9bd3efbae4d242270270744303f3f69e2e80b004e0c92e8009435de52a6f0dcc` |
| Shader pack | `shadercache/dec22718.pack` (`1,516` compiled retail-Vita shaders, `1,861,824 B`, `8620d29b...`) + `vgx_shaderlist.bin` (`544,512 B`, `fa858d39...`) |
| Player build flags | `NP_PLAYER=1 NP_LOGGING=0 NP_APP_VER=02.20 NP_ONLINE_APP_VERSION=2.2.0 NP_BUILD_ID=20261220v22final4 NP_LINK_BUILD_ID=2.0.0 LTO=thin VGX_LTO=thin NP_PGO_ALL=1 NP_MTX_LTO=1 NP_ORDER=order-rel-v22.ld`, ThinLTO `-O2` + fresh 5-route real-Vita PGO (`19,324` fns, `1,630` VGX fns) + `DEBUG=-g0` |
| Toolchain | VitaSDK GCC 15.2.0, Clang 18.1.3 |

2.2 raises the Smooth 60 resolution floor from `728×512` to native-544p **`800×544`** (starting live play at `960×544` Direct Display with `PROBEAT=1.40` / `LATEAT=1.45` and `MSC_LOCK60_FASTGRACE=1`), adds full-stack `VGX_LTO=thin` + 5-route Vita PGO + `order-rel-v22.ld` (`1,698/1,698`, `−41%` hot TLB pages), an O(1) boundary-tag TLSF `MemoryAllocator`, `NP_CUT_WARBLE` (`MSC_STADIUM_CUT=21337`), compacted FP16 TEV shaders (`FS_REGS`, `FS_ATEARLY`, `FS_ATFAST=2`, `FS_TEXREUSE`, `FS_ADEAD`, `FS_NOCOLOR`, `PAL32`, `VS_NOBRANCH=2`), frame-fenced `libvitaGL` uniform pool rollover + synchronous `sceGxmTransferFinish()` mipmap flush + opt-in `vgl_dcache_flush()` (`MSC_VITA_KUBRIDGE_FLUSH=0`), single-player pacing (`MSC_LOCK60_DEADLINE_RET`, `MSC_SIM_EXACT`, `MSC_SPIKE_ABSORB` with level-shift adaptation, strictly gated off in Online/LAN), Mbed TLS `3.6.8` (CVE-2026-115490 / CVE-2026-93843) with `MSC_NET_PACE_HINTS=1`, stock 3-core Vita threading fixes, sleep/resume clock/audio/HTTPS/stdio hardening, and `uma0:data/mscharged/game` fallback storage.
It preserves `2.0`–`2.1`'s simulation rules and lockstep link fingerprint (`435ab3e9` via `NP_LINK_BUILD_ID=2.0.0`) so `2.0`, `2.0.1`, `2.0.2`, `2.1`, and `2.2` consoles remain cross-compatible over Online and Local Wi-Fi / Nearby play (verified with automated lockstep tests; two-Vita field testing ongoing).
Retail PS Vita Post-PGO benchmarks and `960×544` visual verification captures are recorded in [BENCHMARKS-v2.2.md](BENCHMARKS-v2.2.md).

## Version 2.1 (`strikers-v2.1`)

| Item | Value |
| --- | --- |
| Package | `Strikers-Charged-Vita.vpk` |
| Title ID | `MSCN00003` (same app as every earlier release; installs as an update) |
| `APP_VER` | `02.10` |
| Executable SHA-256 | `ec4c76014a93801961af4a95be1c9373ac59fa503a7cd255f875ae3034bc9998` |
| VPK SHA-256 | `35e62082a569d8b2bb0b3225cfcba90adc0aecc8398e9446ddc14eb87546f83e` |
| Shader pack | `shadercache/dec22718.pack` (1,307 compiled retail-Vita shaders, `5ad43489...`) + `vgx_shaderlist.bin` (`curated-v21`: 266,860 B) |
| Player build flags | `NP_PLAYER=1 NP_LOGGING=0 NP_APP_VER=02.10 NP_ONLINE_APP_VERSION=2.1.0 NP_BUILD_ID=1edcaa37b8b3d269 NP_LINK_BUILD_ID=2.0.0 NP_PGO_ALL=1 NP_MTX_LTO=1 NP_ORDER=order-rel-v21.ld`, ThinLTO `-O2` + clean ARMv7 NEON PGO + `--strip-debug` |
| Toolchain | VitaSDK GCC 15.2.0, Clang 18.1.3 |

2.1 delivers native `960×544` Direct Display zero-blit presentation (`VP28_DIRECT_DISPLAY`), hardware `DF32M_S8` stencil shadow volumes, broad FP16 SGX543 TEV shaders (`MSC_VGX_FS_HALF=3`), `TEV_CANON=2`, cached vertex fog (`FogLinearCached`, `-2.54 ms` Core 2 FE), zero-DMB single-publish fast TLS & NEON (`0 dmb` verified in ELF), full-program PGO + `NP_MTX_LTO=1` + `NP_ORDER` (`1,315/1,315` matched), native in-game live online player counts (EN/ES/FR) with one-press `△` queue switching (`DELETE /v1/ranked/queue?switch=1`), TURN 438 / TLS 1.3 / 3-server STUN / OLED movie keep-awake fixes, and a slimmed 8.6 MB VPK (`eboot.bin` debug-stripped from 38 MB to 18.6 MB).
It preserves `2.0`–`2.0.2`'s exact simulation and lockstep link fingerprint (`435ab3e9` via `NP_LINK_BUILD_ID=2.0.0`) so `2.0`, `2.0.1`, `2.0.2`, and `2.1` consoles remain 100% cross-compatible over Online and Local Wi-Fi / Nearby play.
Full retail PS Vita head-to-head A/B benchmarks (`v2.0.2` vs `v2.1` across Pipeline Central, The Vice, and The Dump) are recorded in [BENCHMARKS-v2.1.md](BENCHMARKS-v2.1.md).

## Version 2.0.2 (`strikers-v2.0.2`)

| Item | Value |
| --- | --- |
| Package | `Strikers-Charged-Vita.vpk` |
| Title ID | `MSCN00003` (same app as every earlier release; installs as an update) |
| `APP_VER` | `02.02` |
| Executable SHA-256 | `9d69958b9e59ba590378c0c11c1f899a3d4c97f7189977129b40a65f8ccc54f5` |
| VPK SHA-256 | `7007a0133ddd89532a5457a75560568c1873378f4ae12c8a6c560f73a36683d5` |
| Shader pack | `shadercache/874a13e0.pack` (4,281 compiled Vita shaders, `b3db86d9...`) + `vgx_shaderlist.bin` (`core33`: 830 marked boot programs, 238 `pal60` keys, `cc908e50...`) |
| Player build flags | `NP_PLAYER=1 NP_LOGGING=0 NP_APP_VER=02.02 NP_BUILD_ID=d3eabe5f5305c345 NP_LINK_BUILD_ID=2.0.0 NP_PGO_ALL=1`, ThinLTO `-O2` + rebased `pgo-int34-prod.profdata` ARMv7 NEON PGO |
| Toolchain | VitaSDK GCC 15.2.0, Clang 18.1.3 |

2.0.2 fixes online matchmaking reliability bugs (ghost queue tickets, `No Mega Strikes` queue isolation, join-ack hangs, Quick Play room cleanup, faster cross-region & wider-Elo pairing, transient edge-busy retries) and adds live in-game and web leaderboard player activity counts (`MM:SS` timer, players in queue, live matches, recently active), hardens PS TV / 2–4P local multi-controller slot routing, hot-plugging, rumble shutoff, and Player 2 pause/menu handling, and hardens opening cutscenes, movies, `VITA SETTINGS`, and frontend screens against null-pointer crashes and input-lock leaks.
It preserves `2.0` / `2.0.1`'s exact simulation and lockstep link fingerprint (`435ab3e9` via `NP_LINK_BUILD_ID=2.0.0`) so `2.0`, `2.0.1`, and `2.0.2` consoles remain 100% cross-compatible over Online and Local Wi-Fi / Nearby play.
Rebuilt cleanly in a fresh build root with rebased `pgo-int34-prod.profdata` (`0.0159%` new profile drift across 30 menu/cutscene/network functions, zero hot gameplay/render drift) and repacked with `tools/repack-release.py --app-version 02.02 --shadercache <pack33>`.
`appUpdateFrom` includes the `2.0.1` (`830a8cf9...`), `2.0` (`d7bcec2f...`), and `1.1` (`8d58eea7...`) executables so updating preserves game files, saves, and settings.

Verification for this release: server core + Miniflare Worker suite (`524/524`), C++ online/DWC/net/LAN suites (`2,322+` checks), full host & 32-bit CI suites (`tests/`, `native/platform/sdk` `host32` + `PLATFAKE=1`, all 6 `native/platform/vita/tests` settings suites, `verify_vpk.py`, `public_scan.py`), ELF symbol/guard/weak-symbol checks (`check-image-weak.py`), and byte-for-byte `pack33` shader pack verification.

## Version 2.0.1 (`strikers-v2.0.1`)

| Item | Value |
| --- | --- |
| Package | `Strikers-Charged-Vita.vpk` |
| Title ID | `MSCN00003` (same app as every earlier release; installs as an update) |
| `APP_VER` | `02.01` |
| Executable SHA-256 | `830a8cf90e2463ed28d562825b6e38a1e9754d66480d08d0887f4622d4303ccd` |
| VPK SHA-256 | `ba5c6874c164cb9d34950f8ad0c855cc048b50514a7e42c7dd2ae011a7cfe128` |
| Shader pack | `shadercache/874a13e0.pack` (4,281 compiled Vita shaders) + `vgx_shaderlist.bin` (`core33`: 830 marked boot programs, 238 `pal60` keys) |
| Player build flags | `NP_PLAYER=1 NP_LOGGING=0 NP_APP_VER=02.01 NP_BUILD_ID=d3eabe5f5305c345 NP_PGO_ALL=1`, ThinLTO `-O2` + ARMv7 NEON PGO |
| Toolchain | VitaSDK GCC 15.2.0, Clang 18.1.3 |

2.0.1 adds 2–4 player same-console local multiplayer on PlayStation TV and handheld Vita with extra paired Bluetooth controllers (e.g. `MiniVitaTV`), DualShock 3/4 `L2`/`R2` trigger bindings, per-player rumble (`sceCtrlSetActuator`), live controller hot-plugging/reconnection, and full CI test suite fixes.
It preserves `2.0`'s exact simulation and `NP_BUILD_ID=d3eabe5f5305c345` link fingerprint so `2.0` and `2.0.1` consoles remain 100% cross-compatible over Online and Local Wi-Fi / Nearby play.
The package was made with `tools/repack-release.py --app-version 02.01 --shadercache <pack33>`.
`appUpdateFrom` includes the 2.0 (`d7bcec2f...`) and 1.1 (`8d58eea7...`) executables so updating preserves game files, saves, and settings.

Verification for this release: full host & 32-bit CI suites (`tests/`, `tests/test_multipad_cpp.py`, `native/platform/sdk` `host32` + `PLATFAKE=1`, `capture_lifecycle`, `shader_forms`, settings & runtime suites, `verify_vpk.py`, `public_scan.py`), ELF symbol/hook verification (`check_elf_hooks.py`), and physical PS Vita installation, read-back SHA-256 verification, and clean boot/settings testing.

## Version 2.0 (`strikers-v2.0`)

| Item | Value |
| --- | --- |
| Package | `Strikers-Charged-Vita.vpk` |
| Title ID | `MSCN00003` (same app as every earlier release; installs as an update) |
| `APP_VER` | `02.00` |
| Executable SHA-256 | `d7bcec2fbab91f232586e453c45462bce27bf1b24c8cdc19562f6d138fe280f7` |
| VPK SHA-256 | `4d7793aa583f38a30c09c4278e0f48c1a5a393c669add18239e257c1fbfc743f` |
| Shader pack | `shadercache/874a13e0.pack` (4,281 compiled Vita shaders) + `vgx_shaderlist.bin` (`core33`: 830 marked boot programs, 238 `pal60` keys) |
| Player build flags | `NP_PLAYER=1 NP_LOGGING=0 NP_APP_VER=02.00 NP_PGO_ALL=1`, ThinLTO `-O2` + fresh ARMv7 NEON PGO |
| Toolchain | VitaSDK GCC 15.2.0, Clang 18.1.3 |

2.0 is the major release that follows 1.1. 1.2 was distributed briefly and then withdrawn, so 2.0 carries both:
the 1.2 changes (the Settings pages, online play beta, the adaptive picture work, the third-party notices) and the
2.0 smoothness work, full-game shader pack (`pack33`), fresh ARMv7 NEON PGO profile, Mega Strike fixes, and Spanish and French for the port's own menus and messages.
The package was made with `tools/repack-release.py --app-version 02.00 --shadercache <pack33>` with LiveArea `template.xml` upgraded to `content-rev="5"` (no Settings tile).
`appUpdateFrom` lists the 1.1 executable (`8d58eea7...`), so 1.1 updates in place while preserving game files, saves and settings.

Verification for this release: host tests (`tests/`, including `test_livearea_art_cpp.py` and `test_bootart_cpp.py`, SDK unit tests, native settings & runtime suites, `verify_vpk.py`, `public_scan.py`),
Vita3K runs, and physical PS Vita installation, read-back SHA-256 verification, first-boot on-device loading screen (`vita_bootart.cpp`) and LiveArea/bubble (`vita_livearea_art.cpp`) generation, full-game shader compilation & warm-up, Mega Strike/Save A/B testing, and live playtesting.

## Version 1.1 (`strikers-v1.1`)

| Item | Value |
| --- | --- |
| Package | `Strikers-Charged-Vita.vpk` |
| Title ID | `MSCN00003` (same app as earlier releases; installs as an update) |
| Executable SHA-256 | `8d58eea7fa849a1220902efe6732e300446c5c6b859e353c1f0c70fdc44d599d` |
| VPK SHA-256 | `1854ef4b163aace32b10b70a86a289c5e137802cf34b71569ac83a1b9595218f` |
| Player build flags | `NP_PLAYER=1 NP_LOGGING=0`, ThinLTO `-O2` |
| Toolchain | VitaSDK GCC 15.2.0, Clang 18.1.3 |

The executable was built from this tree with the command in
[Building](BUILDING.md). The package was made with
`tools/repack-release.py` from the previous release's VPK, so the startup
shader cache, LiveArea images and `param.sfo` are byte-identical to
the October 19, 2026 update of 1.0. Only `eboot.bin` and `licenses/` come from the
new build.

The source is the previous release plus the performance-test line developed on
18-23 Oct (shader cache, allocation recovery, input, diagnostics), the Mega
Saves, title-touch, zoom-slider and AI-visibility changes, dynamic resolution,
low-resolution effects, the AUTO frame rate, the adaptive GPU queue and the
build-time switch for the GPU-call diagnostics. The commit history shows each step.
[SOURCE-MANIFEST.json](SOURCE-MANIFEST.json) lists every source file with
its hash.

Verification for this release: host tests (`tests/` and the SDK unit tests),
Vita3K runs of start-up, menus, the Strikers 101 Mega Saves lesson and
Options > Visual, and desktop-harness runs of menus, a match and Mega Saves for
the rendering and frame-rate changes. It had **not** been run on a physical Vita
before release.

## Version 1.0 and its October updates

| Item | Value |
| --- | --- |
| Package | One VPK of the same app, `MSCN00003` (published then under a dated file name; from 1.1 on it is `Strikers-Charged-Vita.vpk`). The Settings update added the LiveArea Settings button to the game itself |
| Executable SHA-256 (October 19 update) | `0243f69693d1fc72b0629558c68d6eac990ca7a39d29f2c84c6f3d56ce7143a4` |
| VPK SHA-256 (October 19 update) | `43543e5bce2f162f6678bc2baacbdcbeb03a4593493c0e401a5ad6534623400a` |

That executable was installed on a physical Vita through a guarded
executable-only update and read back. Saves and settings were preserved, and
LiveArea Settings opened, returned and reopened. Its source is the commit history
up to October 19, 2026.
