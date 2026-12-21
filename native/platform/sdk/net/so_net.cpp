// The Wii SDK's SO socket API for the native port, over VLink (the virtual LAN link of vlink.h).
//
// The game's own LAN mode calls only this part of SO: SocketNetworkStartup (SOInit, SOStartup),
// SocketNetworkShutdown (SOCleanup, SOFinish), the TransportSocket wrappers (SOSocket2, SOBind, SOClose, SOFcntl,
// SOSendTo, SORecvFrom; SOConnect/SOSend only for the unused connected-UDP path), NetworkSocket::AcquireLocalAddress
// (SOGetHostID) and the byte-order helpers. Everything is UDP, non-blocking in effect (a receive with nothing queued
// returns SO_EAGAIN, as a non-blocking SO socket does), IPv4 only. Stream sockets, name resolution, DHCP and the
// Nintendo online services are not provided: the Wi-Fi Connection flow stays unavailable (the menu entry that used
// to start it starts the LAN lobby instead, see np/docs/multiplayer.md).
//
// Addresses cross this interface as the SDK has them: SOSockAddrIn::addr is a u32 whose four bytes in memory are
// a.b.c.d (network order), SOSockAddrIn::port is network order; VLink's vip is a.b.c.d in host order.
#include <revolution/so.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "np/gamefixes.h"
#include "platform/sdk/net/online/np_app_version.h"
#include "platform/sdk/net/vlink.h"

#if !defined(NP_TARGET_VITA)
#include <pthread.h>
#include <unistd.h>
#endif

#define SO_LOG(...) fprintf(stderr, "[so-net] " __VA_ARGS__)

// Weak: the link tests build this file without the online screens (np_online_flow.cpp) or the online session (vlink_online.cpp).
bool NpOnlineFlowActive() __attribute__((weak));        // np_online_flow.h: between entering the game's online screens and the main menu
extern "C" int NpNetActive(void) __attribute__((weak));   // np_online.h: an online session was started and is not off

namespace {

// Compatibility fingerprint of this console's LAN protocol and build (NpLanFingerprint below): link frames, whole 16-byte input records (the
// np/patches/mp patches), the extended lockstep checksum (np_lan.cpp NpLanExtendedChecksum: score, owner, clock, items ...), LAN-mode rules.
// A recompiled-port console, or a Strikers release before 1.2 ("MSCLAN/2"), has a different one and is ignored: they do not simulate
// bit-identically or do not check the same state. MSC_LINK_FINGERPRINT=<hex> overrides it in desktop test runs only.
const char kProtocol[] = "MSCLAN/4 R4QE01 native full-records";   // /4 (delay19): the agreed input delay is the congestion multiplier start and floor; a /3 console would step another delay

uint32_t Fnv1a(const void* data, size_t len) {
    uint32_t h = 2166136261u;
    const uint8_t* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; ++i) h = (h ^ p[i]) * 16777619u;
    return h;
}

bool g_initialized = false;
bool g_started = false;
#if !defined(NP_TARGET_VITA)
// tests: SOStartup behaves as on the console, no UDP backend of its own. NpSoTestConsoleLinkRules(1) in the link tests; a host game built with
// -DNP_SO_CONSOLE_LINK_RULES=1 runs the online screens that way (LAN play needs a radio then, which a host does not have).
#if defined(NP_SO_CONSOLE_LINK_RULES)
bool g_consoleLinkRules = true;
#else
bool g_consoleLinkRules = false;
#endif
#endif
int g_fcntlFlags[VLink::kMaxSockets + 1];  // per handle: SO_O_NONBLOCK as set (receives never block either way)

uint32_t NetToVip(u32 networkOrder) {  // bytes a.b.c.d in memory -> host-order a<<24|b<<16|c<<8|d
    const uint8_t* b = reinterpret_cast<const uint8_t*>(&networkOrder);
    return uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3];
}
u32 VipToNet(uint32_t vip) {
    u32 out;
    uint8_t* b = reinterpret_cast<uint8_t*>(&out);
    b[0] = uint8_t(vip >> 24);
    b[1] = uint8_t(vip >> 16);
    b[2] = uint8_t(vip >> 8);
    b[3] = uint8_t(vip);
    return out;
}

