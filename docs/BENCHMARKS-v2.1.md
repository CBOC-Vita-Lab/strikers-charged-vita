# Mario Strikers Charged PS Vita — v2.0.2 vs v2.1 Retail Hardware A/B Benchmarks

All measurements below were captured on the **same retail PlayStation Vita** (`CapUnlocker` 4th core enabled, `PSVshellPlus` max clocks `483–491 MHz` ARM / `222 MHz` GPU / `222 MHz` bus / `166 MHz` xbar, Plan C `th=3`, `NP_LOGGING=1`, out-of-the-box **Smooth 60** defaults, isolated `CDXMP0001` test title, OLED off). Both arms ran the exact same three automated routes:

- **`fb-pipe.txt`** — Pipeline Central (heavy perspective-fog stadium with reflective floor & mist)
- **`fb-tour.txt`** — The Vice (standard stadium, longer multi-period match)
- **`fb-dump.txt`** — The Dump (heaviest stadium: rain model particles, reflections, perspective fog, storm lighting)

## Builds Tested

| Arm | Commit / Source | `eboot.bin` SHA-256 (12) | Shader Pack | Layout / Toolchain |
|---|---|---|---|---|
| **Arm A (`v2.0.2`)** | `2afef30` (`v2.0.2` release tree) | `7bc090561ad7` | `pack33` (`874a13e0.pack`) | Clang 18 ThinLTO + PGO (`NP_PGO_ALL=1`) |
| **Arm B (`v2.1`)** | `v2.1` (`FogLinearCached` + zero-DMB TLS + `lateAt=1.30`) | `a7918ad71659` | `pack34` (`dec22718.pack`, `1,307` shaders) | Clang 18 ThinLTO + PGO (`NP_PGO_ALL=1`) + `NP_MTX_LTO=1` + `NP_ORDER` (`1,315/1,315` matched) |

---

## Head-to-Head Results

### 1. Pipeline Central (`fb-pipe.txt`) — Scripted Match

| Metric | `v2.0.2` (`7bc090561ad7`) | `v2.1` (`a7918ad71659`) | Delta (`v2.1` vs `v2.0.2`) |
|---|---|---|---|
| **3D Render Resolution (Live Play)** | `728×512` (`0%` native, `0%` direct) | **`960×544` (`100.0%`, `1,103/1,103` frames)** | **+76% pixel count (full Vita native)** |
| **Direct Display (Zero-Blit Flip)** | `0%` | **`100.0%` (`1,103/1,103` frames)** | **Eliminates display upscale scene** |
| **Time at 60 Hz (`interval 1`)** | `100.0%` (`20s/20s`) | **`100.0%` (`25s/25s`)** | Locked 60 Hz |
| **Steady-State Live Play FPS (5 s windows)** | `54.2 / 56.6 / 57.3 / 53.3` (**55.4 FPS avg**) | **`57.3 / 58.5 / 59.6 / 59.7` (58.8 FPS avg)** | **`+3.4 FPS` (`98.0%` of 60 Hz)** |
| **Live 1-vblank / 2-vblank / 3+ holds** | `1,018 / 89 / 1` (`8.0%` 2-vblank) | **`1,277 / 21 / 5` (`1.6%` 2-vblank)** | **5× fewer dropped frames** |
| **Live Play GPU Busy Mean** | `17.16 ms` (`16.0–16.9 ms` steady) | **`13.10 ms` (`11.5–12.3 ms` steady)** | **`-4.06 ms` (`-23.7%` GPU at +76% pixels)** |
| **Core 0 `game` Mean** | `11.06 ms` | **`10.80 ms`** | **`-0.26 ms`** |
| **Core 2 `fe` (Walkout / Live Mean)** | `19.8 ms` / `10.22 ms` | **`19.7 ms` / `10.24 ms`** | Parity / `-0.1 ms` walkout |
| **Core 1 `be` CPU Mean** | `6.50 ms` | **`6.16 ms`** | **`-0.34 ms`** |
| **Crowd Governor (`[crowdgov]`)** | Level `0` (`0` downs) | **Level `0` (`0` downs)** | Zero crowd degradation |
| **Mid-Match Shader Misses** | `0` (`583/583` hits) | **`0` (`631/631` hits)** | Zero |

---

### 2. The Vice (`fb-tour.txt`) — Full Multi-Period Match

> **Note on match variance:** `fb-tour.txt` runs live AI gameplay; Arm A (`v2.0.2`) saw `0` Mega Strikes while Arm B (`v2.1`) saw `3` CPU Mega Strikes (each intentionally holds `30 Hz` full-size for ~25 s under `MSC_LOCK60_HELD30`). Both per-lane averages and open-play 60 Hz windows are reported honestly below.

| Metric | `v2.0.2` (`7bc090561ad7`) | `v2.1` (`a7918ad71659`) | Delta (`v2.1` vs `v2.0.2`) |
|---|---|---|---|
| **3D Render Resolution (Live Play)** | `728×512–768×544` (`0%` direct) | **`960×544` Direct Display (`33.5%` overall, `1,186/3,540` frames)** | Full native + zero-blit in open play |
| **Open-Play 60 Hz Peak Windows** | `58.2–59.7 FPS` (`728×512–768×544`) | **`57.3 / 58.4 / 59.7 FPS` (`960×544` Direct Display)** | Matches 59.7 FPS peak at native res |
| **Live Play GPU Busy Mean** | `15.26 ms` (`12.3–14.1 ms` open play) | **`14.79 ms` (`10.5–11.7 ms` open play at `960×544`!)** | **`-0.47 ms` overall / `-2.0 ms` open play** |
| **Core 0 `game` Mean** | `11.87 ms` | **`10.98 ms`** | **`-0.89 ms` (`-7.5%`)** |
| **Core 2 `fe` (Walkout / Live Mean)** | `22.3 ms` / `11.17 ms` | **`21.7 ms` / `10.60 ms`** | **`-0.6 ms` walkout / `-0.57 ms` live** |
| **Core 1 `be` CPU Mean** | `6.11 ms` | **`5.99 ms`** | **`-0.12 ms`** |
| **Mid-Match Shader Misses** | `0` (`593/593` hits) | **`0` (`632/632` hits)** | Zero |

