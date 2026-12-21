// Wave 3 Single-Player Pacing Unit & Integration Test:
//   1. MSC_LOCK60_DEADLINE_RET=1 (fast cost-fit 30 -> 60 return in Lock60Hold, isolated >=40 ms spike tolerance, 5 s anti-flap backoff)
//   2. MSC_SIM_EXACT=1 (SimExact drift monitor + forward-runaway cap at retraceElapsed + 20 ms while preserving debt catch-up)
//   3. MSC_SPIKE_ABSORB=2 (credit-only 60 Hz FE spike absorber in np_spike_absorb.h + BackPressureGate() / BackPressure::Waits() 2 -> 3)
//   4. Lockstep Gate Proof: ALL 3 features + BackPressureGate() are 100% inert when NpLanActive() || NpFpsNetOrRecorded()
//      (bit-exact trace comparison with all 3 flags ON vs OFF under both LAN and Network/Recorded modes).
#define NP_NATIVE 1
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/wait.h>
#include <unistd.h>

#include "../../platform/compat/np_fps.cpp"

namespace {

int64_t g_nowNs = 1000000000ll;
unsigned long g_retrace = 1000;
int g_vcount = 1000;
uint64_t g_sent = 0, g_shown = 0;
uint32_t g_waits = 0;
bool g_advanceShownOnWait = false;
bool g_lan = false;
bool g_netOrRec = false;
double g_cpu[4] = {0, 0, 0, 0};
float g_gpuMin = 12.0f;
int g_dummySession = 1;
int g_dummyRec = 1;

int g_fail = 0;
int g_checks = 0;

void Check(bool ok, const char* what)
{
    ++g_checks;
    if (!ok)
    {
        ++g_fail;
        std::printf("FAIL: %s\n", what);
        std::fflush(stdout);
    }
}

int FakeProbe(NpFpsProbeOut* o)
{
    for (int c = 0; c < 4; ++c)
    {
        o->cpuMs[c] = g_cpu[c];
        o->timeMs[c] = 0.0;
    }
    o->gameCore = 0;
    return 1;
}

double FakeThreadMs() { return static_cast<double>(g_nowNs) * 1e-6; }

} // namespace

// Hook weak symbols used by np_fps.cpp
extern "C" {
int64_t NpMonotonicNs(void) { return g_nowNs; }
int NpVirtualTimeActive(void) { return 0; }
unsigned long VIGetRetraceCount(void) { return g_retrace; }
uint32_t NpVI_GetRetraceCount(void) { return static_cast<uint32_t>(g_retrace); }
void VIWaitForRetrace(void)
{
    ++g_retrace;
    ++g_vcount;
    ++g_waits;
    g_nowNs += 16683333ll;
    if (g_advanceShownOnWait) ++g_shown;
}
void NpLatLatch(void) { ++g_sent; }
uint64_t NpLatHandedOverTag(void) { return g_sent; }
uint64_t NpLatShownTag(void) { return g_shown; }
int sceDisplayGetVcount(void) { return g_vcount; }
float VgxGpuMinMs(void) { return g_gpuMin; }
int g_npGsOn = 0;
int NpGsEnter(int) { return -1; }
void NpGsLeave(int) {}
}

bool NpLanActive() { return g_lan; }
void* g_pNetworkSessionBase = &g_dummySession;
void* gNetworkInputRecording = &g_dummyRec;
bool IsNetworkOrRecordedGame() { return g_netOrRec; }

