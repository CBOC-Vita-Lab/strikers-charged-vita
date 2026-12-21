// Wires the Vita platform layer (this directory) into the pieces the native game links:
//   * NPS's SDK layer (platform/sdk): audio sink, input source, rumble, quit hook, thread-plan hook;
//   * NPR's renderer (vgx on vitaGL, platform/gx): the services of native/vgx_native_vita.h.
// Everything is a weak reference, so the smoke application (no SDK, no renderer) links the same file.
// Called once from main() (np_vita_main.cpp) before the game's main; the SDK itself was started by
// its static constructor (platform/compat/np_sdk_boot.cpp), which only configures from the
// environment, so every hook registered here is in place before the game opens a device.
#if defined(__vita__)

#include "vita_sampler.h"
#include "np_vita.h"
#include "np_vita_internal.h"
#include "np_startup_check.h"
#include "vita_notice.h"

#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <atomic>

#include <psp2/ctrl.h>
#include <psp2/display.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/error.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>

// ---- NPS (platform/sdk/include/np/np_sdk.h, np_plat.h): redeclared, so that this file needs neither
// the SDK headers nor their force-included companions. A change there is caught by NpWireSelfCheck().
extern "C" {
struct NpAudioSink {
    int (*open)(uint32_t sample_rate);
    void (*write)(const int16_t* stereo_lr, uint32_t frames);
    void (*close)(void);
};
struct NpRawPad {
    uint32_t buttons;
    uint8_t lx, ly, rx, ry;
    int touch_count;
    struct { int id; float x, y; } touch[6];
    int has_motion;
    float accel[3];
    float gyro[3];
    int rear_count;                                // W5 CTL: the rear panel and the sample's source (np_sdk.h)
    struct { int id; float x, y; } rear[6];
    int source;
};
typedef int (*NpInputSourceFn)(int pad, NpRawPad* out);
typedef void (*NpRumbleFn)(int pad, int on);
void NpSdk_SetAudioSink(const NpAudioSink* sink) __attribute__((weak));
void NpSdk_SetInputSource(NpInputSourceFn fn) __attribute__((weak));
void NpSdk_SetRumbleSink(NpRumbleFn fn) __attribute__((weak));
void NpSdk_SetQuitHook(void (*hook)(int reason)) __attribute__((weak));
void NpSdk_SetInputBlocked(int blocked) __attribute__((weak));   // NPS2: 1 = the platform owns the display (the controller reads neutral)

enum NpRole { NP_ROLE_GAME = 0, NP_ROLE_OSTHREAD, NP_ROLE_AUDIO, NP_ROLE_IO, NP_ROLE_TIMER, NP_ROLE_HELPER, NP_ROLE_COUNT };
typedef void (*NpThreadHook)(const char* name, NpRole role);
void np_plat_set_thread_hook(NpThreadHook hook) __attribute__((weak));
int NpVirtualTimeActive(void) __attribute__((weak));   // platform/harness/include/np_time.h
int OSDisableInterrupts(void) __attribute__((weak));
int OSRestoreInterrupts(int) __attribute__((weak));
void np_time_pause(int paused) __attribute__((weak));
void NpFsJoin(void) __attribute__((weak));
int vgxn_vita_wait_idle(void) __attribute__((weak));
int VgxShaderCompiling(void) __attribute__((weak));   // int33: renderer/src/vgx_backend_gl.cpp (keep-awake during shader compiles)

// ---- NPR (platform/gx/include/np_gx.h and vgx native/vgx_native_vita.h)
enum { VGXN_ROLE_COLLECTOR = 0, VGXN_ROLE_DISPLAY_QUEUE = 1, VGXN_ROLE_PLAYER = 2, VGXN_ROLE_RENDER = 3 };
enum { VGXN_ROLE_PLAN = 0x100 };   // (1.3) or-ed into a role for core_mask: the plan's mask without the fourth core (where to go when the system refuses it)
struct vgxn_vita_services {
    unsigned int size;
    void (*boot_stage)(const char* what);
    void (*mem_checkpoint)(const char* what);
    int (*core_mask)(int role);
    void (*pin_current_thread)(int role);
    int (*console_owns_display)(void);
    void (*console_set_display_owner)(int console);
    const unsigned int* (*console_pixels)(void);
    int (*read_buttons)(unsigned int* sce_ctrl_buttons);
    int (*boot_compose)(void* framebuffer);                          // W5 BOOT: the loading screen (vita_bootscreen.cpp)
    void (*boot_progress)(int kind, unsigned done, unsigned total);
};
void vgxn_vita_set_services(const vgxn_vita_services* services) __attribute__((weak));
int vgxn_vita_start_failure(void) __attribute__((weak));   // (1.3) renderer/native/vgx_native_vita.h: why the renderer did not start (VGXN_START_*, the numbers of NpStartupCheck::kCause*)
// np_gx.h (the glue): the renderer is started here, with the surface the picture is shown on, instead of by GXInit with defaults.
struct np_gx_config {
    unsigned int size;
    int render_width, render_height;
    int surface_width, surface_height;
    const char* dump_dir;
    int array_default_le;
};
int np_gx_start(const np_gx_config* config) __attribute__((weak));
int NpVitaMovieActive(void) __attribute__((weak));
unsigned int NpVitaMovieProgress(void) __attribute__((weak));
}

