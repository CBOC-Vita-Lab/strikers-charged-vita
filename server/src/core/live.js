// Anonymous live activity counters for /v1/info, /v1/ranked/queue, and /v1/public/leaderboard.
// Privacy: aggregate counts only plus lastMatchMs rounded down to the minute (never pid, name, code, region, or IP).
// Cost: online comes from the in-memory `seen` map (0 SQL); queue, rooms and matches are small read-only queries.

import { dayStart } from './calendar.js';

export const ONLINE_WINDOW_MS = 300_000; // active authenticated request in the last 5 minutes
export const LIVE_CACHE_MS = 5_000;
const MINUTE_MS = 60_000;

/** Normalize a queue/info build fingerprint (trimmed lowercase hex; exact match only). */
export function normalizeQueueBuild(raw) {
  if (typeof raw !== 'string') return '';
  const s = raw.trim();
  if (!/^[0-9a-fA-F]{8,64}$/.test(s)) return '';
  return s.toLowerCase();
}

/**
 * Snapshot of current anonymous service activity.
 * @param {object} c request context from app.js
 * @param {{build?: string, includeOtherBuild?: boolean}} [opts]
 */
export function liveStats(c, { build = '', includeOtherBuild = false } = {}) {
  let online = 0;
  if (c.seen) {
    for (const t of c.seen.values()) {
      if (c.now - t >= 0 && c.now - t <= ONLINE_WINDOW_MS) online++;
    }
  }

  const today = dayStart(c.now);
  let snap = c.liveCache ? c.liveCache.get() : null;
  if (!snap || c.now < snap.at || c.now - snap.at >= LIVE_CACHE_MS || snap.day !== today) {
    const qRows = c.db.all(`SELECT pid, mode, build, last_poll_ms FROM queue WHERE status = 'queued'`);
    const activeRooms = c.db.get(
      `SELECT COUNT(*) AS n FROM rooms
       WHERE state IN ('joined','ready','started') AND expires_ms >= ?
         AND NOT (state = 'joined' AND (kind = 'ranked' OR quick = 1) AND (host_ack = 0 OR join_ack = 0) AND created_ms + ? < ?)`,
      c.now, c.cfg.rooms.ackMs, c.now,
    )?.n || 0;
    const openRooms = c.db.get(`SELECT COUNT(*) AS n FROM rooms WHERE state = 'open' AND expires_ms >= ?`, c.now)?.n || 0;
    const matchesToday = c.db.get(`SELECT COUNT(*) AS n FROM matches WHERE started_ms >= ?`, today)?.n || 0;
    const rawLast = c.db.get(`SELECT MAX(started_ms) AS m FROM matches WHERE started_ms IS NOT NULL`)?.m;
    snap = {
      at: c.now,
      day: today,
      qRows,
      activeRooms,
      openRooms,
      matchesToday,
      lastMatchMs: typeof rawLast === 'number' && rawLast > 0 ? Math.floor(rawLast / MINUTE_MS) * MINUTE_MS : null,
    };
    if (c.liveCache) c.liveCache.set(snap);
  }

  const lostMs = c.cfg.rooms.lostMs;
  const myBuild = c.cfg.queue.sameBuild ? normalizeQueueBuild(build) : '';
  let searchingRanked = 0;
  let searchingQuick = 0;
  let otherBuild = 0;
  for (const r of snap.qRows) {
    const held = c.holdingQueue && c.holdingQueue.has(r.pid);
    if (!held && c.now - r.last_poll_ms >= lostMs) continue; // skip ghosts just like tryPair()
    const rowBuild = normalizeQueueBuild(r.build || '');
    const compat = !myBuild || !rowBuild || rowBuild === myBuild;
    if (!compat) {
      otherBuild++;
      continue;
    }
    if (r.mode === 'quick') searchingQuick++;
    else searchingRanked++;
  }

  const out = {
    online,
    searchingRanked,
    searchingQuick,
    inMatch: snap.activeRooms * 2,
    openRooms: snap.openRooms,
    matchesToday: snap.matchesToday,
    lastMatchMs: snap.lastMatchMs,
  };
  if (includeOtherBuild) out.otherBuild = otherBuild;
  return out;
}
