// Ranked matchmaking: a small queue with a skill window that widens the longer a player waits.
// Players poll (every 1.5-3 s); each poll tries to pair the caller. When two players match, the server
// creates a ranked room with both inside, and from then on the room endpoints are used exactly as for invites.

import { ApiError, b64url, randomBytes, sha256hex, strict } from './util.js';
import { blockedPids } from './friends.js';
import { activeRankedRoom, createPairedRoom, roomView, loadRoom, touch } from './rooms.js';
import { atDailyCap, dailyCapError, getDaily, pairRatedToday } from './limits.js';
import { liveStats, normalizeQueueBuild } from './live.js';

function queuedCounts(c) {
  const rows = c.db.all(`SELECT mode, COUNT(*) AS n FROM queue WHERE status = 'queued' GROUP BY mode`);
  let ranked = 0;
  let quick = 0;
  for (const r of rows) {
    if (r.mode === 'quick') quick = r.n;
    else ranked += r.n;
  }
  return { ranked, quick };
}

function crossedEmpty(before, after) {
  return (before.ranked === 0) !== (after.ranked === 0) || (before.quick === 0) !== (after.quick === 0);
}

/** Allowed rating difference after waiting `waitMs`. */
export function windowFor(cfg, waitMs) {
  const q = cfg.queue;
  const steps = Math.floor(Math.max(0, waitMs) / q.stepMs);
  return Math.min(q.maxWindow, q.baseWindow + q.step * steps);
}

function queueView(c, row, extra = {}, polled = false) {
  const wait = c.now - row.enqueued_ms;
  const silent = polled || (c.holdingQueue && c.holdingQueue.has(row.pid)) ? 0 : c.now - row.last_poll_ms; // a held poll is open or caller just polled: present
  const v = {
    status: row.status, // queued | matched
    waitedMs: wait,
    window: windowFor(c.cfg, wait),
    mode: row.mode || 'ranked',
    expiresMs: row.last_poll_ms + c.cfg.queue.staleMs,
    // connection health as the server sees it: quiet after 5 s without a poll (send a ping/poll), lost after 15 s;
    // a lost ticket is skipped by the matchmaker but can still be resumed until it is dropped at 30 s
    link: silent >= c.cfg.rooms.lostMs ? 'lost' : silent >= c.cfg.rooms.quietMs ? 'quiet' : 'ok',
    ticketId: row.ticket_id,
    roomCode: row.room_code || null,
    ...(c.skipLive && row.status === 'queued' ? {} : { live: liveStats(c, { build: normalizeQueueBuild(row.build || ''), includeOtherBuild: true }) }),
    ...extra,
  };
  return v;
}

function dropStale(c) {
  c.db.run(`DELETE FROM queue WHERE status = 'queued' AND last_poll_ms < ?`, c.now - c.cfg.queue.staleMs);
  c.db.run(`DELETE FROM queue WHERE status = 'matched' AND last_poll_ms < ?`, c.now - 120_000);
}

/** Would pairing these two break a daily cap (rated per pair / per account, match records per account)? */
function capped(c, a, b, quick) {
  const m = c.cfg.matches;
  if (quick) { // an unranked match is a match record only: no rated caps
    return [a, b].some((pid) => atDailyCap(c, pid, 'matches', c.cfg.caps.matchesPerAccountDay));
  }
  const caps = c.cfg.caps;
  if (m.ratedPerPairDay && pairRatedToday(c, a, b) >= m.ratedPerPairDay) return true;
  for (const pid of [a, b]) {
    if (atDailyCap(c, pid, 'matches', caps.matchesPerAccountDay) || atDailyCap(c, pid, 'rated', m.ratedPerAccountDay)) return true;
  }
  return false;
}

