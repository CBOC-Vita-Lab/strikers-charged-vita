// np_spike_absorb.h (Wave 3, MSC_SPIKE_ABSORB=0|2, code default 0): credit-only 60 Hz FE spike absorber.
// Pure header (no clock, no I/O, no globals): credit-only spike absorber (level=1,
// zero steady-state latency!). Single-player live 60 Hz only (interval == 1 && !NpLanActive() && !NpFpsNetOrRecorded()).
//
// Why: at 60 Hz (BackPressure floorDepth == 2), an isolated Front-End spike (+2.5..12 ms above usual) can briefly
// leave 3 pictures in flight (sent - shown == 3) even though the back-end / GPU can drain the extra frame in 1-2
// refreshes. Without credit, BackPressure::Waits() stalls the game thread for a full vblank (16.7 ms).
// While armed after an isolated spike (holdUs = 3 s), if the last onTimeNeed (4) pictures were on time and the
// back-end is not chronically queued (pendRate < 25 %), Allowance() grants +1 pending queue credit (depth 2 -> 3).
// When calm resumes (> holdUs without a spike), credit returns to 0 -> zero steady-state latency.
#pragma once
#include <cstdint>
#include <cstdio>

namespace npfps {

struct SpikeAbsorbConfig {
    bool on = false;
    unsigned onTimeNeed = 4;        // consecutive on-time 60 Hz pictures required before credit is granted
    uint32_t spikeUs = 2500;        // > usual + 2.5 ms => isolated spike
    uint32_t hitchUs = 12000;       // > usual + 12.0 ms => hitch / scene change (shifts usual, does not arm)
    uint32_t holdUs = 3000000;      // armed duration after a spike (3.0 s)
    uint32_t holdMaxUs = 24000000;  // backoff cap if spikes recur shortly after an episode ends
    float maxPendRate = 0.25f;      // revoke credit if >= 25 % of recent pictures already exceeded baseDepth
};

struct SpikePic {
    uint64_t nowUs = 0;             // monotonic timestamp in microseconds
    bool rhythm60 = false;          // strictly single-player live 60 Hz (interval == 1 && !held)
    bool late = false;              // missed its 1-refresh cadence (gap > 1)
    bool overload = false;          // severe stall / hitch (gap >= 4 refreshes)
    bool censored = false;          // followed a wait/late picture in the chain
    int32_t readyUs = -1;           // FE / picture work time in microseconds (< 0 if unknown)
    unsigned pending = 0;           // unshown pictures in flight (sent - shown)
};

struct SpikeVerdict {
    bool observed = false;
    bool spike = false;
    bool absorbed = false;
    bool missed = false;
};

struct SpikeStats {
    uint32_t pictures = 0;
    uint32_t observed = 0;
    uint32_t seen = 0;
    uint32_t absorbed = 0;
    uint32_t missed = 0;
    uint32_t hitches = 0;
    uint32_t followers = 0;
    uint32_t armedPics = 0;
    uint32_t creditPics = 0;
    uint32_t pendOver = 0;
    uint32_t pendMax = 0;
    uint64_t pendSum = 0;
};

class SpikeAbsorb {
public:
    explicit SpikeAbsorb(const SpikeAbsorbConfig& c = SpikeAbsorbConfig()) { Configure(c); }

    void Configure(const SpikeAbsorbConfig& c) {
        c_ = c;
        if (c_.holdMaxUs < c_.holdUs) c_.holdMaxUs = c_.holdUs;
        if (c_.onTimeNeed < 1u) c_.onTimeNeed = 1u;
        Reset();
        stats_ = SpikeStats();
    }

    void Reset() {
        haveUsual_ = false;
        usualUs_ = 0.0;
        pendRate_ = 0.0f;
        onTime_ = 0;
        consecSpikes_ = 0;
        rhythm60_ = false;
        armedUntil_ = 0;
        lastArmEndUs_ = 0;
        lastSpikeUs_ = 0;
        hold_ = c_.holdUs;
    }

    // Call whenever pacing leaves single-player 60 Hz (30 Hz, held scene, LAN/online/recorded): revokes credit immediately.
    void Pause() {
        rhythm60_ = false;
        consecSpikes_ = 0;
    }

    bool On() const { return c_.on; }
    const SpikeAbsorbConfig& Cfg() const { return c_; }
    bool Armed(uint64_t nowUs) const { return c_.on && nowUs < armedUntil_; }
    double UsualUs() const { return usualUs_; }
    float PendRate() const { return pendRate_; }
    uint32_t HoldUs() const { return hold_; }
    const SpikeStats& GetStats() const { return stats_; }
    void ClearStats() { stats_ = SpikeStats(); }

    // +1 pending queue credit (level=1 credit-only) while armed at SP 60 Hz with clean recent frames and low queue pressure.
    unsigned Allowance(uint64_t nowUs) const {
        return (c_.on && rhythm60_ && Armed(nowUs) && onTime_ >= c_.onTimeNeed && pendRate_ < c_.maxPendRate) ? 1u : 0u;
    }