// Weak C++ hooks from platform/sdk/net & dwc (same linkage as np_vita_platform.cpp):
// gate local extra pads (P2-P4) off while an online or LAN session/menu flow is active.
bool NpLanActive() __attribute__((weak));
bool NpOnlineFlowActive() __attribute__((weak));
bool NpLanEntryActive() __attribute__((weak));

namespace {
std::atomic<bool> g_settingsActive{false};
std::atomic<uint32_t> g_settingsReleaseButtons{0};
std::atomic<bool> g_harnessKeepAwake{false};
std::atomic<bool> g_audioResumeOn{true};
int g_settingsInterrupts = 0;
SceDisplayFrameBuf g_settingsPreviousFrame;

bool HasMaxFramesEnv() {
    static const bool on = [] {
        const char* mf = std::getenv("MSC_MAX_FRAMES");
        return mf && *mf && std::strtoull(mf, nullptr, 10) > 0;
    }();
    return on;
}

// ---- audio -----------------------------------------------------------------------------------
// The SDK's audio thread delivers a 3 ms block (96 frames at 32 kHz) per call and treats the call's
// blocking as the audio clock. The platform ring (np_vita_audio.cpp) is a queue with room for ~120 ms
// (elastic policy: NpAudioSpaceFrames says how many frames fit): wait here until the block fits, so that
// the SDK's mixer runs at the pace the device drains the ring and nothing is dropped.
uint32_t g_sinkRate = 32000;

int SinkOpen(uint32_t rate) {
    g_sinkRate = rate ? rate : 32000;
    return NpAudioOpen(rate) ? 0 : -1;
}

// (1.3) MSC_AUDIO_NODEV=0 turns this off. When the output device is not open (the port could not be had at start: another BGM port, a full port table, the
// output thread refused) the sink used to return at once, so the SDK's audio thread mixed block after block with no clock at all: a whole core flat out
// (the game's AX callback, the mixer and its reverb every few microseconds, the game's voices and streams running ahead of real time) for nothing, and
// the same core is shared with vitaGL's collector and the frame workers. Here the call keeps the 3 ms pace on the system clock instead, and every 2 s
// the device is tried again, so the sound comes back by itself when the port becomes free.
void SinkNoDevice(uint32_t frames) {
    static uint64_t due = 0, retryAt = 0;
    const uint64_t now = sceKernelGetSystemTimeWide();
    if (due == 0 || now > due + 200000ull) due = now;           // (first call, or a stall: no catch-up burst)
    due += static_cast<uint64_t>(frames) * 1000000ull / g_sinkRate;
    if (due > now + 5000ull) sceKernelDelayThread(static_cast<SceUInt>(due - now - 5000ull));
    if (now >= retryAt) {
        const bool first = retryAt == 0;
        retryAt = now + 2000000ull;
        if (!first && NpAudioOpen(g_sinkRate)) std::fprintf(stderr, "[audio] the output device is open now: sound is back\n");
    }
}

extern "C" void NpAudioWaitPace(uint32_t frames, uint32_t maxMs) __attribute__((weak));

void SinkWrite(const int16_t* lr, uint32_t frames) {
    // Virtual time (MSC_VIRTUAL_TIME=1: emulator and harness runs): the game's audio clock is virtual, the device's is real. Waiting for ring
    // space would pace a game that runs several times faster than real time to the device (up to 200 ms per 3 ms block), and nobody listens to a run
    // that is not in real time: the block is dropped.
    if (NpVirtualTimeActive && NpVirtualTimeActive()) return;
    // (17 Oct: wait for the queue's pace level, not for room under its 320 ms limit: see vita_audio_queue.h PaceFrames)
    static const bool noDev = [] { const char* e = std::getenv("MSC_AUDIO_NODEV"); return !(e && e[0] == '0'); }();
    if (noDev && !NpAudioIsOpen()) { SinkNoDevice(frames); return; }
    if (NpAudioWaitPace) {
        NpAudioWaitPace(frames, 200u);
    } else {
        for (int waited = 0; waited < 200; ++waited) {            // at most ~200 ms: a stalled device must not hang the game
            const int space = NpAudioPaceFrames();
            if (space < 0 || space >= static_cast<int>(frames)) break;
            sceKernelDelayThread(1000);
        }
    }
    NpAudioPushLE16(lr, frames);
}

void SinkClose() {}

// ---- input -----------------------------------------------------------------------------------
// NpRawPad is described in the Vita's terms already (SCE_CTRL_* bits, sticks 0..255, touch in display pixels).
// With a nav script running (MSC_INPUT_SCRIPT) the script's pad (GameCube bits, +-72 sticks: np_harness.h) is converted back to
// raw terms the way NPB2's host source does (platform/harness/src/np_host_main.cpp; the SDK layer converts forwards: cross = A,
// square = B, circle = X, triangle = Y, select = Z, a stick of 72 units is full deflection = raw offset 102, dead zone 16),
// and the console's real controls are ignored while it presses something; a finished script hands the controls back.
void ScriptStick(int sx, int sy, uint8_t* ox, uint8_t* oy) {
    const float x = sx / 72.0f, y = sy / 72.0f;
    const float m = std::sqrt(x * x + y * y);
    *ox = *oy = 128;
    if (m < 1e-4f) return;
    const float mag = 16.0f + (m > 1.0f ? 1.0f : m) * 86.0f;
    const float rx = 128.0f + x / m * mag, ry = 128.0f - y / m * mag;
    *ox = static_cast<uint8_t>(rx < 0 ? 0 : rx > 255 ? 255 : std::lround(rx));
    *oy = static_cast<uint8_t>(ry < 0 ? 0 : ry > 255 ? 255 : std::lround(ry));
}

bool MultiPadAllowedNow() {
    static const int mode = [] {
        const char* e = std::getenv("MSC_MULTIPAD");
        if (!e || !*e) return 1;                 // default: local multi-controller enabled, gated off during online/LAN
        if (std::strcmp(e, "0") == 0) return 0;  // off
        if (std::strcmp(e, "online") == 0) return 2;
        return 1;
    }();
    if (mode == 0) return false;
    if (mode == 2) return true;
    const bool netBusy = (NpLanActive && NpLanActive()) ||
                         (NpOnlineFlowActive && NpOnlineFlowActive()) ||
                         (NpLanEntryActive && NpLanEntryActive());
    return !netBusy;
}

int InputSource(int pad, NpRawPad* out) {
    if (pad < 0 || pad >= 4 || !out) return 0;
    std::memset(out, 0, sizeof(*out));
    out->lx = out->ly = out->rx = out->ry = 128;
    out->rear_count = -1;
    if (NpHarnessActive()) {
        const bool ownsPad = NpHarnessOwnsPad() != 0;
        if (pad == 0) g_harnessKeepAwake.store(ownsPad || HasMaxFramesEnv(), std::memory_order_relaxed);
        if (ownsPad) {   // a script plays; logging alone (MSC_WATCH, MSC_FRAME_TIMING) keeps the real pad
            if (pad > 0) return 0;
            NpPadState st;
            std::memset(&st, 0, sizeof(st));
            if (NpHarnessFillPad(&st)) {
                static const struct { uint16_t gc; uint32_t raw; } kMap[] = {
                    {0x0001, 0x0080}, {0x0002, 0x0020}, {0x0004, 0x0040}, {0x0008, 0x0010},   // left right down up
                    {0x0010, 0x0001}, {0x0020, 0x0200}, {0x0040, 0x0100}, {0x0100, 0x4000},   // Z=select R L A=cross
                    {0x0200, 0x8000}, {0x0400, 0x2000}, {0x0800, 0x1000}, {0x1000, 0x0008}};  // B=square X=circle Y=triangle START
                for (const auto& m : kMap) if (st.buttons & m.gc) out->buttons |= m.raw;
                ScriptStick(st.stickX, st.stickY, &out->lx, &out->ly);
                ScriptStick(st.substickX, st.substickY, &out->rx, &out->ry);
                return 1;
            }
            return 1;                                              // a script owns the pad: untouched controller between its commands
        }
    }
    const bool allowMulti = MultiPadAllowedNow();
    NpVitaSetMultiPadAllowed(allowMulti ? 1 : 0);
    if (pad > 0 && !allowMulti) return 0;
    NpVitaInput in;
    if (!NpVitaReadPad(pad, &in)) {
        if (pad == 0) { out->source = 3; return 1; }               // NP_RAW_BLOCKED: Player 1 stays present neutral
        return 0;                                                  // Players 2..4 report disconnected
    }
    // Suppress only still-held UI buttons on Player 1 after leaving Settings. Touch, sticks and unrelated buttons
    // remain live, including a finger resting on the rear panel.
    if (pad == 0) in.buttons &= ~g_settingsReleaseButtons.fetch_and(in.buttons, std::memory_order_relaxed);
    out->buttons = in.buttons;
    out->lx = in.lx; out->ly = in.ly; out->rx = in.rx; out->ry = in.ry;
    if (pad == 0) {
        int n = in.touchCount;
        if (n > 6) n = 6;
        out->touch_count = n;
        for (int i = 0; i < n; ++i) {
            out->touch[i].id = in.touch[i].id;
            out->touch[i].x = in.touch[i].x;
            out->touch[i].y = in.touch[i].y;
        }
        n = in.rearCount;
        if (n > 6) n = 6;
        out->rear_count = n;
        for (int i = 0; i < n; ++i) {
            out->rear[i].id = in.rear[i].id;
            out->rear[i].x = in.rear[i].x;
            out->rear[i].y = in.rear[i].y;
        }
    }
    return 1;
}

void RumbleSink(int pad, int on) {
    NpVitaSetRumble(pad, on);
}

void QuitHook(int reason) {
    NpVitaStopAllRumble();
    std::fprintf(stderr, "[vita] the game asked to leave (OS_SHUTDOWN reason %d)\n", reason);
    VitaPlan::Heartbeat(VitaPlatform::FrameCount() >= 120 ? 900 : 0);   // (a clean leave after 4 s of play counts as a start that worked)
    VitaPlan::LaunchClean("the game's quit");   // stab13 MSC_LAUNCH_GUARD
    NpPlatformExit(0);
}

void ThreadHook(const char* name, NpRole role) {
    static const char* const names[NP_ROLE_COUNT] = {"game", "os thread", "audio", "io", "timer", "helper"};
    std::fprintf(stderr, "[vita] sdk thread '%s' role %s\n", name ? name : "", (unsigned)role < NP_ROLE_COUNT ? names[role] : "?");
}

// ---- renderer services -----------------------------------------------------------------------
VitaThreads::Role RoleOf(int vgxRole) {
    switch (vgxRole) {
    case VGXN_ROLE_COLLECTOR: return VitaThreads::kCollector;
    case VGXN_ROLE_DISPLAY_QUEUE: return VitaThreads::kDisplayQueue;
    case VGXN_ROLE_PLAYER: return VitaThreads::kPlayer;
    default: return VitaThreads::kRender;
    }
}
void VgxBootStage(const char* what) { VitaPlatform::BootStage(what ? what : ""); }
void VgxMemCheckpoint(const char* what) { if (VitaMem::Checkpoint) VitaMem::Checkpoint(what ? what : ""); }
int VgxCoreMask(int role) { return (role & VGXN_ROLE_PLAN) ? VitaThreads::PlanMask(RoleOf(role & ~VGXN_ROLE_PLAN)) : VitaThreads::CoreMask(RoleOf(role)); }
void VgxPin(int role) { VitaThreads::PinCurrentThread(RoleOf(role), true); }
int VgxConsoleOwns() { return VitaConsole::OwnsDisplay() ? 1 : 0; }
void VgxSetOwner(int console) {
    VitaConsole::SetDisplayOwner(console != 0);
    if (NpSdk_SetInputBlocked) NpSdk_SetInputBlocked(console != 0 ? 1 : 0);   // the debug chord shows the console: the game must not read the pad meanwhile
}
const unsigned int* VgxPixels() { return VitaConsole::Pixels(); }
int VgxBootCompose(void* framebuffer) { return VitaBootScreen::Compose(framebuffer); }
void VgxBootProgress(int kind, unsigned done, unsigned total) { VitaBootScreen::Progress(kind, done, total); }
int VgxButtons(unsigned int* buttons) {
    VitaInput::Raw raw;
    if (!buttons || !VitaInput::ReadDebug(raw)) return 0;
    *buttons = raw.buttons;
    return 1;
}

}  // namespace