function tryPair(c, me) {
  const q = c.cfg.queue;
  const myWait = c.now - me.enqueued_ms;
  const myWin = windowFor(c.cfg, myWait);
  const quick = me.mode === 'quick';
  // (mpbeta27) the same build only: a ticket with a build pairs with that build or with a ticket that has none (an older client); one without pairs with anyone
  const myBuild = c.cfg.queue.sameBuild ? normalizeQueueBuild(me.build || '') : '';
  const cands = myBuild
    ? c.db.all(
      `SELECT * FROM queue WHERE status = 'queued' AND pid <> ? AND mode = ? AND (LOWER(build) = ? OR build = '') ORDER BY enqueued_ms LIMIT 200`,
      me.pid, quick ? 'quick' : 'ranked', myBuild,
    )
    : c.db.all(
      `SELECT * FROM queue WHERE status = 'queued' AND pid <> ? AND mode = ? ORDER BY enqueued_ms LIMIT 200`, me.pid, quick ? 'quick' : 'ranked',
    );
  const blocked = cands.length ? blockedPids(c, me.pid) : null; // never paired with somebody either side has blocked (and nobody is told)
  let best = null;
  let bestKey = Infinity;
  for (const o of cands) {
    if (!(c.holdingQueue && c.holdingQueue.has(o.pid)) && c.now - o.last_poll_ms >= c.cfg.rooms.lostMs) continue; // a ghost: not heard from for 15 s (a held poll is open: not a ghost)
    if (blocked.has(o.pid)) continue;
    const oWait = c.now - o.enqueued_ms;
    const diff = quick ? 0 : Math.abs(o.rating - me.rating);
    if (!quick && diff > Math.min(myWin, windowFor(c.cfg, oWait))) continue; // both players must accept the gap (quick match: anyone)
    const same = o.region === me.region;
    if (!quick && !same && Math.max(myWait, oWait) < q.regionStrictMs) continue; // same region only for the first seconds in ranked (quick pairs across regions at once; once either waiter has passed regionStrictMs, cross-region pairs immediately)
    // After that any region may pair, but the same region wins a tie: a quick match takes the oldest waiter of my region before the oldest of
    // another; a ranked match counts a rating gap in another region `regionSlack` points larger, so a same-region opponent wins unless the
    // other-region one is closer by more than that. The region is the one the profile already holds (no location data). The first of equal keys
    // stays (the list is oldest first).
    const key = (quick ? 0 : diff) + (same ? 0 : (quick ? 1 : q.regionSlack));
    if (key < bestKey) {
      if (capped(c, me.pid, o.pid, quick)) continue; // a pair or player over today's cap is never paired
      best = o;
      bestKey = key;
    }
  }
  if (!best) return null;
  // the longer waiter hosts (slot 0)
  const [a, b] = best.enqueued_ms <= me.enqueued_ms ? [best, me] : [me, best];
  const code = createPairedRoom(c, a.pid, b.pid, quick);
  c.db.run(`UPDATE queue SET status = 'matched', room_code = ?, last_poll_ms = ? WHERE pid IN (?, ?)`, code, c.now, a.pid, b.pid);
  return code;
}

export async function joinQueue(c, p, body, buildHeader = '') {
  // an old client sends no body (ranked); a new one may send {mode: 'quick'|'ranked'}
  if (body !== undefined) strict(body, ['mode']);
  const mode = body && body.mode !== undefined ? body.mode : 'ranked';
  if (mode !== 'ranked' && mode !== 'quick') throw new ApiError(400, 'bad_request', 'mode must be ranked or quick', { field: 'mode' });
  const quick = mode === 'quick';
  const ticketId = b64url(randomBytes(9));
  const ticketToken = b64url(randomBytes(16));
  const ticketHash = await sha256hex(ticketToken);
  return c.tx(() => {
    const before = queuedCounts(c);
    dropStale(c);
    if (!quick && p.cooldown_until_ms > c.now) {
      throw new ApiError(429, 'queue_cooldown', 'you left a ranked match; wait before queuing again', {
        retryAfterSec: Math.ceil((p.cooldown_until_ms - c.now) / 1000),
      });
    }
    const live = activeRankedRoom(c, p.pid);
    if (live) throw new ApiError(409, 'in_ranked_match', 'you already have a ranked match', { roomCode: live.code });
    // tell a player who is over today's cap instead of letting them wait for a pairing that cannot happen
    const today = getDaily(c, p.pid);
    if (!quick && (c.cfg.matches.ratedPerAccountDay && today.rated >= c.cfg.matches.ratedPerAccountDay)
      || (c.cfg.caps.matchesPerAccountDay && today.matches >= c.cfg.caps.matchesPerAccountDay)) {
      throw dailyCapError(c, 'ranked');
    }
    c.db.run(`DELETE FROM queue WHERE pid = ?`, p.pid);
    // (mpbeta27) the build the ticket pairs with (edge.js already checked it is 8-64 hex digits); '' = none sent
    const build = normalizeQueueBuild(buildHeader);
    c.db.run(
      `INSERT INTO queue (pid, region, rating, enqueued_ms, last_poll_ms, status, ticket_id, ticket_hash, mode, build) VALUES (?, ?, ?, ?, ?, 'queued', ?, ?, ?, ?)`,
      p.pid, p.region, p.rating, c.now, c.now, ticketId, ticketHash, mode, build,
    );
    // the ticket secret is shown once, here; it lets the same player resume this exact queue entry after a dropped link
    const out = pollQueue(c, p, true);
    // SRV-5: only wake waiting queue polls when a mode's queued count crosses 0 <-> 1 (changes Triangle switch prompts)
    if (c.wakeQueue && crossedEmpty(before, queuedCounts(c))) c.wakeQueue();
    return { ...out, ticket: { id: ticketId, token: ticketToken } };
  });
}