namespace {

static const double kR = 1001.0 / 60000.0;

// Helper to build a FrameIn for pure Auto unit tests
npfps::FrameIn MakeFrame(double& t, double iv, double workMs, double feMs, double beMs, double gpuMs, bool sp, int steps = 1)
{
    t += iv;
    npfps::FrameIn f;
    std::memset(&f, 0, sizeof f);
    f.now = t;
    f.interval = iv;
    f.steps = steps;
    f.simMs = steps * 4.5;
    f.costsValid = true;
    f.gameCore = 0;
    f.cpuMs[0] = workMs;
    f.cpuMs[1] = feMs > beMs ? feMs : beMs;
    f.scene = 2u;
    f.sceneClass = 0;
    f.gpuMinMs = gpuMs;
    f.workMs = workMs;
    f.feMs = feMs;
    f.beMs = beMs;
    f.singlePlayer = sp;
    return f;
}

// Drive Auto from 60 -> 30 via slow delivered rate (< 36 fps over 2 s fast window)
void DropTo30(npfps::Auto& ctl, double& t, bool sp)
{
    for (int i = 0; i < 120 && ctl.Current() == npfps::kPolicy60; ++i)
    {
        npfps::FrameIn f = MakeFrame(t, 0.045, 22.0, 14.0, 12.0, 14.0, sp, 2);
        ctl.Frame(f);
    }
}

// ----------------------------------------------------------------------------
// PART 1: Pure unit tests for MSC_LOCK60_DEADLINE_RET (np_fps_ctl.h)
// ----------------------------------------------------------------------------
void TestDeadlineRetPure()
{
    // A1: Fast return after 3 quiet fitting seconds (floor 3.0 s) vs baseline waiting 10 s + 8 s
    {
        npfps::Config cFast = npfps::Config::Lock60Hold();
        cFast.dlRet = true;
        npfps::Config cBase = npfps::Config::Lock60Hold();
        cBase.dlRet = false;

        npfps::Auto aFast(cFast), aBase(cBase);
        double tF = 0.0, tB = 0.0;
        // Settle scene at 60 first
        for (int i = 0; i < 40; ++i)
        {
            aFast.Frame(MakeFrame(tF, kR, 12.0, 10.0, 10.0, 12.0, true, 1));
            aBase.Frame(MakeFrame(tB, kR, 12.0, 10.0, 10.0, 12.0, true, 1));
        }
        DropTo30(aFast, tF, true);
        DropTo30(aBase, tB, true);
        Check(aFast.Current() == npfps::kPolicy30 && aBase.Current() == npfps::kPolicy30,
              "dlRet A1: both controllers dropped to 30 relief");

        const double dropT = tF;
        double retTime = -1.0;
        // Feed fitting 30 Hz frames with GPU=17.5 ms (<= 18.5 ms deadline, > 15.5 ms CPU limit!)
        // and game work = 13.0 (1 step = 4.5 + base 8.5 -> u.game = 13.0 <= 15.5 ms), fe=12.0, be=11.0.
        // Once aFast switches back to 60, feed 60 Hz frames (kR) to aFast while aBase remains at 30 Hz.
        for (int i = 0; i < 150; ++i)
        {
            const bool fAt60 = (aFast.Current() == npfps::kPolicy60);
            npfps::FrameIn ff = MakeFrame(tF, fAt60 ? kR : 2.0 * kR, fAt60 ? 13.0 : 17.5, 12.0, 11.0, 17.5, true, fAt60 ? 1 : 2);
            npfps::Decision d = aFast.Frame(ff);
            if (d.switched && d.policy == npfps::kPolicy60 && retTime < 0.0) retTime = tF - dropT;
            aBase.Frame(MakeFrame(tB, 2.0 * kR, 17.5, 12.0, 11.0, 17.5, true, 2));
        }
        Check(aFast.Current() == npfps::kPolicy60 && aFast.DlReturns() == 1u,
              "dlRet A1: fast cost-fit returns to 60 (even with GPU 17.5 ms <= 18.5 ms)");
        Check(retTime >= 2.99 && retTime <= 3.5,
              "dlRet A1: fast return occurs right after 3.0 s floor + 3 fitting seconds");
        Check(aBase.Current() == npfps::kPolicy30,
              "dlRet A1: baseline (dlRet=0) stays at 30 during 5 s (must wait 10 s + 8 s)");
    }

    // A2: Rejects CPU > 15.5 ms or GPU > 18.5 ms
    {
        npfps::Config c = npfps::Config::Lock60Hold();
        c.dlRet = true;
        // GPU 19.2 ms (> 18.5 ms) must not fast-return
        npfps::Auto aGpu(c);
        double t = 0.0;
        for (int i = 0; i < 20; ++i) aGpu.Frame(MakeFrame(t, kR, 12.0, 10.0, 10.0, 12.0, true, 1));
        DropTo30(aGpu, t, true);
        for (int i = 0; i < 180; ++i) aGpu.Frame(MakeFrame(t, 2.0 * kR, 17.0, 12.0, 11.0, 19.2, true, 2));
        Check(aGpu.Current() == npfps::kPolicy30 && aGpu.DlReturns() == 0u,
              "dlRet A2: GPU 19.2 ms (> 18.5 ms) blocks fast return");

        // FE 16.0 ms (> 15.5 ms) must not fast-return
        npfps::Auto aFe(c);
        t = 0.0;
        for (int i = 0; i < 20; ++i) aFe.Frame(MakeFrame(t, kR, 12.0, 10.0, 10.0, 12.0, true, 1));
        DropTo30(aFe, t, true);
        for (int i = 0; i < 180; ++i) aFe.Frame(MakeFrame(t, 2.0 * kR, 17.0, 16.0, 11.0, 15.0, true, 2));
        Check(aFe.Current() == npfps::kPolicy30 && aFe.DlReturns() == 0u,
              "dlRet A2: FE 16.0 ms (> 15.5 ms) blocks fast return");

        // BE 16.0 ms (> 15.5 ms) must not fast-return
        npfps::Auto aBe(c);
        t = 0.0;
        for (int i = 0; i < 20; ++i) aBe.Frame(MakeFrame(t, kR, 12.0, 10.0, 10.0, 12.0, true, 1));
        DropTo30(aBe, t, true);
        for (int i = 0; i < 180; ++i) aBe.Frame(MakeFrame(t, 2.0 * kR, 17.0, 12.0, 16.0, 15.0, true, 2));
        Check(aBe.Current() == npfps::kPolicy30 && aBe.DlReturns() == 0u,
              "dlRet A2: BE 16.0 ms (> 15.5 ms) blocks fast return");
    }

    // A3: Isolated >= 40 ms spike doesn't reset streak; two spikes in one second DO reset streak
    {
        npfps::Config c = npfps::Config::Lock60Hold();
        c.dlRet = true;
        npfps::Auto a(c);
        double t = 0.0;
        for (int i = 0; i < 20; ++i) a.Frame(MakeFrame(t, kR, 12.0, 10.0, 10.0, 12.0, true, 1));
        DropTo30(a, t, true);
        // 2 quiet fitting seconds (60 frames at 30 Hz = 2.002 s)
        for (int i = 0; i < 60; ++i) a.Frame(MakeFrame(t, 2.0 * kR, 17.5, 12.0, 11.0, 16.0, true, 2));
        Check(a.DlFitStreak() == 2 && a.Current() == npfps::kPolicy30, "dlRet A3: 2 quiet fitting seconds accumulated");
        // 3rd second: 1 isolated 48 ms spike among 29 fitting frames -> streak preserved at 2 (not reset to 0!)
        for (int i = 0; i < 30; ++i)
        {
            const bool spk = (i == 10);
            a.Frame(MakeFrame(t, spk ? 0.048 : 2.0 * kR, spk ? 48.0 : 17.5, 12.0, 11.0, 16.0, true, 2));
        }
        Check(a.DlEvents() == 1u && a.DlFitStreak() == 2 && a.Current() == npfps::kPolicy30,
              "dlRet A3: single >= 40 ms spike tolerated as isolated event without resetting streak");
        // 4th second: 1 more quiet fitting second -> streak reaches 3 -> fast return!
        for (int i = 0; i < 31 && a.Current() == npfps::kPolicy30; ++i)
        {
            a.Frame(MakeFrame(t, 2.0 * kR, 17.5, 12.0, 11.0, 16.0, true, 2));
        }
        Check(a.Current() == npfps::kPolicy60 && a.DlReturns() == 1u,
              "dlRet A3: single fitting second after isolated spike completes return to 60");

        // Verify TWO spikes in the same second DO reset streak
        npfps::Auto a2(c);
        t = 0.0;
        for (int i = 0; i < 20; ++i) a2.Frame(MakeFrame(t, kR, 12.0, 10.0, 10.0, 12.0, true, 1));
        DropTo30(a2, t, true);
        for (int i = 0; i < 60; ++i) a2.Frame(MakeFrame(t, 2.0 * kR, 17.5, 12.0, 11.0, 16.0, true, 2));
        Check(a2.DlFitStreak() == 2, "dlRet A3b: streak == 2 before double-spike second");
        for (int i = 0; i < 30; ++i)
        {
            const bool spk = (i == 5 || i == 20);
            a2.Frame(MakeFrame(t, spk ? 0.048 : 2.0 * kR, spk ? 48.0 : 17.5, 12.0, 11.0, 16.0, true, 2));
        }
        Check(a2.DlFitStreak() == 0 && a2.DlEvents() == 0u,
              "dlRet A3b: two >= 40 ms spikes in one second reset streak to 0");
    }

    // A4: Anti-flap backoff: drop within 5 s of fast-return disables fast-return for next hold; normal climb re-arms!
    {
        npfps::Config c = npfps::Config::Lock60Hold();
        c.dlRet = true;
        npfps::Auto a(c);
        double t = 0.0;
        for (int i = 0; i < 20; ++i) a.Frame(MakeFrame(t, kR, 12.0, 10.0, 10.0, 12.0, true, 1));
        DropTo30(a, t, true);
        // Fast-return after 3 s
        for (int i = 0; i < 100 && a.Current() == npfps::kPolicy30; ++i)
            a.Frame(MakeFrame(t, 2.0 * kR, 17.5, 12.0, 11.0, 16.0, true, 2));
        Check(a.Current() == npfps::kPolicy60 && a.DlReturns() == 1u && a.DlArmed(),
              "dlRet A4: first fast-return succeeded");
        // Drop back to 30 within ~2.1 s (< 5.0 s!) -> flap!
        DropTo30(a, t, true);
        Check(a.Current() == npfps::kPolicy30 && a.DlFlaps() == 1u && !a.DlArmed(),
              "dlRet A4: drop within 5 s triggers anti-flap disarm");
        // Next hold: feed 9.0 s (270 frames at 30 Hz, well past 3.0 s fast-return, just before 10.0 s normal holdMin!)
        // Fast-return MUST stay disabled throughout the hold!
        for (int i = 0; i < 270; ++i)
            a.Frame(MakeFrame(t, 2.0 * kR, 17.5, 12.0, 11.0, 16.0, true, 2));
        Check(a.Current() == npfps::kPolicy30 && a.DlReturns() == 1u && !a.DlArmed(),
              "dlRet A4: fast-return stays disabled past 3 s..9 s during next hold (no flap)");
        // Complete the normal hold60 wait (10 s holdMin + 240 pics / 8 s proof) -> normal climb succeeds and re-arms!
        for (int i = 0; i < 300 && a.Current() == npfps::kPolicy30; ++i)
            a.Frame(MakeFrame(t, 2.0 * kR, 17.5, 12.0, 11.0, 16.0, true, 2));
        Check(a.Current() == npfps::kPolicy60 && a.DlReturns() == 1u && a.DlArmed(),
              "dlRet A4: normal hold60 proof completes climb and re-arms fast-return");
    }

    // A4b (Carbon #3 Blocker #1): 42 fps slow-window fall (~5.2 s > old 5.0 s window!) must trigger anti-flap AND respect stickyUntil_ backoff (no 8 s oscillation!)
    {
        npfps::Config c = npfps::Config::Lock60Hold();
        c.dlRet = true;
        npfps::Auto a(c);
        double t = 0.0;
        for (int i = 0; i < 20; ++i) a.Frame(MakeFrame(t, kR, 12.0, 10.0, 10.0, 12.0, true, 1));
        DropTo30(a, t, true);
        // Fast-return at +3.0 s
        for (int i = 0; i < 100 && a.Current() == npfps::kPolicy30; ++i)
            a.Frame(MakeFrame(t, 2.0 * kR, 17.5, 12.0, 11.0, 16.0, true, 2));
        Check(a.Current() == npfps::kPolicy60 && a.DlReturns() == 1u,
              "dlRet A4b: initial fast-return climbed to 60");
        const double climbT = t;
        // Run 42 fps (interval = 1/42 = 23.81 ms: >= 36 fps fastLimit, < 50 fps slowLimit -> falls via slowFull after ~5.2 s!)
        for (int i = 0; i < 400 && a.Current() == npfps::kPolicy60; ++i)
            a.Frame(MakeFrame(t, 1.0 / 42.0, 14.0, 12.0, 11.0, 15.0, true, 1));
        const double fallAge = t - climbT;
        Check(a.Current() == npfps::kPolicy30 && fallAge >= 5.0 && fallAge < 10.0,
              "dlRet A4b: 42 fps scene fell via slow window at ~5.2 s (> 5.0 s)");
        Check(a.DlFlaps() == 1u && !a.DlArmed() && a.HoldFails() >= 1u,
              "dlRet A4b: 42 fps slow-window fall caught as flap (dlRetFlapSecs=20 s) and disarmed");

        // Now simulate 45 seconds of a scene that looks fitting at 30 but runs 42 fps at 60:
        // Previously oscillated ~5-6 times every ~8 s; now must respect stickyUntil_ (10 s, 20 s, 40 s -> <= 2 climbs in 45 s)!
        const double tStart = t;
        int climbs = 0;
        while (t - tStart < 45.0)
        {
            const bool at60 = (a.Current() == npfps::kPolicy60);
            npfps::FrameIn f = at60 ? MakeFrame(t, 1.0 / 42.0, 14.0, 12.0, 11.0, 15.0, true, 1)
                                    : MakeFrame(t, 2.0 * kR, 17.5, 12.0, 11.0, 16.0, true, 2);
            npfps::Decision d = a.Frame(f);
            if (d.switched && d.policy == npfps::kPolicy60) ++climbs;
        }
        Check(climbs <= 2,
              "dlRet A4b: exponential stickyUntil_ respected after 42 fps flap (<= 2 climbs in 45 s, zero 8 s oscillation)");
    }

    // A6 (Carbon #3 Secondary #1): Missing GPU telemetry (dlWinGpuN_ == 0) or missing lane telemetry must NEVER trigger fast climb!
    {
        npfps::Config c = npfps::Config::Lock60Hold();
        c.dlRet = true;
        // gpuMinMs == 0.0 -> dlWinGpuN_ == 0
        npfps::Auto aNoGpu(c);
        double t = 0.0;
        for (int i = 0; i < 20; ++i) aNoGpu.Frame(MakeFrame(t, kR, 12.0, 10.0, 10.0, 12.0, true, 1));
        DropTo30(aNoGpu, t, true);
        for (int i = 0; i < 180; ++i) aNoGpu.Frame(MakeFrame(t, 2.0 * kR, 17.0, 11.0, 10.0, 0.0, true, 2));
        Check(aNoGpu.Current() == npfps::kPolicy30 && aNoGpu.DlReturns() == 0u && aNoGpu.DlFitStreak() == 0,
              "dlRet A6: missing GPU telemetry (dlWinGpuN_ == 0) blocks fast climb");

        // feMs == 0.0 && beMs == 0.0 -> no lane telemetry
        npfps::Auto aNoLanes(c);
        t = 0.0;
        for (int i = 0; i < 20; ++i) aNoLanes.Frame(MakeFrame(t, kR, 12.0, 10.0, 10.0, 12.0, true, 1));
        DropTo30(aNoLanes, t, true);
        for (int i = 0; i < 180; ++i) aNoLanes.Frame(MakeFrame(t, 2.0 * kR, 17.0, 0.0, 0.0, 14.0, true, 2));
        Check(aNoLanes.Current() == npfps::kPolicy30 && aNoLanes.DlReturns() == 0u && aNoLanes.DlFitStreak() == 0,
              "dlRet A6: missing FE & BE lane telemetry blocks fast climb");
    }

    // A5: 100% inert when singlePlayer == false (LAN / online / recorded)
    {
        npfps::Config c = npfps::Config::Lock60Hold();
        c.dlRet = true;
        npfps::Auto a(c);
        double t = 0.0;
        for (int i = 0; i < 20; ++i) a.Frame(MakeFrame(t, kR, 12.0, 10.0, 10.0, 12.0, false, 1));
        DropTo30(a, t, false);
        for (int i = 0; i < 240; ++i) a.Frame(MakeFrame(t, 2.0 * kR, 17.5, 12.0, 11.0, 16.0, false, 2));
        Check(a.Current() == npfps::kPolicy30 && a.DlReturns() == 0u && a.DlFitStreak() == 0,
              "dlRet A5: 100% inert when singlePlayer == false");
    }

    // A7 (PACE-1): 2.5 s climb grace with holdFastGrace=true shields fast-return from re-dropping at 2.0 s on a brief transient, while a collapse (<24 fps) still drops & counts as failed try.
    {
        npfps::Config c = npfps::Config::Lock60Hold();
        c.dlRet = true;
        c.holdFastGrace = true;
        npfps::Auto a(c);
        double t = 0.0;
        for (int i = 0; i < 20; ++i) a.Frame(MakeFrame(t, kR, 12.0, 10.0, 10.0, 12.0, true, 1));
        DropTo30(a, t, true);
        for (int i = 0; i < 110 && a.Current() == npfps::kPolicy30; ++i)
            a.Frame(MakeFrame(t, 2.0 * kR, 17.5, 12.0, 11.0, 16.0, true, 2));
        Check(a.Current() == npfps::kPolicy60 && a.DlReturns() == 1u, "PACE-1 A7: fast-return climbed to 60");
        // 1.0 s transient at 30 fps (33.3 ms, GPU 17.0 ms) then 1.8 s of clean 60 fps -> ~45 fps over 2.0 s (< 50 slowRate with busy GPU, >= 24 panicRate): 2.5 s climb grace keeps 60!
        for (int i = 0; i < 30; ++i)
            a.Frame(MakeFrame(t, 2.0 * kR, 14.0, 11.0, 10.0, 17.0, true, 1));
        for (int i = 0; i < 120; ++i)
            a.Frame(MakeFrame(t, kR, 12.0, 10.0, 10.0, 12.0, true, 1));
        Check(a.Current() == npfps::kPolicy60 && a.DlFlaps() == 0u,
              "PACE-1 A7: 2.5 s climb grace protects fast-return from 2.0 s transient re-drop");
    }

    // A8 (PACE-7): stickyOk uses recent failures within stickyWindow (180 s), not lifetime hFails_/dlFlaps_
    {
        npfps::Config c = npfps::Config::Lock60Hold();
        c.dlRet = true;
        npfps::Auto a(c);
        double t = 0.0;
        for (int i = 0; i < 20; ++i) a.Frame(MakeFrame(t, kR, 12.0, 10.0, 10.0, 12.0, true, 1));
        DropTo30(a, t, true);
        // First fast-return then immediate flap
        for (int i = 0; i < 110 && a.Current() == npfps::kPolicy30; ++i)
            a.Frame(MakeFrame(t, 2.0 * kR, 17.5, 12.0, 11.0, 16.0, true, 2));
        DropTo30(a, t, true);
        Check(a.DlFlaps() == 1u && !a.DlArmed(), "PACE-7 A8: recorded early-session fast-return flap");
        // Advance > 200 s (> stickyWindow 180 s) on a new match/scene at steady 60 (scene change re-arms dlArmed_)
        t += 200.0;
        npfps::FrameIn fNew = MakeFrame(t, kR, 12.0, 10.0, 10.0, 12.0, true, 1);
        fNew.scene = 99u; // new gameplay scene re-arms dlArmed_ and enters 60
        a.Frame(fNew);
        for (int i = 0; i < 40; ++i)
        {
            npfps::FrameIn f = MakeFrame(t, kR, 12.0, 10.0, 10.0, 12.0, true, 1);
            f.scene = 99u;
            a.Frame(f);
        }
        Check(a.Current() == npfps::kPolicy60 && a.DlArmed(), "PACE-7 A8: new scene > 180 s later starts at 60 with dlArmed");
        // One transient drop -> since the earlier flap is > 180 s old, stickyOk must be true and 3 s fast-return must work!
        for (int i = 0; i < 120 && a.Current() == npfps::kPolicy60; ++i)
        {
            npfps::FrameIn f = MakeFrame(t, 0.045, 22.0, 14.0, 12.0, 14.0, true, 2);
            f.scene = 99u;
            a.Frame(f);
        }
        Check(a.Current() == npfps::kPolicy30, "PACE-7 A8: dropped to 30 in later match");
        const double drop2T = t;
        double ret2 = -1.0;
        for (int i = 0; i < 150 && a.Current() == npfps::kPolicy30; ++i)
        {
            npfps::FrameIn f = MakeFrame(t, 2.0 * kR, 17.5, 12.0, 11.0, 16.0, true, 2);
            f.scene = 99u;
            npfps::Decision d = a.Frame(f);
            if (d.switched && d.policy == npfps::kPolicy60) ret2 = t - drop2T;
        }
        Check(a.Current() == npfps::kPolicy60 && a.DlReturns() == 2u && ret2 >= 2.99 && ret2 <= 3.6,
              "PACE-7 A8: after stickyWindow (180 s) elapses, 3 s fast-return works again without waiting full stickyUntil_");
    }
}

// ----------------------------------------------------------------------------
// PART 2: Pure unit tests for np_spike_absorb.h + BackPressure::Waits()
// ----------------------------------------------------------------------------
void TestSpikeAbsorbPure()
{
    npfps::SpikeAbsorbConfig sc;
    sc.on = true;
    npfps::SpikeAbsorb sa(sc);
    npfps::BackPressure bp;
    bp.After(0, 0, false, 1);
    // Clean 60 Hz frames until BackPressure settles at floor depth 2
    for (int i = 0; i < 60; ++i) bp.After(0, 1, true, 1);
    Check(bp.Depth() == 2u, "spike C1: BackPressure settles to floorDepth 2 at 60 Hz");

    uint64_t nowUs = 1000000ull;
    // 20 clean 60 Hz frames (FE = 11 ms, pending = 2) -> never armed, credit = 0 (zero steady-state latency!)
    for (int i = 0; i < 20; ++i)
    {
        nowUs += 16683ull;
        npfps::SpikePic p;
        p.nowUs = nowUs;
        p.rhythm60 = true;
        p.readyUs = 11000;
        p.pending = 2;
        npfps::SpikeVerdict v = sa.Observe(p, bp.GateDepth());
        Check(!v.spike && !sa.Armed(nowUs) && sa.Allowance(nowUs) == 0u,
              "spike C1: steady 60 Hz has zero arming and zero extra latency");
    }
    Check(bp.Waits(10, 7, 0, 1000, 0u) == true, "spike C1: without credit, pending 3 at depth 2 waits");

    // Isolated FE spike: 16 ms (+5 ms > 2.5 ms, <= 12 ms) -> arms & grants +1 credit (2 -> 3)!
    nowUs += 16683ull;
    {
        npfps::SpikePic p;
        p.nowUs = nowUs;
        p.rhythm60 = true;
        p.readyUs = 16000;
        p.pending = 3;
        npfps::SpikeVerdict v = sa.Observe(p, bp.GateDepth());
        Check(v.spike && v.absorbed && sa.Armed(nowUs), "spike C1: isolated FE spike (+5 ms) detected & armed");
        const unsigned credit = sa.Allowance(nowUs);
        Check(credit == 1u, "spike C1: +1 credit granted while armed with clean recent frames");
        Check(bp.Waits(10, 7, 0, 1000, credit) == false,
              "spike C1: BackPressure::Waits grants 2 -> 3 pending credit (no vblank stall)");
        Check(bp.Waits(11, 7, 0, 1000, credit) == true,
              "spike C1: pending 4 still waits even with +1 credit");
    }

    // Calm expiry after > 3.0 s without spikes -> credit returns to 0 (zero steady-state latency!)
    nowUs += 3100000ull;
    {
        npfps::SpikePic p;
        p.nowUs = nowUs;
        p.rhythm60 = true;
        p.readyUs = 11000;
        p.pending = 2;
        sa.Observe(p, bp.GateDepth());
        Check(!sa.Armed(nowUs) && sa.Allowance(nowUs) == 0u,
              "spike C1: credit expires back to 0 after holdUs (3 s) of calm");
    }

    // Hitch (> 12 ms above usual) must NOT arm
    nowUs += 16683ull;
    {
        npfps::SpikePic p;
        p.nowUs = nowUs;
        p.rhythm60 = true;
        p.readyUs = 28000; // +17 ms > 12 ms hitchUs
        p.pending = 2;
        npfps::SpikeVerdict v = sa.Observe(p, bp.GateDepth());
        Check(!v.spike && !sa.Armed(nowUs) && sa.GetStats().hitches >= 1u,
              "spike C1: major hitch (> 12 ms) is classified as hitch and does not arm");
    }

    // Sustained back-end queue pressure (>25% pending > baseDepth) revokes credit
    nowUs += 16683ull;
    {
        npfps::SpikeAbsorb sa2(sc);
        uint64_t t = 1000000ull;
        for (int i = 0; i < 10; ++i)
        {
            t += 16683ull;
            npfps::SpikePic p;
            p.nowUs = t; p.rhythm60 = true; p.readyUs = 11000; p.pending = 2;
            sa2.Observe(p, 2u);
        }
        // Trigger spike then keep pending == 3 on every frame
        for (int i = 0; i < 20; ++i)
        {
            t += 16683ull;
            npfps::SpikePic p;
            p.nowUs = t; p.rhythm60 = true; p.readyUs = (i == 0 ? 16000 : 11000); p.pending = 3;
            sa2.Observe(p, 2u);
        }
        Check(sa2.Allowance(t) == 0u, "spike C1: sustained pending > baseDepth revokes credit (pendRate >= 25 %)");
    }

    // Pause() / rhythm60 == false revokes credit immediately (30 Hz or non-SP)
    {
        npfps::SpikeAbsorb sa3(sc);
        uint64_t t = 1000000ull;
        for (int i = 0; i < 10; ++i) { t += 16683ull; npfps::SpikePic p; p.nowUs = t; p.rhythm60 = true; p.readyUs = 11000; p.pending = 2; sa3.Observe(p, 2u); }
        t += 16683ull;
        { npfps::SpikePic p; p.nowUs = t; p.rhythm60 = true; p.readyUs = 16000; p.pending = 2; sa3.Observe(p, 2u); }
        Check(sa3.Allowance(t) == 1u, "spike C1: armed at 60 Hz before Pause");
        sa3.Pause();
        Check(sa3.Allowance(t) == 0u, "spike C1: Pause() immediately revokes credit");
    }

    // Off config (default) is 100% inert
    {
        npfps::SpikeAbsorb saOff;
        npfps::SpikePic p;
        p.nowUs = 1000000ull; p.rhythm60 = true; p.readyUs = 16000; p.pending = 3;
        saOff.Observe(p, 2u);
        Check(!saOff.On() && !saOff.Armed(p.nowUs) && saOff.Allowance(p.nowUs) == 0u,
              "spike C1: default off config is 100% inert");
    }

    // PACE-2: sustained FE level shift (5 ms -> steady 9 ms) adapts usualUs_ and disarms after holdUs instead of latching at ~100% armed!
    {
        npfps::SpikeAbsorb saShift(sc);
        uint64_t t = 1000000ull;
        for (int i = 0; i < 60; ++i)
        {
            t += 16683ull;
            npfps::SpikePic p;
            p.nowUs = t; p.rhythm60 = true; p.readyUs = 5000; p.pending = 2;
            saShift.Observe(p, 2u);
        }
        Check(std::fabs(saShift.UsualUs() - 5000.0) < 50.0, "PACE-2: baseline starts at 5.0 ms");
        for (int i = 0; i < 600; ++i)
        {
            t += 16683ull;
            npfps::SpikePic p;
            p.nowUs = t; p.rhythm60 = true; p.readyUs = 9000; p.pending = 2;
            saShift.Observe(p, 2u);
        }
        const npfps::SpikeStats st = saShift.GetStats();
        Check(std::fabs(saShift.UsualUs() - 9000.0) < 100.0,
              "PACE-2: sustained 5 ms -> 9 ms level shift adapts usualUs_ to ~9.0 ms");
        Check(st.seen < 25u,
              "PACE-2: level shift stops classifying steady 9 ms frames as spikes after ~10 frames");
        Check(!saShift.Armed(t) && saShift.Allowance(t) == 0u,
              "PACE-2: after adapting and holdUs calm, credit returns to 0 (zero steady-state latency)");
    }
}

// ----------------------------------------------------------------------------
// PART 3: Real np_fps.cpp integration tests (run in clean forked child processes
//         so one-time getenv() switches initialize cleanly per scenario!)
// ----------------------------------------------------------------------------
int RunInChild(void (*fn)(int writeFd), uint32_t* outHash = nullptr)
{
    int pfd[2] = {-1, -1};
    if (outHash && pipe(pfd) != 0) return 1;
    std::fflush(stdout);
    std::fflush(stderr);
    pid_t pid = fork();
    if (pid < 0) return 1;
    if (pid == 0)
    {
        if (outHash) close(pfd[0]);
        g_fail = 0;
        g_checks = 0;
        fn(outHash ? pfd[1] : -1);
        if (outHash) close(pfd[1]);
        _exit(g_fail ? 1 : 0);
    }
    if (outHash)
    {
        close(pfd[1]);
        uint32_t h = 0;
        ssize_t n = read(pfd[0], &h, sizeof h);
        close(pfd[0]);
        if (n == sizeof h) *outHash = h;
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? 0 : 1;
}

// B1 + B2: Real np_fps.cpp SlipFrame() with MSC_SIM_EXACT=1
void ChildSimExact(int)
{
    setenv("MSC_FPS", "60", 1);
    setenv("MSC_BOOT_FPS", "0", 1);
    setenv("MSC_SLIP", "20", 1);
    setenv("MSC_SLIP_STEPS", "2", 1);
    setenv("MSC_SLIP_BUDGET_MS", "30", 1);
    setenv("MSC_CLOCK", "debt", 1);
    setenv("MSC_SIM_EXACT", "1", 1);
    setenv("MSC_LAT_BP", "0", 1);
    setenv("MSC_SPEED_LOG", "0", 1);

    g_lan = false;
    g_netOrRec = false;
    g_retrace = 1000;
    g_vcount = 1000;
    g_nowNs = 1000000000ll;

    // Prime frame 1
    NpFpsBeginFrame(0.016683f, 2u);

    // B1: Forward runaway: real = 25 ms per frame while hardware vcount only advances 1 refresh (16.683 ms)!
    double totalAdvMs = 0.0;
    for (int i = 0; i < 120; ++i)
    {
        g_retrace += 1;
        g_vcount += 1;
        g_nowNs += 16683333ll;
        NpFpsBeginFrame(0.025f, 2u);
        const float adv = NpSlipDelta(0.025f);
        totalAdvMs += static_cast<double>(adv) * 1000.0;
        double simAdv = 0, retMs = 0, maxAhead = 0, maxBehind = 0;
        unsigned caps = 0;
        NpFpsSimExactStats(&simAdv, &retMs, &maxAhead, &maxBehind, &caps);
        Check(simAdv <= retMs + 20.001, "simExact B1: simAdvanced never exceeds retraceElapsed + 20 ms");
    }
    {
        double simAdv = 0, retMs = 0, maxAhead = 0, maxBehind = 0;
        unsigned caps = 0;
        NpFpsSimExactStats(&simAdv, &retMs, &maxAhead, &maxBehind, &caps);
        Check(caps > 50u, "simExact B1: forward-runaway frames were actively capped");
        Check(maxAhead <= 20.001, "simExact B1: maxAhead <= 20 ms across 120 runaway frames");
        Check(totalAdvMs < retMs + 25.0, "simExact B1: NpSlipDelta total advance bounded by retraceElapsed + 1 step");
    }

    // Reset via non-gameplay frame (pause) then test B2: debt catch-up preserved when behind!
    NpFpsBeginFrame(0.016683f, 1u); // paused -> resets GameClock & SimExact

    // Steady 30 Hz (2 refreshes = 33.367 ms), then a 100 ms hitch (6 refreshes), then steady 30 Hz catch-up
    double totalBehindAdv = 0.0;
    unsigned capsBefore = 0;
    NpFpsSimExactStats(0, 0, 0, 0, &capsBefore);
    for (int i = 0; i < 60; ++i)
    {
        const bool hitch = (i == 10);
        const int dRef = hitch ? 6 : 2;
        const float dt = static_cast<float>(dRef * kR);
        g_retrace += static_cast<unsigned long>(dRef);
        g_vcount += dRef;
        g_nowNs += static_cast<int64_t>(dt * 1e9);
        NpFpsBeginFrame(dt, 2u);
        totalBehindAdv += static_cast<double>(NpSlipDelta(dt)) * 1000.0;
    }
    {
        double simAdv = 0, retMs = 0, maxAhead = 0, maxBehind = 0;
        unsigned capsAfter = 0;
        NpFpsSimExactStats(&simAdv, &retMs, &maxAhead, &maxBehind, &capsAfter);
        Check(capsAfter == capsBefore, "simExact B2: zero runaway caps during normal debt catch-up");
        Check(std::fabs(simAdv - retMs) < 1.0, "simExact B2: debt catch-up fully repays 100 ms hitch to 0 drift");
        Check(maxBehind >= 15.0, "simExact B2: hitch created real debt that was cleanly repaid");
        Check(totalBehindAdv > 0.0, "simExact B2: non-zero advance recorded");
    }

    // B3: Verify inert when NpFpsNetOrRecorded() == true (even with g_lan == false!)
    NpFpsBeginFrame(0.016683f, 1u);
    g_lan = false;
    g_netOrRec = true;
    unsigned capsNet0 = 0;
    NpFpsSimExactStats(0, 0, 0, 0, &capsNet0);
    for (int i = 0; i < 40; ++i)
    {
        g_retrace += 1;
        g_vcount += 1;
        g_nowNs += 16683333ll;
        NpFpsBeginFrame(0.025f, 2u);
        const float adv = NpSlipDelta(0.025f);
        Check(std::fabs(adv - 0.025f) < 1e-5f, "simExact B3: NpFpsNetOrRecorded() -> SimExact 100% inert (no cap)");
    }
    unsigned capsNet1 = 0;
    NpFpsSimExactStats(0, 0, 0, 0, &capsNet1);
    Check(capsNet1 == capsNet0, "simExact B3: zero SimExact caps under NpFpsNetOrRecorded()");

    // B4 (Carbon #3 Fix #4a): Zero total game time lost across transient lead shift (+2 refreshes then -2 refreshes)
    g_lan = false;
    g_netOrRec = false;
    NpFpsBeginFrame(0.016683f, 1u); // pause -> resets GameClock & SimExact
    {
        double totalInMs = 0.0;
        double totalAdvLeadMs = 0.0;
        // Run 10 steady frames, 1 lead-up frame (+2 refreshes = 3*kR), 4 steady frames, 2 lead-down frames (0.0 ms each)
        for (int i = 0; i < 17; ++i)
        {
            g_retrace += 1;
            g_vcount += 1;
            g_nowNs += 16683333ll;
            double basis;
            if (i == 10) basis = 3.0 * kR;       // +2 refreshes lead jump
            else if (i == 15 || i == 16) basis = 0.0; // -2 refreshes lead drop
            else basis = kR;
            g_smBasis = basis;
            SlipFrame(static_cast<float>(kR), 2u);
            const double advMs = static_cast<double>(NpSlipDelta(static_cast<float>(kR))) * 1000.0;
            totalInMs += basis * 1000.0;
            totalAdvLeadMs += advMs;
        }
        g_smBasis = -1.0;
        Check(std::fabs(totalAdvLeadMs - totalInMs) < 0.05,
              "simExact B4: zero total game time lost across +2/-2 refresh lead shift (carryMs payback exact)");
        Check(g_simExact.carryMs < 0.05,
              "simExact B4: carryMs fully drained after lead-down");
    }

    // B5 (Carbon #3 Fix #4b): Non-zero advance floor (>= 1 ms) when dVc == 0 while saturated at +20 ms cap (never freezes frame!)
    NpFpsBeginFrame(0.016683f, 1u);
    {
        // Saturate to +20 ms cap first
        for (int i = 0; i < 10; ++i)
        {
            g_retrace += 1;
            g_vcount += 1;
            g_nowNs += 16683333ll;
            NpFpsBeginFrame(0.025f, 2u);
        }
        // Now 3 frames with dVc == 0 (same vblank) and positive real = 16.683 ms
        for (int i = 0; i < 3; ++i)
        {
            g_nowNs += 2000000ll;
            NpFpsBeginFrame(static_cast<float>(kR), 2u);
            const float adv = NpSlipDelta(static_cast<float>(kR));
            Check(adv >= 0.00099f, "simExact B5: dVc == 0 while saturated never clamps positive advance to 0.0 ms (floor >= 1 ms)");
        }
    }

    // B6 (Carbon #3 Fix #4c): Negative sceDisplayGetVcount() return (< 0 error) is safely guarded & falls back to NpVI_GetRetraceCount
    NpFpsBeginFrame(0.016683f, 1u);
    {
        g_vcount = -1; // error return!
        for (int i = 0; i < 30; ++i)
        {
            g_retrace += 1;
            g_nowNs += 16683333ll;
            NpFpsBeginFrame(0.025f, 2u);
        }
        double simAdv = 0, retMs = 0, maxAhead = 0, maxBehind = 0;
        unsigned capsNeg = 0;
        NpFpsSimExactStats(&simAdv, &retMs, &maxAhead, &maxBehind, &capsNeg);
        Check(simAdv <= retMs + 20.001 && capsNeg > 0u,
              "simExact B6: negative sceDisplayGetVcount() safely falls back to NpVI_GetRetraceCount without wrap");
        g_vcount = static_cast<int>(g_retrace);
    }

    std::printf("wave3_pace_unit [SimExact]: %d checks, %d failed\n", g_checks, g_fail);
}

// C2: Real np_fps.cpp BackPressureGate() + MSC_SPIKE_ABSORB=2 + lockstep gap closure!
void ChildSpikeBp(int)
{
    setenv("MSC_FPS", "60", 1);
    setenv("MSC_BOOT_FPS", "0", 1);
    setenv("MSC_LAT_BP", "1", 1);
    setenv("MSC_SPIKE_ABSORB", "2", 1);
    setenv("MSC_SPEED_LOG", "0", 1);

    g_lan = false;
    g_netOrRec = false;
    g_retrace = 1000;
    g_vcount = 1000;
    g_nowNs = 1000000000ll;
    g_sent = 10;
    g_shown = 8;
    g_waits = 0;

    // Settle BackPressure to depth 2 at 60 Hz with clean FE = 11 ms
    for (int i = 0; i < 65; ++i)
    {
        g_retrace += 1;
        g_vcount += 1;
        g_nowNs += 16683333ll;
        NpLateLaneNote(0, 11.0f);
        NpFpsBeginFrame(static_cast<float>(kR), 2u);
        NpFpsSwapMode(3);
        NpFpsSwapWaitBegin();
        NpFpsSwapWaitEnd(); // increments g_sent
        g_shown = g_sent - 2u; // pending == 2 (steady 60 Hz)
        NpFpsLateWaitAfterSend();
    }
    Check(g_bp.Depth() == 2u, "spikeBp C2: BackPressure settled at floorDepth 2");
    Check(g_spikeAbsorb.Allowance(static_cast<uint64_t>(g_nowNs / 1000)) == 0u,
          "spikeBp C2: zero credit during clean steady-state 60 Hz");

    // Carbon #3 Fix #3: Staggered unchanged FE lane count MUST return -1 and NEVER mix Core 0 game busyMs into FE usualUs_!
    {
        const double usualBefore = g_spikeAbsorb.UsualUs();
        const uint32_t seenBefore = g_spikeAbsorb.GetStats().seen;
        // cnt != 0 and cnt == g_spikeFeSeen (no new NpLateLaneNote call!) -> SpikeFeReadyUs must return -1 even with huge Core 0 busyMs=18.5 ms
        Check(SpikeFeReadyUs(18.5) == -1,
              "spikeBp C2-Fix3: unchanged FE lane count returns -1 (no fallback to Core 0 game busyMs)");
        // Run 8 staggered frames with high Core 0 game time (18.5 ms) and NO new FE lane sample: usualUs_ untouched, 0 false spikes!
        for (int i = 0; i < 8; ++i)
        {
            g_retrace += 1;
            g_vcount += 1;
            g_nowNs += 16683333ll;
            // Notice: NO NpLateLaneNote(0, ...) call -> cnt stays equal to g_spikeFeSeen!
            NpFpsBeginFrame(0.0185f, 2u);
            NpFpsSwapMode(3);
            NpFpsSwapWaitBegin();
            NpFpsSwapWaitEnd();
            g_shown = g_sent - 2u;
            NpFpsLateWaitAfterSend();
        }
        Check(g_spikeAbsorb.GetStats().seen == seenBefore && !g_spikeAbsorb.Armed(static_cast<uint64_t>(g_nowNs / 1000)),
              "spikeBp C2-Fix3: staggered unchanged FE cnt never causes false spikes from Core 0 game time");
        Check(std::fabs(g_spikeAbsorb.UsualUs() - usualBefore) < 1e-6,
              "spikeBp C2-Fix3: staggered unchanged FE cnt does not pollute FE usualUs_");
    }

    // Verify BEFORE any spike (steady state, depth 2, slack 0 at 60 Hz): pending == 4 (> depth + 1 = 3) WAITS!
    {
        g_retrace += 1;
        g_vcount += 1;
        g_nowNs += 16683333ll;
        NpLateLaneNote(0, 11.0f);
        NpFpsBeginFrame(static_cast<float>(kR), 2u);
        g_sent = 200;
        g_shown = 196; // pending == 4 (> 2 + 1 = 3 -> uncredited waits 1 refresh!)
        g_advanceShownOnWait = true;
        const uint32_t w0 = g_waits;
        NpFpsLateWaitAfterSend();
        g_advanceShownOnWait = false;
        Check(g_waits == w0 + 1u,
              "spikeBp C2: uncredited steady-state 60 Hz waits when pending exceeds base depth + 1");
    }

    // Drive 6 clean on-time 60 Hz frames so onTime_ >= 4 and gap == 1 before injecting isolated FE spike
    for (int i = 0; i < 6; ++i)
    {
        g_retrace += 1;
        g_vcount += 1;
        g_nowNs += 16683333ll;
        NpLateLaneNote(0, 11.0f);
        NpFpsBeginFrame(static_cast<float>(kR), 2u);
        NpFpsSwapMode(3);
        NpFpsSwapWaitBegin();
        NpFpsSwapWaitEnd();
        g_shown = g_sent - 2u;
        NpFpsLateWaitAfterSend();
    }

    // Now inject an isolated FE spike (16 ms vs 11 ms usual) on an on-time frame with pending == 4!
    // +1 credit raises effDepth 2 -> 3 (hard backlog threshold 3 -> 4), avoiding the vblank wait!
    {
        g_retrace += 1;
        g_vcount += 1;
        g_nowNs += 16683333ll;
        NpLateLaneNote(0, 16.0f); // +5 ms FE spike!
        NpFpsBeginFrame(static_cast<float>(kR), 2u);
        g_sent = 300;
        g_shown = 296; // pending == 4 (uncredited would wait; +1 credit effDepth 2 -> 3 lets it pass!)
        g_advanceShownOnWait = true;
        const uint32_t wBefore = g_waits;
        NpFpsLateWaitAfterSend(); // calls BackPressureGate()!
        g_advanceShownOnWait = false;
        Check(g_waits == wBefore,
              "spikeBp C2: isolated 60 Hz FE spike grants +1 credit (2 -> 3) -> ZERO vblank wait!");
        Check(g_spikeAbsorb.Armed(static_cast<uint64_t>(g_nowNs / 1000)) &&
              g_spikeAbsorb.Allowance(static_cast<uint64_t>(g_nowNs / 1000)) == 1u,
              "spikeBp C2: SpikeAbsorb armed and granting credit == 1");
    }

    // Lockstep gap closure test 1: NpFpsNetOrRecorded() == true (g_lan == false!) MUST disable BackPressureGate() & pause SpikeAbsorb!
    {
        g_lan = false;
        g_netOrRec = true;
        g_sent = 400;
        g_shown = 395; // pending == 5 (would definitely wait if BackPressureGate ran!)
        const uint32_t wBefore = g_waits;
        const bool bpRan = BackPressureGate();
        Check(!bpRan, "spikeBp C2: BackPressureGate() returns false when NpFpsNetOrRecorded() == true (gap closed!)");
        Check(g_waits == wBefore, "spikeBp C2: zero waits from BackPressureGate() under NpFpsNetOrRecorded()");
        Check(g_spikeAbsorb.Allowance(static_cast<uint64_t>(g_nowNs / 1000)) == 0u,
              "spikeBp C2: SpikeAbsorb credit revoked under NpFpsNetOrRecorded()");
    }

    // Lockstep gap closure test 2: NpLanActive() == true (g_netOrRec == false!) MUST also disable BackPressureGate() & revoke credit!
    {
        g_lan = true;
        g_netOrRec = false;
        g_sent = 500;
        g_shown = 495;
        const uint32_t wBefore = g_waits;
        const bool bpRan = BackPressureGate();
        Check(!bpRan, "spikeBp C2: BackPressureGate() returns false when NpLanActive() == true");
        Check(g_waits == wBefore, "spikeBp C2: zero waits from BackPressureGate() under NpLanActive()");
        Check(g_spikeAbsorb.Allowance(static_cast<uint64_t>(g_nowNs / 1000)) == 0u,
              "spikeBp C2: SpikeAbsorb credit revoked under NpLanActive()");
    }

    std::printf("wave3_pace_unit [SpikeBp]: %d checks, %d failed\n", g_checks, g_fail);
}

// D: Real np_fps.cpp lockstep trace harness: runs 1800 mixed frames (drops, fitting 30 Hz, spikes, runaway real, BP pressure)
// with all 3 Wave 3 flags either ON or OFF under LAN or Net/Recorded, and writes FNV-1a hash of every externally observable output!
struct TraceCfg { bool flagsOn; bool lan; bool netOrRec; };
TraceCfg g_traceCfg;

void ChildLockstepTrace(int writeFd)
{
    setenv("MSC_FPS", "auto", 1);
    setenv("MSC_LOCK60", "1", 1);
    setenv("MSC_LOCK60_TIERS", "1", 1);
    setenv("MSC_LOCK60_HOLD", "1", 1);
    setenv("MSC_BOOT_FPS", "0", 1);
    setenv("MSC_SLIP", "20", 1);
    setenv("MSC_SLIP_STEPS", "2", 1);
    setenv("MSC_SLIP_BUDGET_MS", "30", 1);
    setenv("MSC_CLOCK", "debt", 1);
    setenv("MSC_LAT_BP", "1", 1);
    setenv("MSC_LAT_DEPTH", "0", 1); // isolate BackPressureGate vs FramesInFlight
    setenv("MSC_SPEED_LOG", "0", 1);

    setenv("MSC_LOCK60_DEADLINE_RET", g_traceCfg.flagsOn ? "1" : "0", 1);
    setenv("MSC_SIM_EXACT",           g_traceCfg.flagsOn ? "1" : "0", 1);
    setenv("MSC_SPIKE_ABSORB",        g_traceCfg.flagsOn ? "2" : "0", 1);

    g_lan = g_traceCfg.lan;
    g_netOrRec = g_traceCfg.netOrRec;
    g_retrace = 2000;
    g_vcount = 2000;
    g_nowNs = 1000000000ll;
    g_sent = 10;
    g_shown = 8;
    g_waits = 0;
    g_cpu[0] = g_cpu[1] = g_cpu[2] = g_cpu[3] = 0.0;
    g_gpuMin = 14.0f;

    NpFpsSetProbe(FakeProbe);
    NpFpsSetThreadClock(FakeThreadMs);

    uint32_t h = 2166136261u;
    auto mix = [&](uint32_t v) { h = (h ^ v) * 16777619u; };

    for (int i = 0; i < 1800; ++i)
    {
        // Phase 0 (0..150): heavy load -> drops 60 -> 30
        // Phase 1 (150..600): light fitting load at 30 Hz (would trigger MSC_LOCK60_DEADLINE_RET at +3 s in SP!)
        // Phase 2 (600..1200): runaway real=25 ms per 1-refresh (would trigger MSC_SIM_EXACT in SP!)
        // Phase 3 (1200..1800): 60 Hz with isolated FE spikes (would trigger MSC_SPIKE_ABSORB in SP!)
        double realMs;
        double workMs;
        float feMs = 11.0f;
        int dVc = 1;
        if (i < 150)
        {
            realMs = 45.0; workMs = 24.0; dVc = 3; g_gpuMin = 15.0f;
        }
        else if (i < 600)
        {
            realMs = 33.367; workMs = 13.0; dVc = 2; g_gpuMin = 16.0f;
        }
        else if (i < 1200)
        {
            realMs = 25.0; workMs = 11.0; dVc = 1; g_gpuMin = 12.0f;
        }
        else
        {
            realMs = 16.683; workMs = 11.0; dVc = 1; g_gpuMin = 12.0f;
            if (i % 40 == 20) feMs = 16.5f;
        }

        g_nowNs += static_cast<int64_t>(realMs * 1e6);
        g_retrace += static_cast<unsigned long>(dVc);
        g_vcount += dVc;
        g_cpu[0] += workMs;
        g_cpu[1] += static_cast<double>(feMs);

        NpLateLaneNote(0, feMs);
        NpLateLaneNote(1, 10.0f);
        NpFpsBeginFrame(static_cast<float>(realMs * 0.001), 2u);
        const int sm = NpFpsSwapMode(3);
        NpFpsSwapWaitBegin();
        NpFpsSwapWaitEnd();
        g_shown = g_sent > 3u ? g_sent - ((i % 40 == 20) ? 3u : 2u) : 0u;
        if (sm == 4) NpFpsLateWait(4, g_retrace + 2);
        NpFpsLateWaitAfterSend();
        const int di = NpFpsDisplayInterval();
        const int pol = NpFpsPolicy();
        const float sl = NpSlipDelta(static_cast<float>(realMs * 0.001));
        uint32_t slBits = 0;
        std::memcpy(&slBits, &sl, 4);

        mix(static_cast<uint32_t>(sm));
        mix(static_cast<uint32_t>(di));
        mix(static_cast<uint32_t>(pol));
        mix(slBits);
        mix(g_waits);
    }

    // Verify all 3 Wave 3 internal action counters are strictly 0!
    if (g.ctl)
    {
        Check(g.ctl->DlReturns() == 0u, "lockstep trace: DlReturns == 0");
    }
    unsigned simCaps = 0;
    NpFpsSimExactStats(0, 0, 0, 0, &simCaps);
    Check(simCaps == 0u, "lockstep trace: SimExact caps == 0");
    Check(g_spikeAbsorb.GetStats().creditPics == 0u && g_spikeAbsorb.GetStats().observed == 0u,
          "lockstep trace: SpikeAbsorb observed == 0 and creditPics == 0");

    if (writeFd >= 0)
    {
        (void)write(writeFd, &h, sizeof h);
    }
}

// E: Verify real np_fps.cpp wires MSC_LOCK60_DEADLINE_RET=1 from env in SP gameplay!
void ChildDlRetWire(int)
{
    setenv("MSC_FPS", "auto", 1);
    setenv("MSC_LOCK60", "1", 1);
    setenv("MSC_LOCK60_TIERS", "1", 1);
    setenv("MSC_LOCK60_HOLD", "1", 1);
    setenv("MSC_LOCK60_DEADLINE_RET", "1", 1);
    setenv("MSC_BOOT_FPS", "0", 1);
    setenv("MSC_LAT_BP", "0", 1);
    setenv("MSC_SPEED_LOG", "0", 1);

    g_lan = false;
    g_netOrRec = false;
    g_retrace = 1000;
    g_vcount = 1000;
    g_nowNs = 1000000000ll;
    g_cpu[0] = g_cpu[1] = g_cpu[2] = g_cpu[3] = 0.0;
    g_gpuMin = 15.0f;

    NpFpsSetProbe(FakeProbe);
    NpFpsSetThreadClock(FakeThreadMs);

    // Warm up at 60 then drop to 30
    for (int i = 0; i < 150 && NpFpsPolicy() == npfps::kPolicy60; ++i)
    {
        g_nowNs += 45000000ll;
        g_retrace += 3;
        g_vcount += 3;
        g_cpu[0] += 22.0;
        g_cpu[1] += 14.0;
        NpFpsSimBegin();
        NpFpsSimStep();
        NpFpsSimStep();
        NpFpsSimEnd();
        NpLateLaneNote(0, 14.0f);
        NpLateLaneNote(1, 12.0f);
        NpFpsBeginFrame(0.045f, 2u);
    }
    Check(NpFpsPolicy() == npfps::kPolicy30, "dlRet wire: dropped to 30 relief under heavy load");

    // Feed 3.5 s of fitting 30 Hz frames (workMs = ~11 ms -> < 15.5 ms, fe=11, be=10, gpu=17.5 <= 18.5 ms)
    g_gpuMin = 17.5f;
    for (int i = 0; i < 120 && NpFpsPolicy() == npfps::kPolicy30; ++i)
    {
        g_nowNs += 33366667ll;
        g_retrace += 2;
        g_vcount += 2;
        g_cpu[0] += 11.0;
        g_cpu[1] += 11.0;
        // Simulate ~21 ms wait inside 33.4 ms frame so busy workMs ~ 12.3 ms
        g.waitNs = 21000000ll;
        NpLateLaneNote(0, 11.0f);
        NpLateLaneNote(1, 10.0f);
        NpFpsBeginFrame(static_cast<float>(2.0 * kR), 2u);
    }
    Check(NpFpsPolicy() == npfps::kPolicy60, "dlRet wire: MSC_LOCK60_DEADLINE_RET=1 fast-returned to 60 in SP");
    Check(g.ctl != 0 && g.ctl->DlReturns() == 1u, "dlRet wire: DlReturns() == 1");
    std::printf("wave3_pace_unit [DlRetWire]: %d checks, %d failed\n", g_checks, g_fail);
}

// F (PACE-6): Verify real np_fps.cpp debounces 3-4 frame gameplay blips between two held scenes under hold60!
void ChildPace6Debounce(int)
{
    setenv("MSC_FPS", "auto", 1);
    setenv("MSC_LOCK60", "1", 1);
    setenv("MSC_LOCK60_TIERS", "1", 1);
    setenv("MSC_LOCK60_HOLD", "1", 1);
    setenv("MSC_BOOT_FPS", "0", 1);
    setenv("MSC_LAT_BP", "0", 1);
    setenv("MSC_SPEED_LOG", "0", 1);

    g_lan = false;
    g_netOrRec = false;
    g_retrace = 1000;
    g_vcount = 1000;
    g_nowNs = 1000000000ll;
    g_cpu[0] = g_cpu[1] = g_cpu[2] = g_cpu[3] = 0.0;
    g_gpuMin = 11.0f;

    NpFpsSetProbe(FakeProbe);
    NpFpsSetThreadClock(FakeThreadMs);

    auto step = [&](unsigned ts) {
        g_nowNs += 33366667ll;
        g_retrace += 2;
        g_vcount += 2;
        g_cpu[0] += 10.0;
        g_cpu[1] += 10.0;
        NpFpsBeginFrame(static_cast<float>(2.0 * kR), ts);
    };

    // Start in held scene (walk-out / NIS = 16) -> policy 30
    for (int i = 0; i < 10; ++i) step(16u);
    Check(NpFpsPolicy() == npfps::kPolicy30, "PACE-6: held scene (0x10) runs at 30");

    // 4-frame blip of gameplay (0x2) between pause (0x1) and celebration (0x10) -> MUST stay at 30!
    step(1u);
    for (int i = 0; i < 4; ++i)
    {
        step(2u);
        Check(NpFpsPolicy() == npfps::kPolicy30, "PACE-6: 1..4 frame gameplay blip stays at 30 (no 30->60->30 wobble)");
    }
    step(16u);
    Check(NpFpsPolicy() == npfps::kPolicy30, "PACE-6: entering celebration (0x10) after 4-frame blip stays cleanly at 30");

    // Real kick-off: sustained gameplay (0x2) for >= 5 frames -> switches cleanly to 60 on frame 5!
    for (int i = 0; i < 4; ++i) step(2u);
    Check(NpFpsPolicy() == npfps::kPolicy30, "PACE-6: frames 1..4 of gameplay still debouncing");
    step(2u);
    Check(NpFpsPolicy() == npfps::kPolicy60, "PACE-6: sustained gameplay (frame 5) cleanly switches 30 -> 60");
    std::printf("wave3_pace_unit [Pace6Debounce]: %d checks, %d failed\n", g_checks, g_fail);
}

} // namespace

int main()
{
    TestDeadlineRetPure();
    TestSpikeAbsorbPure();

    Check(RunInChild(ChildSimExact) == 0, "ChildSimExact passed");
    Check(RunInChild(ChildSpikeBp) == 0, "ChildSpikeBp passed");
    Check(RunInChild(ChildDlRetWire) == 0, "ChildDlRetWire passed");
    Check(RunInChild(ChildPace6Debounce) == 0, "ChildPace6Debounce passed");

    // Lockstep bit-equality proof 1: NpLanActive() == true (flags OFF vs ALL 3 ON)
    uint32_t lanOff = 0, lanOn = 0;
    g_traceCfg = {false, true, false};
    Check(RunInChild(ChildLockstepTrace, &lanOff) == 0, "Lockstep trace LAN (flags OFF) clean");
    g_traceCfg = {true, true, false};
    Check(RunInChild(ChildLockstepTrace, &lanOn) == 0, "Lockstep trace LAN (ALL 3 flags ON) clean");
    std::printf("wave3_pace_unit [Lockstep LAN]: OFF=%08x ON=%08x\n", lanOff, lanOn);
    Check(lanOff != 0 && lanOff == lanOn, "Lockstep LAN: bit-identical trace with all 3 Wave 3 flags ON vs OFF");

    // Lockstep bit-equality proof 2: NpFpsNetOrRecorded() == true (g_lan == false! flags OFF vs ALL 3 ON)
    uint32_t netOff = 0, netOn = 0;
    g_traceCfg = {false, false, true};
    Check(RunInChild(ChildLockstepTrace, &netOff) == 0, "Lockstep trace NetOrRecorded (flags OFF) clean");
    g_traceCfg = {true, false, true};
    Check(RunInChild(ChildLockstepTrace, &netOn) == 0, "Lockstep trace NetOrRecorded (ALL 3 flags ON) clean");
    std::printf("wave3_pace_unit [Lockstep NetOrRecorded]: OFF=%08x ON=%08x\n", netOff, netOn);
    Check(netOff != 0 && netOff == netOn, "Lockstep NetOrRecorded: bit-identical trace with all 3 Wave 3 flags ON vs OFF");

    if (g_fail)
    {
        std::printf("FAILED: wave3_pace_unit (%d/%d failed)\n", g_fail, g_checks);
        return 1;
    }
    std::printf("passed: wave3_pace_unit (%d checks, 0 failed)\n", g_checks);
    return 0;
}