bool IsLittleEndian() {
    const u16 probe = 1;
    return *reinterpret_cast<const uint8_t*>(&probe) == 1;
}

VLink::Link& L() { return VLink::Default(); }

// RULES: the settings that change what a match computes belong in the fingerprint (and in the rule byte of the frame header): two consoles
// that disagree on them would simulate different matches. Today that is the NK/Boo bug fix of MSC_GAME_FIXES (np/gamefixes.h: "in a LAN
// match every console must use the same setting"; STR-107). The other game-fix bits (goal-net redraw, electrocution texture), pacing,
// Performance Mode, dynamic resolution, MSAA, the HD textures, the controls layout, touch options, the camera zoom (the host's on-screen
// flags are what every console simulates with) and the transport toggles (send-now, ticks per packet, redundancy, keep-alive) only change what
// is drawn or when a datagram leaves, never what the lockstep computes: they stay out, so that a Vita on Performance Mode plays one on Quality.
//
// A NEW SETTING THAT CHANGES THE SIMULATION (a rule option such as "No Mega Strikes", a gameplay fix, a balance change) MUST BE ADDED HERE:
// give it a bit in kRule*, set the bit in NpLanRules(), and the fingerprint, the header byte and the lobby guidance follow. tools/net/net_test.cpp
// (TestFingerprintRules) fails if a render-only mask changes the fingerprint or a rule bit does not.
const uint8_t kRuleNkFix = 1;     // MSC_GAME_FIXES nk
const uint8_t kRuleNoMega = 2;    // MSC_RULE_NOMEGA (No Mega Strikes)
// 4, 8 ...: reserved for the next rule options.

}  // namespace

extern "C" int NpRankedBusy(void) __attribute__((weak));   // np_dwc_match.cpp: ranked & quick matches always play standard Mega Strikes (Fielder.cpp)
extern "C" int NpGameOnlineRankedMatch(void) __attribute__((weak));   // Fielder.cpp: the game's own "online ranked match" flag (absent in the net tests)

// GAME-5: the ONE "No Mega Strikes" predicate. The rule bit below (fingerprint + frame header) and the match itself (Fielder.cpp
// NpNoMegaStrikes, which only adds the single-player Strikers 101 / challenge exceptions) both call this, so the link can never promise
// one rule while the game plays the other. Ranked / quick play is standard Mega Strikes by either signal: the matchmaker is busy (2.0.2+
// behaviour of the rule bit) or the game marked the match ranked (Fielder.cpp's old test). Not chosen (the default) -> 0 at once, so the
// default rule byte, the fingerprint 435ab3e9 and the LAN No-Mega fingerprint 415ab0c3 are unchanged.
extern "C" int NpNoMegaRuleActive(void) {
    if (!NpRuleNoMegaChosen()) return 0;
    if (NpRankedBusy && NpRankedBusy()) return 0;
    if (NpGameOnlineRankedMatch && NpGameOnlineRankedMatch()) return 0;
    return 1;
}

extern "C" uint8_t NpLanRules() {
    uint8_t rules = 0;
    if (NpGameFix(NP_FIX_NK_BUG)) rules |= kRuleNkFix;
    if (NpNoMegaRuleActive()) rules |= kRuleNoMega;
    return rules;
}

extern "C" const char* NpLanRulesText(uint8_t rules, char* out, size_t size) {
    snprintf(out, size, "%s", rules ? "" : "standard rules");
    if (rules & kRuleNkFix) snprintf(out + strlen(out), size - strlen(out), "%sNK/Boo fix on", out[0] ? ", " : "");
    if (rules & kRuleNoMega) snprintf(out + strlen(out), size - strlen(out), "%sNo Mega Strikes", out[0] ? ", " : "");
    return out;
}

