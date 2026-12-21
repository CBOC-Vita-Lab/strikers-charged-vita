# Mario Strikers Charged PS Vita — v2.1 vs v2.2 Retail Hardware A/B Benchmarks

All measurements below were captured on the **same retail PlayStation Vita** with **optional performance plug-ins enabled** (`CapUnlocker` 4th core enabled, `PSVshellPlus` max clocks `483–491 MHz` ARM / `222 MHz` GPU / `222 MHz` bus / `166 MHz` xbar, out-of-the-box **Smooth 60** defaults, `NP_LOGGING=1`, OLED off). No runs at stock clocks (444 MHz, 3 cores, no plug-ins) are included here: the game starts and plays without plug-ins, but a stock Vita can be slower in the heaviest stadiums.

> **Build note:** All `v2.2` measurements below were captured directly from the isolated `NP_LOGGING=1` telemetry build of the final `v2.2` source tree (matching production `20261220v22final4`, zero shot flags during benchmark runs).

## Builds Tested

| Arm | Source / Release | Shader Pack | Layout / Toolchain |
|---|---|---|---|
| **Arm A (`v2.1`)** | `v2.1` release tree (`a7918ad71659`) | `dec22718.pack` (`1,307` shaders) | Clang 18 ThinLTO + PGO (`NP_PGO_ALL=1`) + `NP_MTX_LTO=1` + `order-rel-v21.ld` (`1,315/1,315`) |
| **Arm B (`v2.2`)** | `v2.2` release (`20261220v22final4`) | `dec22718.pack` (`1,516` retail-Vita shaders; `1,513` during sweep + `3` Vice misses merged) | Clang 18 ThinLTO (`LTO=thin VGX_LTO=thin`) + 5-route real-Vita PGO (`19,324` fns, `1,630` VGX internal fns) + `order-rel-v22.ld` (`1,698/1,698`, 90% hot code compressed `41 → 24` 64-KiB TLB pages, `−41%`) |

---

## Head-to-Head Results (`v2.1` vs `v2.2`)

### 1. The Dump (`fb-dump.txt`) — Heaviest Storm / Rain Stadium (`3×` Run Median)

| Metric | `v2.1` (`728×512` floor) | `v2.2` Smooth 60 (`800×544` floor, 3× median) | `v2.2` Native `960×544` Only (`NATIVE 60`) |
|---|---|---|---|
| **3D Resolution Floor / Top** | `728×512` → `960×544` | **`800×544` (`544p`) → `960×544` Direct** | `960×544` Direct (`100.0%`) |
| **Live Play Average FPS** | `34.35 FPS` (`2,694` frames) | **`50.26 FPS`** *(3 runs: `51.30 / 50.26 / 49.91`, `3,624–3,859` f)* | **`48.26 FPS`** (`3,635` frames) |
| **Peak / Steady 60 Hz Windows** | `54.16 FPS` | **`58.77–59.55 FPS`** | **`59.54 FPS`** |
| **Frames `>33.3 ms`** | `37.3%` (`1,005/2,694`) | **`8.6%`** *(runs: `8.0% / 8.6% / 9.6%`)* | **`11.4%`** (`413/3,635`) |
| **Native `960×544` Direct Display** | `17.3%` (`491/2,845`) | `14.6%` *(runs: `14.6% / 5.5% / 18.3%`; `25.3%` in A/B)* | **`100.0%`** (`3,561/3,561`) |
| **Open-Play `game / fe / be / gpu`** | `— / 12.50 / 14.95* / 17.80 ms` | **`12.02 / 11.78 / 6.90 / 15.72 ms`** *(median across 3 runs)* | **`11.42 / 11.05 / 6.08 / 16.22 ms`** |
| **Mid-Match Shader Compiles** | `3` distinct *(merged into v2.1 pack)* | **`0`** (`0/534`, `0/534`, `0/530`) | **`0`** (`0/528`) |

> **Resolution floor note:** On The Dump, Smooth 60 (which stops at `800×544` instead of `728×512`) and `NATIVE 60` (`960×544` everywhere) show run-to-run variation depending on rain and Mega Strike events. Players who prefer `960×544` everywhere can pick **NATIVE 60** in **VITA SETTINGS > FRAME RATE**. (`*` Note: `v2.1` BE `14.95 ms` was total BE incl. swap wait; `v2.2` BE `6.08–6.90 ms` is `[late]` render-thread CPU ms.)

---

### 2. The Vice (`fb-tour.txt`) — Full Multi-Period Match