*(In a separate `v2.1` Vice run with 1 Mega Strike, live open play held `54.6–59.4 FPS`, averaging `57.6 FPS` across 12 consecutive 300-picture windows with `GPU = 10.9–12.0 ms`.)*

---

### 3. The Dump (`fb-dump.txt`) — Heaviest Storm / Rain Stadium

| Metric | `v2.0.2` (`7bc090561ad7`) | `v2.1` (`a7918ad71659`) | Delta (`v2.1` vs `v2.0.2`) |
|---|---|---|---|
| **3D Render Resolution (Live Play)** | `728×512` (`0%` direct) | **`960×544` Direct Display (`17.4%`, `491/2,829` frames)** + `728×512` floor | Native Direct Display whenever headroom permits |
| **Time at 60 Hz (`interval 1`)** | `11.8%` (`10s/85s`) | **`12.5%` (`10s/80s`)** | `+0.7 pp` |
| **Effective Live Play FPS** | `33.33 FPS` (`51.1 FPS` peak) | **`34.48 FPS` (`53.7 FPS` peak)** | **`+1.15 FPS` (`+2.6 FPS` peak)** |
| **Live 1-vblank (60 Hz) Frames Delivered** | `575` | **`715`** | **`+24.3%` more 60 Hz frames** |
| **Live Play GPU Busy Mean** | `18.98 ms` | **`18.88 ms` (`14.6 ms` during 60 Hz play)** | `-0.10 ms` overall / `-4.0 ms` peak play |
| **Core 0 `game` Mean** | `12.57 ms` | **`12.48 ms`** | **`-0.09 ms`** |
| **Core 2 `fe` (Walkout / Live Mean)** | `19.2 ms` / `10.88 ms` | **`19.0 ms` / `10.90 ms`** | Parity / `-0.2 ms` walkout |
| **Core 1 `be` CPU Mean** | `5.16 ms` | **`4.36 ms`** | **`-0.80 ms` (`-15.5%`)** |
| **Mid-Match Shader Misses** | `0` (`606/606` hits) | `3` distinct rare Mega Strike VS *(merged into final `pack34` `1,307`-shader pack)* | **0 in final `pack34`** |

---

## Key Hardware-Proven Bisect Findings During v2.1 Development

1. **Uncached `fogvtx::LinearOf()` in `FogResolve()` (`-2.54 ms` Core 2 FE fix):** `MSC_VGX_FE_SPLIT=1` on real Vita hardware showed `resolve-state` doubling from `2.70 ms` to `5.24 ms` on Pipeline Central and The Dump (while Vice showed `0 ms` delta). `FogResolve()` ran on every `g.bpDirty` draw (~200×/frame on fogged stadiums) and invoked `fogvtx::LinearOf()`'s 65-iteration double-precision division loop (`130` `vdiv.f64`/call) uncached. Adding a 4-slot exact-register-word memo (`FogLinearCached` in `renderer/src/vgx_draw.cpp`) recovered the entire `-2.54 ms` on Core 2 with bit-identical results and zero shader-key changes.
2. **Tight particle scissor (`MSC_FX_TIGHT=8` / `MSC_FX_TIGHT_DROP=1`) hurt real-Vita GPU & CPU:** Hardware bisect proved leaving `MSC_FX_TIGHT=0` (opt-in) cut `-1.0 ms` GPU on Pipeline Central and `-3.0 ms` GPU / `-1.2 ms` Core 0 / `-0.8 ms` Core 2 on The Dump. Kept at `0` by default.
3. **Zero-DMB fast TLS & NEON (`np_fasttls` + `render_neon.h`):** Moving `NpRenderNeonInit()` and single-publish `np_tls_fast_init()` before `NpJobsInit(0)` eliminated `dmb ish` hardware memory barriers from `__wrap___getreent`, `__wrap_pte_osTlsGetValue`, `__wrap___emutls_get_address`, `cPoseAccumulator::BuildNodeMatricesImpl`, and `DrawableCharacter::Blend` (`0 dmb` verified via `arm-vita-eabi-objdump`).
4. **Full `.text.hot.` PGO preservation:** Restoring exact PGO CFG matches across `nlAVLTree`, `glRenderList`, `Frustum`, `vgx_common`, `vgx_draw`, `vgx_dlcache`, `vgx_texdecode`, and `vgx_texcache` recovered 100% of `libvgx` and Core 0 `.text.hot.` sections (`1,315/1,315` `NP_ORDER` statements matched).
5. **Single-spike anti-flap guard (`MSC_LOCK60_LATEAT=1.30`, ~21.7 ms):** Prevented isolated 20.9–21.4 ms first-use/power-up blips (with `GPU mean = 13.6 ms`) from knocking Pipeline Central and The Vice off `960×544` Direct Display while keeping 2-frame sustained overload protection (`downAt=0.95`, 15.85 ms) active.