// The build in the fingerprint (1.3). Lockstep needs every console to compute the same thing, and two builds can differ in that without any protocol or rule change:
// a compiler or flag change can round a float differently. kProtocol alone let a 1.3 console pair with a 1.2 one, which then ended in a sync error at some moment of the
// match. The build's identity is -DNP_BUILD_ID="..." (the release's source hash) when the build passes one, else the game version. MSC_LAN_EXACT_BUILD=0 leaves it out
// (mixed-build A/B runs; both consoles need it); the fingerprint is then the 1.2 one.
static const char* FingerprintBuild() {
    const char* off = getenv("MSC_LAN_EXACT_BUILD");
    if (off && off[0] == '0') return 0;
#ifdef NP_BUILD_ID
    return NP_BUILD_ID;
#else
    return NpNet::BuiltAppVersion();
#endif
}

static uint32_t FingerprintForRules(uint8_t rules) {
    char text[160];
    const char* build = FingerprintBuild();
    if (build) snprintf(text, sizeof text, "%s build=%s rules=%02x", kProtocol, build, (unsigned)rules);
    else snprintf(text, sizeof text, "%s rules=%02x", kProtocol, (unsigned)rules);
    uint32_t fingerprint = Fnv1a(text, strlen(text));
#if !defined(NP_TARGET_VITA)
    if (const char* v = getenv("MSC_LINK_FINGERPRINT")) fingerprint = uint32_t(strtoul(v, 0, 16));
#endif
    return fingerprint;
}

extern "C" uint32_t NpLanFingerprint() {
    return FingerprintForRules(NpLanRules());
}

// Standard-Mega-Strikes fingerprint for Ranked / Quick online queue matching (Fielder.cpp forces Mega Strikes ON in online ranked/quick matches,
// so a player with MSC_RULE_NOMEGA=1 in settings must not be silently isolated into an empty queue bucket).
extern "C" uint32_t NpLanFingerprintForOnlineQueue() {
    return FingerprintForRules(uint8_t(NpLanRules() & ~kRuleNoMega));
}