// ---- stall diagnosis -------------------------------------------------------------------------------
// Lab runs have the watchdog of vita_lab.cpp; an ordinary start (and Vita3K runs, where the lab server is off) had nothing, and the first
// post-merge run just stopped writing its log (a lost wake-up in the SDK scheduler). This thread notices that no frame was presented for
// 15 s and says what the game thread is waiting for; it never touches the game. MSC_VITA_STALLWATCH=0 turns it off.
extern "C" uint32_t VIGetRetraceCount(void) __attribute__((weak));
SceUID g_gameThread = 0;
static std::atomic<uint32_t> g_wakeEpoch{0};   // counts the console's wake-ups (PowerCallback below)

// 1.2 (MSC_VITA_STALL_NOTICE=<seconds>, default 20, 0 = off): when no picture was presented for that long, a plain message is written onto the picture the
// display shows (the last one the game made, or the loading screen), so that a long load or a hang is not a silent frozen screen. It is only a message:
// nothing is stopped, the game is not touched, and the message goes away by itself when the game presents its next picture (every picture fills the
// buffer whole). A second, longer message at three times the delay says what to do. Not over the fatal-error report. Returns whether it was drawn.
static bool ShowStallNotice(int level, int quiet) {
    if (VitaConsole::FatalShown()) return false;
    // int28 (owner live report): never draw the middle-screen popup box over the loading screen;
    // boot messages stay cleanly under the loading bar (VitaBootScreen).
    if (VitaBootScreen::Active()) return false;
    SceDisplayFrameBuf fb;
    std::memset(&fb, 0, sizeof(fb));
    fb.size = sizeof(fb);
    if (sceDisplayGetFrameBuf(&fb, SCE_DISPLAY_SETBUF_NEXTFRAME) < 0 || !fb.base) return false;
    if (fb.pixelformat != SCE_DISPLAY_PIXELFORMAT_A8B8G8R8) return false;   // (the console's and vitaGL's format; anything else is not drawn on)
    VitaNotice::Text text;
    VitaNotice::Compose(level, quiet, text);
    const char* lines[VitaNotice::kMaxLines] = {text.line[0], text.line[1], text.line[2]};
    const int width = fb.width > 0 ? static_cast<int>(fb.width) : VitaConsole::kWidth;
    const int height = fb.height > 0 ? static_cast<int>(fb.height) : VitaConsole::kHeight;
    return VitaNotice::DrawBanner(static_cast<uint32_t*>(const_cast<void*>(fb.base)), static_cast<int>(fb.pitch), width, height, lines, text.count) > 0;
}