    void NotePending(unsigned pending, unsigned baseDepth) {
        if (!c_.on) return;
        const bool overBase = pending > baseDepth;
        pendRate_ += ((overBase ? 1.0f : 0.0f) - pendRate_) * (1.0f / 32.0f);
        stats_.pendSum += pending;
        if (overBase) ++stats_.pendOver;
        if (pending > stats_.pendMax) stats_.pendMax = pending;
    }

    SpikeVerdict Observe(const SpikePic& p, unsigned baseDepth = 2u) {
        SpikeVerdict v;
        if (!c_.on) return v;
        ++stats_.pictures;
        if (!p.rhythm60) {
            rhythm60_ = false;
            return v;
        }
        rhythm60_ = true;
        v.observed = true;
        ++stats_.observed;

        NotePending(p.pending, baseDepth);

        bool spike = false;
        bool missed = false;
        if (p.overload) {
            onTime_ = 0;
            consecSpikes_ = 0;
            ++stats_.hitches;
        } else if (p.late) {
            onTime_ = 0;
            if (p.censored) {
                ++stats_.followers;
            } else {
                spike = true;
                missed = true;
            }
        } else {
            if (onTime_ < 1000000u) ++onTime_;
            if (!p.censored && p.readyUs >= 0) {
                const double r = static_cast<double>(p.readyUs);
                if (!haveUsual_) {
                    usualUs_ = r;
                    haveUsual_ = true;
                    consecSpikes_ = 0;
                } else {
                    const double d = r - usualUs_;
                    if (d > static_cast<double>(c_.hitchUs)) {
                        ++stats_.hitches;
                        usualUs_ += d / 4.0;
                        consecSpikes_ = 0;
                    } else if (d > static_cast<double>(c_.spikeUs)) {
                        // PACE-2: adapt baseline slowly during spikes and shift faster after 8 consecutive spikes so a sustained FE level shift does not latch armed forever.
                        spike = true;
                        ++consecSpikes_;
                        if (consecSpikes_ >= 8u) {
                            usualUs_ += d / 4.0;
                        } else {
                            usualUs_ += d / 64.0;
                        }
                    } else {
                        usualUs_ += d / 16.0;
                        consecSpikes_ = 0;
                    }
                }
            }
        }

        if (spike) {
            v.spike = true;
            ++stats_.seen;
            if (missed) {
                v.missed = true;
                ++stats_.missed;
            } else {
                v.absorbed = true;
                ++stats_.absorbed;
            }
            if (!Armed(p.nowUs)) {
                if (lastSpikeUs_ != 0 && p.nowUs >= lastSpikeUs_ && p.nowUs - lastSpikeUs_ >= 60000000ull) {
                    hold_ = c_.holdUs;
                } else if (lastArmEndUs_ != 0 && p.nowUs >= lastArmEndUs_ && p.nowUs - lastArmEndUs_ < 30000000ull) {
                    const uint32_t dbl = hold_ > c_.holdMaxUs / 2u ? c_.holdMaxUs : hold_ * 2u;
                    hold_ = dbl;
                }
            }
            armedUntil_ = p.nowUs + static_cast<uint64_t>(hold_);
            lastArmEndUs_ = armedUntil_;
            lastSpikeUs_ = p.nowUs;
        }

        if (Armed(p.nowUs)) ++stats_.armedPics;
        if (Allowance(p.nowUs) != 0u) ++stats_.creditPics;
        return v;
    }

    static int FormatLine(char* out, unsigned cap, const SpikeStats& s, const SpikeAbsorbConfig& c) {
        const double n = s.observed ? static_cast<double>(s.observed) : 1.0;
        return std::snprintf(out, cap,
            "[spike] MSC_SPIKE_ABSORB=2 (credit-only): %u observed at 60 Hz; spikes %u (absorbed %u, missed %u, hitches %u, followers %u; thr %.1f ms); "
            "armed %.1f %%, credit %.1f %%; pending > base %.1f %% (max %u)",
            s.observed, s.seen, s.absorbed, s.missed, s.hitches, s.followers,
            static_cast<double>(c.spikeUs) / 1000.0,
            100.0 * static_cast<double>(s.armedPics) / n,
            100.0 * static_cast<double>(s.creditPics) / n,
            100.0 * static_cast<double>(s.pendOver) / n,
            s.pendMax);
    }

private:
    SpikeAbsorbConfig c_;
    SpikeStats stats_;
    double usualUs_ = 0.0;
    bool haveUsual_ = false;
    float pendRate_ = 0.0f;
    uint32_t onTime_ = 0;
    uint32_t consecSpikes_ = 0;
    bool rhythm60_ = false;
    uint64_t armedUntil_ = 0;
    uint64_t lastArmEndUs_ = 0;
    uint64_t lastSpikeUs_ = 0;
    uint32_t hold_ = 3000000;
};

} // namespace npfps