namespace {
uint32_t ComputeFingerprint() { return NpLanFingerprint(); }

#if !defined(NP_TARGET_VITA)
// Desktop test impairment (MSC_LINK_DELAY_MS / _JITTER_MS): a delayed frame used to leave only when its console next touched the link (its
// next send or its end-of-frame drain), so the delay a test asked for was rounded up to the sender's frame grid, and a console that sends
// more often (MSC_LAN_SENDNOW) got a shorter one. This thread releases due frames every millisecond: the delay is wall-clock time, as a
// network's is. MSC_LINK_DELAY_THREAD=0 brings the old behaviour back (wave 3's impaired pairs ran with it).
volatile bool g_delayClockStop = false;
bool g_delayClockRunning = false;
pthread_t g_delayClock;
void* DelayClock(void*) {
    while (!g_delayClockStop) {
        L().ReleaseDue();
        usleep(1000);
    }
    return 0;
}
void StopDelayClock() {
    if (!g_delayClockRunning) return;
    g_delayClockStop = true;
    pthread_join(g_delayClock, 0);
    g_delayClockRunning = false;
}
void StartDelayClock() {
    if (g_delayClockRunning) return;
    if (pthread_create(&g_delayClock, 0, DelayClock, 0) != 0) {
        SO_LOG("impairment clock thread could not start: delays follow the console's own sends\n");
        return;
    }
    g_delayClockRunning = true;
    atexit(StopDelayClock);   // registered after the link object was built: runs before the link's destructor
    SO_LOG("impairment clock thread on (delayed frames leave on time; MSC_LINK_DELAY_THREAD=0 for the old behaviour)\n");
}
#endif

// wave 14 (wake14): the default of MSC_NET_KEEPAWAKE_MS in milliseconds (0 = off). See docs/TECHNICAL.md.
const int kKeepAwakeDefaultMs = 0;
extern "C" const char* NpLanGapPhase(void) __attribute__((weak));   // np_lan.cpp (the link tests build without it)

struct FingerprintInit {
    FingerprintInit() {
        uint32_t fingerprint = ComputeFingerprint();
#if !defined(NP_TARGET_VITA)
        if (const char* v = getenv("MSC_LINK_TRACE")) L().SetTrace(atoi(v));
        VLink::Impairment imp;
        memset(&imp, 0, sizeof imp);
        if (const char* v = getenv("MSC_LINK_DROP")) imp.drop = atof(v) / 100.0;
        if (const char* v = getenv("MSC_LINK_DUP")) imp.dup = atof(v) / 100.0;
        if (const char* v = getenv("MSC_LINK_DELAY_MS")) imp.delayMs = uint32_t(atof(v));
        if (const char* v = getenv("MSC_LINK_JITTER_MS")) imp.jitterMs = uint32_t(atof(v));
        if (imp.drop > 0 || imp.dup > 0 || imp.delayMs || imp.jitterMs) L().SetImpairment(imp, 0);
        const char* clock = getenv("MSC_LINK_DELAY_THREAD");
        if ((imp.delayMs || imp.jitterMs) && !(clock && clock[0] == '0')) StartDelayClock();
#endif
        L().SetFingerprint(fingerprint);
        L().SetRules(NpLanRules());
        // wave 14 (wake14): the Wi-Fi keep-awake filler (MSC_NET_KEEPAWAKE_MS, see vlink.h) and the quiet-gap diagnostic (MSC_LINK_GAPLOG=<ms>). Both read once, here.
        {
            const char* ka = getenv("MSC_NET_KEEPAWAKE_MS");
            int gap = kKeepAwakeDefaultMs;
            if (ka && *ka) gap = atoi(ka);
            if (gap < 0) gap = 0;
            if (gap > 0 && gap < 10) gap = 10;     // (a filler every few milliseconds would be a flood, not a keep-awake)
            if (gap > 5000) gap = 5000;
            L().SetKeepAwake(uint32_t(gap));
            if (const char* gl = getenv("MSC_LINK_GAPLOG")) if (atoi(gl) > 0) L().SetGapLog(uint32_t(atoi(gl)), NpLanGapPhase ? NpLanGapPhase : nullptr);
        }
    }
} g_fingerprintInit;

// ---- Online Central before a session exists (1.3) --------------------------------------------------------------------------------------
// The game's login scene (SHOnlineLogin) starts the socket layer first and signs in only when that worked; the sign-in, the hub, the rankings
// and the match search are HTTPS requests of their own (platform/sdk/dwc) and never touch a link socket. A link backend exists on the console
// only once a radio is up (Same Wi-Fi / Nearby: NpLanRadioPoll) or an online session was started (NpNetHost / NpNetJoin), which for a ranked
// match is after the search found an opponent. So in the online screens SOStartup had nothing to start on, and the login ended in the game's
// network error before any request was made (the desktop never showed it: it installs its UDP test backend).
// This backend stands in until the session's own backend replaces it (vlink_online.cpp InstallAndStart): it has an address and carries
// nothing. It gives an address only while the online screens are open, so a Same Wi-Fi / Nearby start can never come up on it, and
// SOCleanup puts back whatever it replaced.
const uint32_t kPendingOnlineVip = 0x0AFF0001u;   // 10.255.0.1: an address for the socket layer only, no frame ever carries it

bool OnlineScreensOpen() { return NpOnlineFlowActive && NpOnlineFlowActive(); }

uint32_t PendingVip(void*) { return OnlineScreensOpen() ? kPendingOnlineVip : 0; }
int PendingSend(void*, const VLink::PeerAddr*, bool, const void*, size_t) { return -1; }   // nobody is there: a send fails, as on a closed radio
int PendingRecv(void*, VLink::PeerAddr*, void*, size_t) { return 0; }
void PendingClose(void*) {}
const VLink::Backend kPendingOnline = {"online (no session yet)", 0, PendingVip, PendingSend, PendingRecv, PendingClose, 0};

const VLink::Backend* g_replacedByPending = 0;
bool g_pendingInstalled = false;

bool ConsoleLinkRules() {
#if defined(NP_TARGET_VITA)
    return true;
#else
    return g_consoleLinkRules;
#endif
}

// SOStartup, console rules, online screens open: the stand-in goes in unless a live online session's backend is already there.
void InstallPendingOnline() {
    const VLink::Backend* now = L().GetBackend();
    if (now == &kPendingOnline) return;
    if (now && NpNetActive && NpNetActive()) return;   // an online session exists (its backend is installed with it): it has the address
    g_replacedByPending = now;
    g_pendingInstalled = true;
    L().SetBackend(&kPendingOnline);
    SO_LOG("online screens: socket layer starts without a session (link backend \"%s\" set aside until a match starts one)\n", now ? now->name : "none");
}

// SOCleanup: the stand-in never outlives the socket layer. A session backend that replaced it meanwhile stays, as before.
void RemovePendingOnline() {
    if (!g_pendingInstalled) return;
    g_pendingInstalled = false;
    if (L().GetBackend() == &kPendingOnline) L().SetBackend(g_replacedByPending);
    g_replacedByPending = 0;
}

}  // namespace