extern "C" void vgxvita_pin_library_threads(void) __attribute__((weak));   // vgx_host_vita.cpp

int StallWatch(SceSize, void*) {
    if (VitaMem::RegisterThread) VitaMem::RegisterThread("np_stallwatch");
    int noticeAfter = 20;
    if (const char* e = std::getenv("MSC_VITA_STALL_NOTICE"); e && *e) noticeAfter = std::atoi(e);
    // 1.3 MSC_VITA_STALL_GUARD=0|1 (default 1): vita_notice.h Quiet / NoticeDelay (a floor on the delay, no quiet time counted across a wake-up of the console)
    const bool guard = !(std::getenv("MSC_VITA_STALL_GUARD") && std::atoi(std::getenv("MSC_VITA_STALL_GUARD")) == 0);
    noticeAfter = VitaNotice::NoticeDelay(noticeAfter, guard);
    VitaNotice::Quiet watch;
    int quiet = 0;
    int noticeLevel = 0;
    // v2.2: avoid prio-190 mallinfo() + sNpHeapLock + synchronous SD writes every 30 s in quiet release builds
    // (NP_LOGGING=0); still available via explicit MSC_VITA_MEMLOG=1 (e.g. soak telemetry) or logging builds.
    const char* memLogEnv = std::getenv("MSC_VITA_MEMLOG");
    const bool memLog = (memLogEnv && *memLogEnv) ? (std::atoi(memLogEnv) != 0) : (NP_LOGGING != 0);
    unsigned wakes = 0, sweepWakes = 0;
    for (;;) {
        sceKernelDelayThread(5 * 1000 * 1000);
        const uint64_t frames = VitaPlatform::FrameCount();
        VitaPlan::Heartbeat(frames);   // (the core plan's guard file: cleared once 300 frames were presented)
        // (vita_threads.cpp; every 30 s, not while the Settings screen has the game stopped: nothing new to find)
        if (VitaThreads::SweepInBackground() && frames > 120 && ++sweepWakes % 6 == 0 && !g_settingsActive.load(std::memory_order_acquire)) {
            VitaThreads::KeepCoreZeroForGame(false);
            if (vgxvita_pin_library_threads) vgxvita_pin_library_threads();
        }
        if (memLog && ++wakes % 6 == 0 && !g_settingsActive.load(std::memory_order_acquire)) {
            char figures[480];
            VitaPlatform::MemoryLine(figures, sizeof(figures));
            VitaLog::Memory(figures);
        }
        quiet = watch.Look(frames, g_wakeEpoch.load(std::memory_order_relaxed), g_settingsActive.load(std::memory_order_acquire), 5, guard);
        if (watch.reset) noticeLevel = 0;
        if (quiet == 0) { noticeLevel = 0; continue; }
        if (quiet == 30) VitaPlan::Failed("no frame for 30 s");
        if (const int level = VitaNotice::Level(quiet, noticeAfter); level > 0) {
            const bool drawn = ShowStallNotice(level, quiet);   // (again at every step: the buffer shown may have changed)
            if (level != noticeLevel) {
                noticeLevel = level;
                std::fprintf(stderr, "[vita] stall notice level %d %s after %d s without a picture (frame %llu)\n", level, drawn ? "shown" : "NOT shown", quiet,
                             static_cast<unsigned long long>(frames));
            }
        }
        if (!NP_LOGGING) continue; // The core-plan guard remains functional without stall reports.
        if (quiet != 15 && !(quiet > 15 && quiet % 30 == 0)) continue;
        SceKernelThreadInfo info;
        std::memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        const int r = sceKernelGetThreadInfo(g_gameThread, &info);
        std::fprintf(stderr, "[vita] STALL: no frame presented for %d s after frame %llu; game thread info 0x%X: status 0x%X, wait type 0x%X, wait id 0x%X, "
                             "run clocks %llu; retraces %u; audio queued %u frames\n",
                     quiet, static_cast<unsigned long long>(frames), static_cast<unsigned>(r), static_cast<unsigned>(info.status),
                     static_cast<unsigned>(info.waitType), static_cast<unsigned>(info.waitId), static_cast<unsigned long long>(info.runClocks),
                     VIGetRetraceCount ? VIGetRetraceCount() : 0u, VitaAudio::GetStats().queuedFrames);
        std::fflush(stderr);
    }
    return 0;
}