| Metric | `v2.1` (`3` Mega Strikes) | `v2.2` Final (`PROBEAT=1.40 / LATEAT=1.45`) |
|---|---|---|
| **Live Play Average FPS** | `43.65 FPS` (`3,420` frames) | **`53.75 FPS`** (`5,108` frames; `14/17` windows at `58.8–59.9 FPS`) |
| **Peak 300-Frame Window** | `59.15 FPS` | **`59.94 FPS`** |
| **Frames `>33.3 ms`** | `18.7%` (`640/3,420`) | **`5.9%`** (`299/5,108`) |
| **Native `960×544` Direct Display** | `33.5%` (`1,186/3,540`) | **`100.0%`** (`4,914/4,914`) |
| **Open-Play `game / fe / be / gpu`** | `11.45 / 10.64 / 15.10* / 13.11 ms` | **`10.81 / 10.07 / 5.64 / 10.65 ms`** |
| **Mid-Match Shader Compiles** | `0` (`632/632`) | `2` during sweep *(3 `.gxp` merged into final `1,516`-shader pack)* |

---

### 3. Pipeline Central (`fb-pipe.txt`) — Heavy Perspective-Fog & Reflective Stadium

| Metric | `v2.1` | `v2.2` |
|---|---|---|
| **3D Resolution & Direct Display** | `960×544` Direct (`100.0%`, `1,103/1,103`) | **`960×544` Direct (`100.0%`, `1,116/1,116`)** |
| **Live Play Average / Peak FPS** | `58.55 / 59.94 FPS` | **`59.11 / 59.74 FPS`** (`0.5%` frames `>33.3 ms`, `7/1,348`) |
| **Open-Play Core 0 `game` Mean** | `11.07 ms` | `11.75 ms` *(open-play `[late]` windows; `9.98 ms` overall)* |
| **Open-Play Core 2 `fe` Mean** | `9.32 ms` | **`9.15 ms`** *(open-play `[late]` windows)* |
| **Open-Play Core 1 `be` CPU** | `5.60 ms` (`13.43 ms` total) | `6.43 ms` *(open-play `[late]` windows)* |
| **Core Utilization (`C0/C1/C2/C3`)** | `65% / 72% / 64% / 5%` | **`66% / 74% / 10% / 19%`** *(frame 2400 10.2 s open-play window)* |
| **Open-Play GPU Mean** | `12.00 ms` | `13.10 ms` *(open-play `[late]` windows; `11.96 ms` overall)* |
| **Mid-Match Shader Compiles** | `0` (`631/631`) | **`0`** (`0/483`) |

---

### 4. Heavy Stadium Sweep (`v2.2`, `1,516`-Shader Pack)

> **Note on short test runs:** Each scripted heavy-stadium sweep covers the opening seconds of live play (~340 live frames: one 300-frame `[frame-timing]` window plus a short tail window), so these represent short-run opening averages rather than full multi-minute match averages. Only 7 of 17 stadiums were benchmarked directly.

| Stadium | Pre-`v2.2` Heavy Baseline | `v2.2` Live Avg FPS (Short Run) | Full 300-Frame Window | `>33 ms` Frames | Native `960×544` Direct Display | Mid-Match Shader Compiles |
|---|---|---:|---:|---:|---:|---:|
| **Lava Pit** (`hv-st07-lavapit.txt`) | `32.85 FPS` (`728×512`, `20–22 ms` GPU) | **`59.76 FPS`** | **`59.71 FPS`** | **`0.3%`** (`1/341`) | **`82.1%`** (`353/430`) | **`0`** (`0/490`) |
| **Sand Tomb** (`hv-st15-sandtomb.txt`) | `31.75 FPS` (`728×512`, `25.1 ms` GPU) | **`59.07 FPS`** | **`58.81 FPS`** | **`0.6%`** (`2/341`) | **`100.0%`** (`348/348`) | **`0`** (`0/508`) |
| **Crystal Canyon** (`hv-st03-crystalcanyon.txt`) | — | **`59.77 FPS`** | **`59.71 FPS`** | **`0.0%`** (`0/340`) | `18.3%` (`125/684`) | **`0`** (`0/502`) |
| **Bowser Stadium** (`hv-st01-bowserstadium.txt`) | — | **`58.23 FPS`** | **`57.94 FPS`** | **`0.3%`** (`1/340`) | **`100.0%`** (`364/364`) | **`0`** (`0/499`) |
| **Lava Pit (`30 LOCKED`)** | — | **`29.95 FPS`** *(heat-shimmer restored)* | **`29.93 FPS`** | — | `960×544` `2× MSAA` | **`0`** (`0/500`) |

---