extern "C" {

#if !defined(NP_TARGET_VITA)
void NpSoTestConsoleLinkRules(int on) { g_consoleLinkRules = on != 0; }
#endif

// ---- byte order ---------------------------------------------------------------------------------------------
u32 SOHtoNl(u32 v) { return IsLittleEndian() ? __builtin_bswap32(v) : v; }
u32 SONtoHl(u32 v) { return IsLittleEndian() ? __builtin_bswap32(v) : v; }
u16 SOHtoNs(u16 v) { return IsLittleEndian() ? __builtin_bswap16(v) : v; }
u16 SONtoHs(u16 v) { return IsLittleEndian() ? __builtin_bswap16(v) : v; }

// ---- library lifetime ---------------------------------------------------------------------------------------
int SOInit(SOLibraryConfig*) {
    if (g_initialized) return SO_EALREADY;
    g_initialized = true;
    return SO_SUCCESS;
}

int SOStartup(void) {
    if (!g_initialized) return SO_EINVAL;
    if (g_started) return SO_SUCCESS;
    if (ConsoleLinkRules()) {
        if (OnlineScreensOpen()) InstallPendingOnline();
    }
#if !defined(NP_TARGET_VITA)
    // Desktop tests: no radio to bring up, the UDP backend comes from MSC_LINK_* when nothing was installed.
    else if (!L().GetBackend()) L().SetBackend(VLink::CreateUdpBackendFromEnvironment());
#endif
    L().SetFingerprint(ComputeFingerprint());   // the game's settings may have been decided since the static initialisers ran
    L().SetRules(NpLanRules());
    if (!L().Start()) {
        RemovePendingOnline();
        SO_LOG("SOStartup: no usable link (is the radio up?)\n");
        return SO_ENETDOWN;
    }
    g_started = true;
    memset(g_fcntlFlags, 0, sizeof g_fcntlFlags);
    return SO_SUCCESS;
}

int SOStartupEx(int) { return SOStartup(); }

int SOCleanup(void) {
    if (g_started) L().Stop();
    RemovePendingOnline();
    g_started = false;
    return SO_SUCCESS;
}

int SOFinish(void) {
    g_initialized = false;
    return SO_SUCCESS;
}

int SOiIsInitialized(void) { return g_initialized ? 1 : 0; }

// ---- sockets ------------------------------------------------------------------------------------------------
int SOSocket2(int pf, int type, int) {
    if (!g_started) return SO_ENETDOWN;
    if (pf != SO_PF_INET) return SO_EAFNOSUPPORT;
    if (type != SO_SOCK_DGRAM) return SO_EPROTONOSUPPORT;  // no stream sockets on the link
    const int handle = L().OpenSocket();
    if (handle < 0) return SO_EMFILE;
    g_fcntlFlags[handle] = 0;
    return handle;
}

int SOSocket(int pf, int type, int protocol) { return SOSocket2(pf, type, protocol); }

int SOClose(int s) {
    if (!L().IsOpen(s)) return SO_EBADF;
    L().Close(s);
    g_fcntlFlags[s] = 0;
    return SO_SUCCESS;
}

int SOBind(int s, const void* sockAddr) {
    if (!L().IsOpen(s)) return SO_EBADF;
    if (!sockAddr) return SO_EFAULT;
    const SOSockAddrIn* in = static_cast<const SOSockAddrIn*>(sockAddr);
    if (in->family != SO_PF_INET) return SO_EAFNOSUPPORT;
    // The address (INADDR_ANY in the game) selects nothing here: the link has one address.
    return L().Bind(s, SONtoHs(in->port)) ? SO_SUCCESS : SO_EADDRINUSE;
}

int SOFcntl(int s, int cmd, ...) {
    if (!L().IsOpen(s)) return SO_EBADF;
    if (cmd == SO_F_GETFL) return g_fcntlFlags[s];
    if (cmd == SO_F_SETFL) {
        // The variadic argument is read by the caller's convention (an int); only the non-blocking flag exists.
        va_list args;
        va_start(args, cmd);
        const int flags = va_arg(args, int);
        va_end(args);
        g_fcntlFlags[s] = flags & SO_O_NONBLOCK;
        return SO_SUCCESS;
    }
    return SO_EINVAL;
}

int SOConnect(int s, const void*) {  // connected UDP belongs to the stream/DWC paths: refused visibly
    if (!L().IsOpen(s)) return SO_EBADF;
    SO_LOG("SOConnect is not supported on the link\n");
    return SO_EOPNOTSUPP;
}

int SOSend(int s, const void*, int, int) {
    if (!L().IsOpen(s)) return SO_EBADF;
    SO_LOG("SOSend (connected UDP) is not supported on the link\n");
    return SO_EOPNOTSUPP;
}

int SOSendTo(int s, const void* buf, int len, int, const void* sockTo) {
    if (!L().IsOpen(s)) return SO_EBADF;
    if (len < 0 || (len && !buf) || !sockTo) return SO_EFAULT;
    if (size_t(len) > VLink::kMaxPayload) return SO_EMSGSIZE;
    const SOSockAddrIn* to = static_cast<const SOSockAddrIn*>(sockTo);
    const uint32_t vip = NetToVip(to->addr.addr);
    const int sent = L().SendTo(s, vip, SONtoHs(to->port), buf, size_t(len));
    return sent < 0 ? SO_ENETDOWN : sent;
}

int SORecvFrom(int s, void* buf, int len, int, void* sockFrom) {
    if (!L().IsOpen(s)) return SO_EBADF;
    if (len < 0 || (len && !buf)) return SO_EFAULT;
    uint32_t vip = 0;
    uint16_t port = 0;
    const int n = L().RecvFrom(s, buf, size_t(len), &vip, &port);
    if (n < 0) return SO_EAGAIN;
    if (sockFrom) {
        SOSockAddrIn* from = static_cast<SOSockAddrIn*>(sockFrom);
        from->len = sizeof(SOSockAddrIn);
        from->family = SO_PF_INET;
        from->port = SOHtoNs(port);
        from->addr.addr = VipToNet(vip);
    }
    return n;
}

int SORecv(int s, void* buf, int len, int flags) { return SORecvFrom(s, buf, len, flags, 0); }

int SOGetSockName(int s, void* sockAddr) {
    if (!L().IsOpen(s)) return SO_EBADF;
    if (!sockAddr) return SO_EFAULT;
    SOSockAddrIn* in = static_cast<SOSockAddrIn*>(sockAddr);
    in->len = sizeof(SOSockAddrIn);
    in->family = SO_PF_INET;
    in->port = SOHtoNs(L().LocalPort(s));
    in->addr.addr = VipToNet(L().LocalVip());
    return SO_SUCCESS;
}

// NetworkSocket::AcquireLocalAddress: this console's address, four bytes a.b.c.d in memory.
long SOGetHostID(void) { return long(VipToNet(L().LocalVip())); }

}  // extern "C"