// ---- the console wakes up (1.2) and keep-awake during boot/compiles/harness (int33) --------------------------------------
// After the system suspended the game (the Home menu, standby) the audio output port can be dead or silent; the output thread opens it again when told that
// the console woke up (np_vita_audio.cpp: VitaAudio::NotifyResume; it also reopens on its own when sceAudioOutOutput fails). This thread owns the power
// callback (the system runs it from sceKernelDelayThreadCB's wait) and also sends sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT) once a second ONLY while
// the boot loading screen is up, before frame 2, while a Cg shader is actively compiling, or during an unattended harness run — preventing VitaOS's ~15 s
// foreground auto-suspend without preventing normal OLED dimming/sleep during idle player sessions. MSC_AUDIO_RESUME=0 skips only the audio reopen.
extern "C" unsigned np_vita_wake_epoch(void) { return g_wakeEpoch.load(std::memory_order_relaxed); }   // (wave 14: the disc layer's longer retry window after a resume, dvd_native.cpp)
extern "C" void NpVitaClockResume(void);
// Only the PowerWatch thread runs this callback. Coalesce notices until its
// callback-aware wait returns, keeping stdio/sceIo locks out of the callback.
static std::atomic<unsigned> g_pendingSuspend{0}, g_pendingResume{0};
static std::atomic<bool> g_audioResumeSent{false};
static std::atomic<SceUID> g_powerEvent{-1};
static int PowerCallback(int, int, int powerInfo, void*) {
    if (powerInfo & (SCE_POWER_CB_APP_SUSPEND | SCE_POWER_CB_SYSTEM_SUSPEND | SCE_POWER_CB_THERMAL_SUSPEND | SCE_POWER_CB_LOW_BATTERY_SUSPEND)) {
        // Stop hardware actuators directly with zero stdio/getenv/slot mutations (callback-safe).
        SceCtrlActuator zero{};
        for (int p = 0; p < 5; ++p) sceCtrlSetActuator(p, &zero);
        VitaInput::NotifyPowerSuspend();   // D22-12: invalidate cached rumble state atomically
        g_audioResumeSent.store(false, std::memory_order_release);   // D22-6: re-arm single audio resume notice for next wake
        g_pendingSuspend.fetch_or(static_cast<unsigned>(powerInfo), std::memory_order_acq_rel);
        const SceUID ev = g_powerEvent.load(std::memory_order_acquire);
        if (ev >= 0) sceKernelSetEventFlag(ev, 1u);
    }
    constexpr int kFinalResume = SCE_POWER_CB_APP_RESUME | SCE_POWER_CB_SYSTEM_RESUME | SCE_POWER_CB_AFTER_SYSTEM_RESUME;
    if (powerInfo & (kFinalResume | SCE_POWER_CB_APP_RESUMING | SCE_POWER_CB_SYSTEM_RESUMING)) {
        g_wakeEpoch.fetch_add(1, std::memory_order_relaxed);   // (StallWatch: the quiet time of a console that slept is not a stall)
        g_pendingResume.fetch_or(static_cast<unsigned>(powerInfo), std::memory_order_acq_rel);
        if (powerInfo & kFinalResume) {
            // D22-6: coalesce APP_RESUME / SYSTEM_RESUME / AFTER_SYSTEM_RESUME into one audio reopen per wake.
            if (g_audioResumeOn.load(std::memory_order_relaxed) && !g_audioResumeSent.exchange(true, std::memory_order_acq_rel)) {
                VitaAudio::NotifyResume();
            }
            NpVitaClockResume();
        }
        const SceUID ev = g_powerEvent.load(std::memory_order_acquire);
        if (ev >= 0) sceKernelSetEventFlag(ev, 1u);
    }
    return 0;
}
static bool MovieKeepAwakeNow() {
    static unsigned int lastTick = 0;
    static int quietSec = 0;
    static bool wasActive = false;
    if (!NpVitaMovieActive || NpVitaMovieActive() == 0) {
        wasActive = false;
        quietSec = 0;
        return false;
    }
    const unsigned int cur = NpVitaMovieProgress ? NpVitaMovieProgress() : 0u;
    if (!wasActive || cur != lastTick) {
        wasActive = true;
        lastTick = cur;
        quietSec = 0;
        return true;
    }
    // Allow brief buffering up to 5 s, then release keep-awake so a stalled movie can never burn in OLED.
    return ++quietSec <= 5;
}
// PLT-6: return -1 for no keep-awake, SCE_KERNEL_POWER_TICK_DEFAULT only for active movies/harness,
// and SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND for boot / shader compiles so the OLED can still dim.
static int KeepAwakeTickType() {
    if (VitaConsole::FatalShown()) return -1;
    if (g_settingsActive.load(std::memory_order_acquire)) return -1;
    if (g_harnessKeepAwake.load(std::memory_order_relaxed) || MovieKeepAwakeNow())
        return SCE_KERNEL_POWER_TICK_DEFAULT;
    if (VitaBootScreen::Active() ||
        VitaPlatform::FrameCount() < 2 ||
        (VgxShaderCompiling && VgxShaderCompiling() != 0))
        return SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND;
    return -1;
}
static int PowerWatch(SceSize, void*) {
    if (VitaMem::RegisterThread) VitaMem::RegisterThread("np_powerwatch");
    const SceUID ev = sceKernelCreateEventFlag("np_power_ev", 0, 0, nullptr);
    if (ev >= 0) g_powerEvent.store(ev, std::memory_order_release);
    const SceUID cb = sceKernelCreateCallback("np_power_cb", 0, PowerCallback, nullptr);
    const int r = cb >= 0 ? scePowerRegisterCallback(cb) : cb;
    if (r < 0) {
        if (cb >= 0) sceKernelDeleteCallback(cb);
        std::fprintf(stderr, "[vita] the power callback was not registered (0x%08X): the audio port is reopened only when it reports an error\n", static_cast<unsigned>(r));
    }
    if (const int tick = KeepAwakeTickType(); tick >= 0) sceKernelPowerTick(static_cast<SceKernelPowerTickType>(tick));
    uint64_t lastPowerTickUs = sceKernelGetProcessTimeWide();
    uint64_t audioResumeQuietAtUs = 0;
    for (;;) {
        if (ev >= 0) {
            unsigned timeout = 1000 * 1000;
            const int rc = sceKernelWaitEventFlagCB(ev, 1u, SCE_EVENT_WAITOR | SCE_EVENT_WAITCLEAR_PAT, nullptr, &timeout);
            if (rc < 0 && rc != static_cast<int>(SCE_KERNEL_ERROR_WAIT_TIMEOUT)) sceKernelDelayThreadCB(1000 * 1000);
        } else {
            sceKernelDelayThreadCB(1000 * 1000);
        }
        const uint64_t nowUs = sceKernelGetProcessTimeWide();
        if (nowUs - lastPowerTickUs >= 900000ull) {
            lastPowerTickUs = nowUs;
            if (const int tick = KeepAwakeTickType(); tick >= 0) sceKernelPowerTick(static_cast<SceKernelPowerTickType>(tick));
        }
        const unsigned susp = g_pendingSuspend.exchange(0, std::memory_order_acq_rel);
        const unsigned res = g_pendingResume.exchange(0, std::memory_order_acq_rel);
        if (susp) {
            audioResumeQuietAtUs = 0;
            std::fprintf(stderr, "[vita] power suspend (0x%08X)\n", susp);
            // PLT-2 / PLT-3: deferred off PowerCallback onto PowerWatch; if boot is past the startup
            // screen (frames >= 300), clear core3-launch.txt and the core-plan guard so an early
            // LiveArea close does not disable Core 3 or step down the plan on the next launch.
            if ((susp & SCE_POWER_CB_APP_SUSPEND) && !VitaBootScreen::Active() && VitaPlatform::FrameCount() >= 300) {
                if (VitaThreads::ClearCore3MarkerOnExit) VitaThreads::ClearCore3MarkerOnExit();
                VitaPlan::Heartbeat(900);
            }
        }
        if (res) {
            audioResumeQuietAtUs = nowUs + 2000000ull;   // re-arm coalescing after 2 s quiet if another wake arrives without a suspend callback
            std::fprintf(stderr, "[vita] power resume (0x%08X)\n", res);
        } else if (audioResumeQuietAtUs != 0 && nowUs >= audioResumeQuietAtUs) {
            audioResumeQuietAtUs = 0;
            g_audioResumeSent.store(false, std::memory_order_release);
        }
    }
    return 0;
}

