# VitaDB Submission Text

Plain text for the VitaDB listing of Mario Strikers Charged. Copy the fields below into the submission form; nothing else is needed.
It was prepared for the 2.0 submission and updated for 2.2: the version is a plain number and there is one VPK.

## Fields

**Name:** Mario Strikers Charged

**Version:** 2.2

**Title ID:** MSCN00003

**Type:** Port (native)

**Download:** https://github.com/CBOC-Vita-Lab/strikers-charged-vita/releases/latest/download/Strikers-Charged-Vita.vpk

**Source:** https://github.com/CBOC-Vita-Lab/strikers-charged-vita

**Data files:** none included. The game needs the player's own Wii disc (USA, Rev 1, R4QE01 — ISO, RVZ, or WBFS), extracted with Dolphin and copied to `ux0:data/mscharged/game/` (or `uma0:data/mscharged/game/`). Instructions: https://github.com/CBOC-Vita-Lab/strikers-charged-vita/blob/main/MANUAL-INSTALL.md

**Requirements:** `libshacccg.suprx` in `ur0:data/` (or `ur0:data/external/`; run ShaRKBR33D on your Vita to extract it if missing); about 3 GB free.

## Short description

A native PS Vita port of the Wii football game Mario Strikers Charged: the game's own code rebuilt for the Vita, with a new renderer
for its graphics chip. Not an emulator. Requires your own copy of the game.

## Long description

Mario Strikers Charged runs natively on the PS Vita: the five-a-side football, the stadiums, the Mega Strikes and the captains, rebuilt
from the game's code for the Vita's processor and drawn by a renderer written for its graphics chip.

- Matches at up to 60 fps with adaptive 3D resolution (800x544 to native 960x544 Direct Display) and a locked-30 native 960x544 + 2x MSAA option.
- Online play (Beta) with friends by invite code, Quick Play, Ranked matches and leaderboards, plus local play over Same Wi-Fi or Nearby.
- English, Spanish and French.
- Settings inside the game: pause a match and pick VITA SETTINGS (or OPTIONS > VITA SETTINGS in the main menu), then return to your match.
- Modern and Classic control layouts, touch and rear-touch options, and 2-4 player same-console PS TV / Bluetooth controller support (lightly tested).

You need your own Mario Strikers Charged disc (Wii, USA, Rev 1). No game data is included.

Unofficial fan project, not affiliated with Nintendo or Sony.

## Changelog for this version

Version 2.2: Smoother heavy stadiums (The Dump 34.4 -> 50.3 fps median, The Vice 43.7 -> 53.8 fps at 100% 960x544, Pipeline Central 59.1 fps, Lava Pit & Sand Tomb ~32 -> 59+ fps in short runs), a sharper minimum 3D resolution in Smooth 60 (now never below 800x544 instead of 728x512, starting matches at full native 960x544), a rebuilt precompiled shader pack (1,516 retail-Vita shaders for fewer first-time stutters), better recovery after sleep, improved stock 3-core Vita and uma0: storage support, updated TLS security (Mbed TLS 3.6.8), and a drop-in update that keeps your saves, settings, and game files. In Smooth 60 live play, Lava Pit and Sand Tomb omit the heat-shimmer ripple for smoother frame rates (restored in 30 LOCKED). Online and Same Wi-Fi/Nearby play stays compatible with 2.0, 2.0.1, 2.0.2, and 2.1. Full notes: https://github.com/CBOC-Vita-Lab/strikers-charged-vita/blob/main/CHANGELOG.md

## Checklist before sending

- The release `v2.2` exists, its `Strikers-Charged-Vita.vpk` installs over 2.1, and `sce_sys/param.sfo` reads `APP_VER 02.20`.
- The release has one VPK and the install ZIP; no settings or test package is attached.
- The CHANGELOG's top heading reads `## Version 2.2 — <date>`.
- All retail-Vita benchmark figures in `README.md`, `CHANGELOG.md`, `KNOWN-ISSUES.md`, and `docs/BENCHMARKS-v2.2.md` are verified from the final build.