## Stability, Memory & A/B Hardware Proof
- **TLSF game heaps (`MSC_ALLOC_TLSF=1`):** Verified across `6,312` frames of The Vice with zero drift or fragmentation (`game_std=9,846/8,313 KiB` [84.4% contiguous], `game_virt=18,940/16,599 KiB` [87.6% contiguous], C heap flat `78.1–79.3 MiB / 96 MiB`).
- **Event-driven audio (`NpAudioWaitPace`):** `0` underruns, `0` dropped blocks, `0` forward skips across all 11 benchmark runs.
- **Scissor mask clear clip (`MSC_VGX_VGL_MASKCLIP=1`):** Retail-Vita Dump A/B saved `8.92 billion` clear pixels, reduced open-play GPU `15.81 → 15.12 ms` (`−0.69 ms`), cut late frames `4.8% → 3.8%`, and nearly doubled `960×544` Direct Display share (`13.5% → 25.3%`) with zero visual artifacts after fixing `tests.c` `mask_early_done` region-clip reset.
- **`kubridge` link-time guard (`kubridge_guard.cpp`):** All 4 syscall stubs (`kuPowerGetSysClockFrequency`, `kuKernelFlushCaches`, `kuKernelRegisterExceptionHandler`, `kuKernelReleaseExceptionHandler`) verified live on retail hardware; `MSC_KUBRIDGE_OFF=1` smoke run on Pipeline Central verified `kubridge: 0`, clean crash-handler bypass, and **`59.37 FPS` avg (`59.94` peak, `2/1,348` frames `>33.3 ms`, `0` fatals)**.
- **3-core simulated stock threading (`MSC_VITA_STOCK_SIM=1`, 4th core off, 3 lanes, `MSC_VGX_FEPAR=0`):** Verified on **The Dump** (`fb-dump.txt`, `clean-exit`, `0` fatals) at **`38.17 FPS` live avg** (`51.82` peak, `26.3%` `>33.3 ms`, `3,554` frames) with audio and workers cleanly kept off Core 3 *(note: PSVshellPlus remained loaded on the test unit, so clocks stayed at ~483 MHz ARM / 222 MHz GPU — this verifies the 3-core threading plan rather than 444/111 MHz stock clocks)*.

---

## Visual Verification (`960×544` Retail PS Vita PNG Captures)

Direct framebuffer PNGs captured at `960×544` from the exact final `v2.2` build on retail Vita hardware (`MSC_VITA_SHOT_SIZE=960x544`) were inspected across **The Dump**, **Pipeline Central**, **Lava Pit (Smooth 60)**, and **Lava Pit (30 Locked)**:
- No missing textures, shader glitches, scissor-clip leaks, shadow artifacts, or HUD distortion were seen in any capture.
- **Lava Pit (Smooth 60)** retains glowing lava cracks, molten backdrops, shadows, and clean effects while skipping the 320×224 heat-shimmer pass (`NP_CUT_WARBLE`, bit 1 of `MSC_STADIUM_CUT=21337`); **Lava Pit (30 Locked)** restores the heat-shimmer pass (`warble-particles dropped 0`) at a locked `29.95 FPS`.

---

## Key Real-Hardware Bisect Findings Kept & Dropped in `v2.2`

1. **Kept — `NP_CUT_WARBLE` (`MSC_STADIUM_CUT=21337`):** Cut 1.6 full-screen EFB copy/composite scenes per frame on Lava Pit and Sand Tomb (only Lava Pit and Sand Tomb use the warble pass).
2. **Kept — `VGX_LTO=thin` + 5-route real-Vita PGO (`1,630` VGX internal fns) + `order-rel-v22.ld` (`1,698/1,698`):** Compressed 90% of hot execution weight from 41 → 24 64-KiB TLB pages (`-41%`) and significantly lowered Core 2 FE and Core 1 BE CPU times.
3. **Kept — `libvitaGL` half-ring frame-fenced uniform pool + `direct_mru_extra` + `direct_tex_identity` + `vglUseProgramClean()` + self-contained `vgl_dcache_flush()`:** Eliminated uniform-pool rollover stalls and kept kubridge D-cache flushing opt-in (`MSC_VITA_KUBRIDGE_FLUSH=0`, always bypassed in Safe Mode) without invalidating the `dec22718` shader cache key.
4. **Kept — `MSC_VITA_RT_CORE=2` (`rtPrio=0x100000EC`) & `MSC_VITA_STREAM_CACHED=0`:** Real-Vita bisect proved moving the GPU timer thread to Core 1 regressed Core 1 BE by `+3.6 ms` and cached streaming regressed Core 1 on Strikers' draw mix; both stay at their hardware-proven optimal defaults.
5. **Dropped by Hardware Bisect — `MSC_VGX_STATIC_ARENA=0` & `MSC_VGX_OPA_SORT=0`:** Real-Vita A/B proved turning both off saved `-2.3 ms` Core 1 BE and freed `3.2 MiB` CDRAM on Strikers' draw distribution (kept wired as opt-in switches).
6. **Kept — Raised Smooth 60 floor (`800×544`, eliminating `728×512`) + `PROBEAT=1.40 / LATEAT=1.45` + `MSC_LOCK60_FASTGRACE=1`:** Eliminated false `960×544` probation take-backs and premature 2 s cut-in 60 → 30 falls while keeping sustained overload protection (`downAt=0.95`) active.