/** Resume a queue entry after the client lost its connection (app restart, suspend, Wi-Fi blip). */
export async function resumeQueue(c, p, body) {
  strict(body, ['ticketId', 'ticketToken']);
  if (typeof body.ticketId !== 'string' || typeof body.ticketToken !== 'string') throw new ApiError(400, 'bad_request', 'ticketId and ticketToken required');
  const hash = await sha256hex(body.ticketToken);
  return c.tx(() => {
    dropStale(c);
    const row = c.db.get(`SELECT * FROM queue WHERE pid = ?`, p.pid);
    if (!row || row.ticket_id !== body.ticketId || row.ticket_hash !== hash) {
      throw new ApiError(410, 'ticket_expired', 'that queue ticket is gone; join the queue again');
    }
    return pollQueue(c, p, true);
  });
}

export function pollQueue(c, p, inner = false) {
  const run = () => {
    if (!inner) dropStale(c);
    const row = c.db.get(`SELECT * FROM queue WHERE pid = ?`, p.pid);
    if (!row) return { status: 'none' };
    if (row.status === 'queued') {
      const before = !inner ? queuedCounts(c) : null;
      if (c.now - row.enqueued_ms > c.cfg.queue.maxWaitMs) {
        c.db.run(`DELETE FROM queue WHERE pid = ?`, p.pid);
        if (before && c.wakeQueue && crossedEmpty(before, queuedCounts(c))) c.wakeQueue();
        return { status: 'timeout' };
      }
      if (!c.skipQueueTouch && c.now - row.last_poll_ms >= 8000) c.db.run(`UPDATE queue SET last_poll_ms = ? WHERE pid = ?`, c.now, p.pid); // guard against rapid re-poll write amplification
      tryPair(c, { ...row, last_poll_ms: c.now });
      if (before && c.wakeQueue && crossedEmpty(before, queuedCounts(c))) c.wakeQueue();
    }
    const cur = c.db.get(`SELECT * FROM queue WHERE pid = ?`, p.pid);
    if (cur.status === 'matched') {
      const room = loadRoom(c, cur.room_code); // may discover that the pairing was not confirmed in time
      const after = c.db.get(`SELECT * FROM queue WHERE pid = ?`, p.pid);
      if (!after) return { status: 'none', reason: 'ack_timeout' };
      if (after.status === 'queued') return queueView(c, after, { requeued: true }, true);
      touch(c, room, p.pid); // receiving the pairing is the join acknowledgement
      return queueView(c, after, { room: roomView(c, c.db.get(`SELECT * FROM rooms WHERE code = ?`, room.code), p.pid) }, true);
    }
    return queueView(c, cur, {}, true);
  };
  return inner ? run() : c.tx(run);
}

export function leaveQueue(c, p, opts = {}) {
  return c.tx(() => {
    if (opts && opts.forSwitch) {
      const row = c.db.get(`SELECT * FROM queue WHERE pid = ?`, p.pid);
      if (row && row.status === 'matched' && row.room_code) {
        const room = loadRoom(c, row.room_code);
        const after = c.db.get(`SELECT * FROM queue WHERE pid = ?`, p.pid);
        if (after && after.status === 'matched' && room) {
          touch(c, room, p.pid);
          return queueView(c, after, { ok: false, alreadyMatched: true, room: roomView(c, c.db.get(`SELECT * FROM rooms WHERE code = ?`, room.code), p.pid) });
        }
      }
    }
    const before = queuedCounts(c);
    c.db.run(`DELETE FROM queue WHERE pid = ?`, p.pid);
    // SRV-5: only wake waiting queue polls when a mode's queued count crosses 0 <-> 1 (changes Triangle switch prompts)
    if (c.wakeQueue && crossedEmpty(before, queuedCounts(c))) c.wakeQueue();
    return { ok: true };
  });
}

export function sweepQueue(c) {
  dropStale(c);
}