namespace VitaPlatform {

bool SettingsActive() { return g_settingsActive.load(std::memory_order_acquire); }

bool BeginSettings() {
    if (!OSDisableInterrupts || !OSRestoreInterrupts || !np_time_pause || !vgxn_vita_wait_idle) return false;
    if (NpFsJoin) NpFsJoin();
    if (!vgxn_vita_wait_idle()) {
        std::fprintf(stderr, "[settings] display could not be drained; game left running\n");
        return false;
    }
    std::memset(&g_settingsPreviousFrame, 0, sizeof(g_settingsPreviousFrame));
    g_settingsPreviousFrame.size = sizeof(g_settingsPreviousFrame);
    if (sceDisplayGetFrameBuf(&g_settingsPreviousFrame, SCE_DISPLAY_SETBUF_NEXTFRAME) < 0 || !g_settingsPreviousFrame.base) return false;
    // The game's OS threads share its scheduler; callbacks (VI, audio, disc and
    // alarms) share this lock. Raw Vita input/file/display calls do not need it.
    g_settingsInterrupts = OSDisableInterrupts();
    np_time_pause(1);
    if (!VitaAudio::Pause(true)) {
        np_time_pause(0);
        OSRestoreInterrupts(g_settingsInterrupts);
        return false;
    }
    g_settingsActive.store(true, std::memory_order_release);
    NpVitaStopAllRumble();
    std::fprintf(stderr, "[settings] game paused at frame %llu\n", static_cast<unsigned long long>(FrameCount()));
    return true;
}

void EndSettings() {
    VitaInput::Raw raw;
    g_settingsReleaseButtons.store(VitaInput::Read(raw) ? raw.buttons : 0, std::memory_order_release);
    sceDisplaySetFrameBuf(&g_settingsPreviousFrame, SCE_DISPLAY_SETBUF_NEXTFRAME);
    sceDisplayWaitVblankStart();
    np_time_pause(0);
    VitaAudio::Pause(false);
    g_settingsActive.store(false, std::memory_order_release);
    OSRestoreInterrupts(g_settingsInterrupts);
}

// Returns how many of the five hooks were available (5 = SDK layer and renderer both linked).
int WireSdkAndRenderer() {
    int wired = 0;
    if (NpSdk_SetAudioSink) {
        static const NpAudioSink sink = {SinkOpen, SinkWrite, SinkClose};
        NpSdk_SetAudioSink(&sink);
        ++wired;
    }
    if (NpSdk_SetInputSource) { NpSdk_SetInputSource(InputSource); ++wired; }
    if (NpSdk_SetRumbleSink) { NpSdk_SetRumbleSink(RumbleSink); }
    if (NpSdk_SetQuitHook) { NpSdk_SetQuitHook(QuitHook); ++wired; }
    if (np_plat_set_thread_hook) np_plat_set_thread_hook(ThreadHook);
    if (vgxn_vita_set_services) {
        static const vgxn_vita_services services = {
            sizeof(vgxn_vita_services), VgxBootStage, VgxMemCheckpoint, VgxCoreMask, VgxPin,
            VgxConsoleOwns, VgxSetOwner, VgxPixels, VgxButtons, VgxBootCompose, VgxBootProgress};
        vgxn_vita_set_services(&services);
        ++wired;
    }
    // int33: start PowerWatch BEFORE np_gx_start so VitaOS cannot auto-suspend during shader warm-up or renderer init.
    g_harnessKeepAwake.store(NpHarnessActive() && (NpHarnessOwnsPad() != 0 || HasMaxFramesEnv()), std::memory_order_relaxed);
    if (const char* e = std::getenv("MSC_AUDIO_RESUME"); e && std::strcmp(e, "0") == 0)
        g_audioResumeOn.store(false, std::memory_order_relaxed);
    else
        g_audioResumeOn.store(true, std::memory_order_relaxed);
    {
        const SceUID t = sceKernelCreateThread("np_powerwatch", PowerWatch, 0x10000100 + 30, 16 * 1024, 0, 0x40000, nullptr);   // core 2, priority 190
        const int r = t >= 0 ? sceKernelStartThread(t, 0, nullptr) : t;
        if (r < 0) std::fprintf(stderr, "[vita] the power watch thread did not start (0x%08X): the audio port is reopened only when it reports an error\n", static_cast<unsigned>(r));
    }
    // The 960 x 544 surface (NPR2's request, docs/wave2-NPR2.md section 3): the glue's dynamic aspect widens the game's 16:9 3D projections to the
    // shape of the surface the picture is shown on (np_gx_surface_size), and vgx's Vita host takes "wider than 4:3" for the game's widescreen
    // mode: picture stretched over the whole screen. With the game in 4:3 (NP_WIDESCREEN=0) the surface is the 640 x 480 box (bars at the sides).
    // Without this call GXInit starts the renderer with a NULL config = 640 x 480: the full-screen picture would be a 725 x 544 box.
    if (np_gx_start) {
        const char* w = std::getenv("NP_WIDESCREEN");
        const bool wide = !w || !*w || std::atoi(w) != 0;
        np_gx_config cfg;
        std::memset(&cfg, 0, sizeof(cfg));
        cfg.size = sizeof(cfg);
        cfg.surface_width = wide ? 960 : 640;
        cfg.surface_height = wide ? 544 : 480;
        cfg.array_default_le = 0;
        std::fprintf(stderr, "[vita] renderer start-up: surface %d x %d (the game's widescreen mode is %s)\n", cfg.surface_width, cfg.surface_height, wide ? "on" : "off");
        const int ok = np_gx_start(&cfg);
        std::fprintf(stderr, "[vita] renderer start-up %s\n", ok ? "done" : "FAILED");
        if (!ok) {
            // 1.3: say what is wrong instead of letting GXInit abort() into the system's crash screen (the renderer's own reason is in the log).
            NpStartupCheck::Message problem;
            NpStartupCheck::RendererFailed(NpStartupCheck::CompilerPresent([](const char* path) { SceIoStat st; return sceIoGetstat(path, &st) >= 0; }), problem,
                                          vgxn_vita_start_failure ? vgxn_vita_start_failure() : 0);
            ShowFatal(problem.category, problem.details);
            sceKernelExitProcess(1);
        }
        ++wired;
    }
    if (const char* e = std::getenv("MSC_VITA_STALLWATCH"); !e || std::strcmp(e, "0") != 0) {
        g_gameThread = sceKernelGetThreadId();
        // (17 Oct: the priority was default + 40 = 200, past the lowest a user thread may have (191): the thread was never created, so the
        //  core plan's guard was never cleared and every start stepped down a plan, C -> Cn -> A -> S, on the maintainer console.)
        const SceUID t = sceKernelCreateThread("np_stallwatch", StallWatch, 0x10000100 + 30, 16 * 1024, 0, 0x40000, nullptr);   // core 2, priority 190
        const int r = t >= 0 ? sceKernelStartThread(t, 0, nullptr) : t;
        if (r < 0) std::fprintf(stderr, "[vita] the stall watch thread did not start (0x%08X): no stall report, and the core plan's guard is not cleared\n", static_cast<unsigned>(r));
    }
    VitaSampler::Start();   // diag13: MSC_SAMPLER=1 (default off), the on-console pc sampler; this is the game thread
    std::fprintf(stderr, "[vita] wiring: SDK audio sink %s, input source %s, rumble sink %s, quit hook %s, renderer services %s\n",
                 NpSdk_SetAudioSink ? "set" : "(SDK layer not linked)", NpSdk_SetInputSource ? "set" : "-",
                 NpSdk_SetRumbleSink ? "set" : "-", NpSdk_SetQuitHook ? "set" : "-",
                 vgxn_vita_set_services ? "set" : "(renderer not linked)");
    return wired;
}

}  // namespace VitaPlatform

#endif  // __vita__
