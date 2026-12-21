// Held polls (wave 9): a poll with wait=<sec> is answered when something changes or after that long, inside the object, for one request instead of many.
import { describe, it, expect } from 'vitest';
import { makeVirtual, signUp, startMatch } from '../helpers.js';
import { createHolds } from '../../src/core/hold.js';

const ep = (n) => ({ public: `203.0.113.${n}:41000`, local: `192.168.1.${n}:41000`, nonce: 'AAAAAAAAAAA=' });

async function host(srv, name = 'Hosty') {
  const a = await signUp(srv, name);
  const r = await srv.call('POST', '/v1/rooms', undefined, a.token);
  return { a, code: r.data.code, version: r.data.version };
}

describe('held room polls', () => {
  it('a poll with wait= is held until its time is up, then says so', async () => {
    const srv = makeVirtual();
    const { a, code, version } = await host(srv);
    const h = srv.start('GET', `/v1/rooms/${code}?v=${version}&wait=8`, undefined, a.token);
    await srv.advance(7900);
    expect(h.settled).toBe(false); // still waiting inside the object
    await srv.advance(200);
    expect(h.settled).toBe(true);
    expect(h.res.status).toBe(200);
    expect(h.res.data.changed).toBe(false);
    expect(h.res.data.heldMs).toBeGreaterThanOrEqual(7900);
    expect(h.res.data.heldMs).toBeLessThanOrEqual(8100);
  });

  it('answers at once when the room changes (the partner joins)', async () => {
    const srv = makeVirtual();
    const { a, code, version } = await host(srv);
    const b = await signUp(srv, 'Guesty');
    const h = srv.start('GET', `/v1/rooms/${code}?v=${version}&wait=8`, undefined, a.token);
    await srv.advance(2000);
    expect(h.settled).toBe(false);
    const j = srv.start('POST', '/v1/rooms/join', { code }, b.token);
    await srv.advance(0);
    expect(j.settled).toBe(true);
    expect(h.settled).toBe(true);
    expect(h.at - h.startedAt).toBe(2000);
    expect(h.res.data.changed).toBe(true);
    expect(h.res.data.peer.name).toBe('Guesty');
    expect(h.res.data.heldMs).toBe(2000);
  });

  it('answers at once when the partner posts its endpoint', async () => {
    const srv = makeVirtual();
    const { a, code } = await host(srv);
    const b = await signUp(srv, 'Guesty');
    await srv.call('POST', '/v1/rooms/join', { code }, b.token);
    const posted = await srv.call('POST', `/v1/rooms/${code}/endpoint`, ep(1), a.token); // the host's own post
    const h = srv.start('GET', `/v1/rooms/${code}?v=${posted.data.version}&wait=8`, undefined, a.token);
    await srv.advance(1000);
    srv.start('POST', `/v1/rooms/${code}/endpoint`, ep(2), b.token);
    await srv.advance(0);
    expect(h.settled).toBe(true);
    expect(h.res.data.changed).toBe(true);
    expect(h.res.data.peer.endpoint.public).toBe('203.0.113.2:41000');
  });

  it('a member with a held poll open is never shown as quiet or lost to the partner', async () => {
    const srv = makeVirtual();
    const { a, code } = await host(srv);
    const b = await signUp(srv, 'Guesty');
    const joined = await srv.call('POST', '/v1/rooms/join', { code }, b.token);
    const hostView = await srv.call('GET', `/v1/rooms/${code}`, undefined, a.token); // the host is seen once
    const h = srv.start('GET', `/v1/rooms/${code}?v=${hostView.data.version}&wait=20`, undefined, a.token);
    await srv.advance(18000); // longer than LINK_LOST_SEC (15)
    const g = await srv.call('GET', `/v1/rooms/${code}`, undefined, b.token);
    expect(g.data.peer.link).toBe('ok');
    await srv.advance(5000);
    expect(h.settled).toBe(true);
    // and without a held poll the same silence reads as lost
    const g2 = await srv.call('GET', `/v1/rooms/${code}`, undefined, b.token);
    expect(['ok', 'quiet', 'lost']).toContain(g2.data.peer.link);
    srv.advance(20000);
    await srv.settle();
    const g3 = await srv.call('GET', `/v1/rooms/${code}`, undefined, b.token);
    expect(g3.data.peer.link).toBe('lost');
    void joined;
  });

  it('a ranked pairing nobody confirms is still ended on time while a poll is held (join acknowledgement, 5 s)', async () => {
    const srv = makeVirtual();
    const a = await signUp(srv, 'Alice1');
    const b = await signUp(srv, 'Bobby2');
    await srv.call('POST', '/v1/ranked/queue', undefined, a.token);
    const q = await srv.call('POST', '/v1/ranked/queue', undefined, b.token); // bob's own answer is his acknowledgement; alice never polls again
    const code = q.data.roomCode;
    const rv = await srv.call('GET', `/v1/rooms/${code}`, undefined, b.token);
    const h = srv.start('GET', `/v1/rooms/${code}?v=${rv.data.version}&wait=20`, undefined, b.token);
    await srv.advance(4000);
    expect(h.settled).toBe(false);
    await srv.advance(1500);
    expect(h.settled).toBe(true); // at the 5 s deadline, not after 20 s
    expect(h.at - h.startedAt).toBeLessThan(6000);
    expect(h.res.data.state).toBe('closed');
    expect(h.res.data.closedReason).toBe('ack_timeout');
  });

  it('wait is capped by HOLD_MAX_SEC, and HOLD_MAX_SEC=0 turns holding off', async () => {
    const srv = makeVirtual({ HOLD_MAX_SEC: '10' });
    const { a, code, version } = await host(srv);
    const h = srv.start('GET', `/v1/rooms/${code}?v=${version}&wait=55`, undefined, a.token);
    await srv.advance(9900);
    expect(h.settled).toBe(false);
    await srv.advance(200);
    expect(h.settled).toBe(true);

    const off = makeVirtual({ HOLD_MAX_SEC: '0' });
    const o = await host(off, 'Offly');
    const h2 = off.start('GET', `/v1/rooms/${o.code}?v=${o.version}&wait=8`, undefined, o.a.token);
    await off.advance(0);
    expect(h2.settled).toBe(true);
    expect(h2.res.data.changed).toBe(false);
    expect(h2.res.data.heldMs).toBeUndefined();
  });

  it('a poll without wait= or without v= is answered at once, exactly as before (old clients)', async () => {
    const srv = makeVirtual();
    const { a, code, version } = await host(srv);
    const h = srv.start('GET', `/v1/rooms/${code}?v=${version}`, undefined, a.token);
    await srv.advance(0);
    expect(h.settled).toBe(true);
    expect(h.res.data).toEqual({ code, state: 'open', version, changed: false });
    const h2 = srv.start('GET', `/v1/rooms/${code}?wait=8`, undefined, a.token); // no v: the full view, nothing to wait for
    await srv.advance(0);
    expect(h2.settled).toBe(true);
    expect(h2.res.data.changed).toBe(true);
    expect(h2.res.data.heldMs).toBe(0);
  });

  it('a room that ends releases the held poll with its closed state', async () => {
    const srv = makeVirtual();
    const { a, code, version } = await host(srv);
    const b = await signUp(srv, 'Guesty');
    await srv.call('POST', '/v1/rooms/join', { code }, b.token);
    const v2 = (await srv.call('GET', `/v1/rooms/${code}`, undefined, b.token)).data.version;
    const h = srv.start('GET', `/v1/rooms/${code}?v=${v2}&wait=8`, undefined, b.token);
    await srv.advance(1000);
    await srv.call('POST', `/v1/rooms/${code}/leave`, {}, a.token);
    await srv.advance(0);
    expect(h.settled).toBe(true);
    expect(h.res.data.state).toBe('closed');
    void version;
  });

  it('leaveRoom on a started ranked room immediately wakes the staying peer held poll with peer.link === "lost"', async () => {
    const srv = makeVirtual({ MIN_MATCH_SEC: '60' });
    const a = await signUp(srv, 'RankStay1');
    const b = await signUp(srv, 'RankLeav2');
    await srv.call('POST', '/v1/ranked/queue', undefined, a.token);
    const q = await srv.call('POST', '/v1/ranked/queue', undefined, b.token);
    const code = q.data.roomCode;
    await startMatch(srv, a, b, code);
    const viewA = (await srv.call('GET', `/v1/rooms/${code}`, undefined, a.token)).data;
    expect(viewA.state).toBe('started');
    expect(viewA.peer.link).toBe('ok');
    const heldA = srv.start('GET', `/v1/rooms/${code}?v=${viewA.version}&wait=45`, undefined, a.token);
    await srv.advance(3000);
    expect(heldA.settled).toBe(false);
    // B leaves the started ranked room -> room stays started for A, bumps version, wakes A's held poll immediately with peer.link: 'lost'
    const lv = await srv.call('POST', `/v1/rooms/${code}/leave`, {}, b.token);
    expect(lv.status).toBe(200);
    await srv.advance(0);
    expect(heldA.settled).toBe(true);
    expect(heldA.at - heldA.startedAt).toBe(3000);
    expect(heldA.res.data.changed).toBe(true);
    expect(heldA.res.data.state).toBe('started');
    expect(heldA.res.data.version).toBe(viewA.version + 1);
    expect(heldA.res.data.peer.link).toBe('lost');
  });

  it('settling a ranked match wakes only its own room held poll and does NOT wake unrelated open rooms', async () => {
    const srv = makeVirtual({ MIN_MATCH_SEC: '0' });
    const a = await signUp(srv, 'MatchA1');
    const b = await signUp(srv, 'MatchB2');
    const c = await signUp(srv, 'OtherC3');
    await srv.call('POST', '/v1/ranked/queue', undefined, a.token);
    const q = await srv.call('POST', '/v1/ranked/queue', undefined, b.token);
    const matchCode = q.data.roomCode;
    const matchId = q.data.room.matchId;
    await startMatch(srv, a, b, matchCode);
    const otherRoom = (await srv.call('POST', '/v1/rooms', undefined, c.token)).data;
    const vMatch = (await srv.call('GET', `/v1/rooms/${matchCode}`, undefined, a.token)).data.version;
    const hMatch = srv.start('GET', `/v1/rooms/${matchCode}?v=${vMatch}&wait=45`, undefined, a.token);
    const hOther = srv.start('GET', `/v1/rooms/${otherRoom.code}?v=${otherRoom.version}&wait=45`, undefined, c.token);
    await srv.advance(2000);
    expect(hMatch.settled).toBe(false);
    expect(hOther.settled).toBe(false);
    const resBody = { result: 0, score0: 3, score1: 1, checksum: 'deadbeefcafe0099' };
    await srv.call('POST', `/v1/matches/${matchId}/result`, resBody, a.token);
    await srv.call('POST', `/v1/matches/${matchId}/result`, resBody, b.token);
    await srv.advance(0);
    expect(hMatch.settled).toBe(true);
    expect(hMatch.res.data.state).toBe('closed');
    expect(hMatch.res.data.closedReason).toBe('match_over');
    // Unrelated room C must remain parked (scoped wake, not dirty.roomsAll)
    expect(hOther.settled).toBe(false);
    await srv.advance(45000);
    expect(hOther.settled).toBe(true);
  });
});

describe('held queue polls', () => {
  it('a held queue poll is answered the moment a partner arrives', async () => {
    const srv = makeVirtual({ QUEUE_BASE_WINDOW: '1000' });
    const a = await signUp(srv, 'Alice1');
    const b = await signUp(srv, 'Bobby2');
    await srv.call('POST', '/v1/ranked/queue', undefined, a.token);
    const h = srv.start('GET', '/v1/ranked/queue?wait=8', undefined, a.token);
    await srv.advance(3000);
    expect(h.settled).toBe(false);
    srv.start('POST', '/v1/ranked/queue', undefined, b.token);
    await srv.advance(0);
    expect(h.settled).toBe(true);
    expect(h.at - h.startedAt).toBe(3000);
    expect(h.res.data.status).toBe('matched');
    expect(h.res.data.room.matchId).toBeTruthy();
  });

  it('a lone held poll waits out its time and says queued; a poll without wait= is answered at once', async () => {
    const srv = makeVirtual();
    const a = await signUp(srv, 'Alice1');
    await srv.call('POST', '/v1/ranked/queue', undefined, a.token);
    const plain = srv.start('GET', '/v1/ranked/queue', undefined, a.token);
    await srv.advance(0);
    expect(plain.settled).toBe(true);
    expect(plain.res.data.heldMs).toBeUndefined();
    const h = srv.start('GET', '/v1/ranked/queue?wait=8', undefined, a.token);
    await srv.advance(8100);
    expect(h.settled).toBe(true);
    expect(h.res.data.status).toBe('queued');
    expect(h.res.data.heldMs).toBeGreaterThanOrEqual(8000);
  });

  it('a held poll writes the queue entry only now and then (rows written), and the entry is not dropped as stale while held', async () => {
    const srv = makeVirtual();
    const a = await signUp(srv, 'Alice1');
    await srv.call('POST', '/v1/ranked/queue', undefined, a.token);
    let writes = 0;
    const real = srv.store.sql.exec.bind(srv.store.sql);
    srv.store.sql.exec = (q, ...b) => { if (/^\s*UPDATE queue SET last_poll_ms/i.test(q)) writes++; return real(q, ...b); };
    for (let i = 0; i < 4; i++) {
      const h = srv.start('GET', '/v1/ranked/queue?wait=20', undefined, a.token);
      await srv.advance(20100);
      expect(h.res.data.status).toBe('queued');
      expect(h.res.data.heldMs).toBeGreaterThanOrEqual(20000); // really held (ten ticks inside, one request)
      await srv.advance(250);
    }
    // 80 s of waiting: plain polling every 2 s would have written 40 times
    expect(writes).toBeLessThan(18);
  });

  it('a ghost is skipped, a held entry is not (it is present although its last write is old)', async () => {
    const srv = makeVirtual({ QUEUE_BASE_WINDOW: '1000' });
    const a = await signUp(srv, 'Alice1');
    const b = await signUp(srv, 'Bobby2');
    await srv.call('POST', '/v1/ranked/queue', undefined, a.token);
    const h = srv.start('GET', '/v1/ranked/queue?wait=25', undefined, a.token);
    await srv.advance(18000); // 18 s since the entry's write: older than LINK_LOST_SEC
    expect(h.settled).toBe(false);
    const j = srv.start('POST', '/v1/ranked/queue', undefined, b.token);
    await srv.advance(0);
    expect(j.res.data.status).toBe('matched');
    expect(h.settled).toBe(true);
    expect(h.res.data.status).toBe('matched');
  });

  it('SRV-5: 0<->1 queue transitions wake held polls respecting the 5 s hold floor; 1->2 joins do not stampede', async () => {
    const srv = makeVirtual();
    const a = await signUp(srv, 'WaitR1');
    const b = await signUp(srv, 'WaitQ2');
    const c = await signUp(srv, 'WaitQ3');
    // Put B and C on incompatible builds so C joining Quick does not pair with B
    await srv.call('POST', '/v1/ranked/queue', { mode: 'ranked' }, a.token);
    const ha = srv.start('GET', '/v1/ranked/queue?wait=30', undefined, a.token);
    await srv.advance(5000);
    expect(ha.settled).toBe(false);
    // B joins Quick (0 -> 1 transition): A has already held >= 5 s, so A wakes immediately with searchingQuick=1
    await srv.call('POST', '/v1/ranked/queue', { mode: 'quick' }, b.token, { 'x-msc-build': '11111111' });
    await srv.advance(0);
    expect(ha.settled).toBe(true);
    expect(ha.at - ha.startedAt).toBe(5000);
    expect(ha.res.data.status).toBe('queued');
    expect(ha.res.data.live).toMatchObject({ searchingRanked: 1, searchingQuick: 1 });
    // Now A holds again and C joins Quick (1 -> 2, does NOT cross 0 <-> 1): must NOT wake A!
    const ha2 = srv.start('GET', '/v1/ranked/queue?wait=30', undefined, a.token);
    await srv.advance(6000);
    expect(ha2.settled).toBe(false);
    await srv.call('POST', '/v1/ranked/queue', { mode: 'quick' }, c.token, { 'x-msc-build': '22222222' });
    await srv.advance(0);
    expect(ha2.settled).toBe(false);
    // C leaves Quick (2 -> 1): still must NOT wake A
    await srv.call('DELETE', '/v1/ranked/queue', undefined, c.token);
    await srv.advance(0);
    expect(ha2.settled).toBe(false);
    // B leaves Quick (1 -> 0): wakes A immediately (already held >= 5 s) with searchingQuick=0
    await srv.call('DELETE', '/v1/ranked/queue', undefined, b.token);
    await srv.advance(0);
    expect(ha2.settled).toBe(true);
    expect(ha2.res.data.live).toMatchObject({ searchingRanked: 1, searchingQuick: 0 });
    // Early unmatched wake (< 5 s held) obeys the 5 s hold floor before breaking
    const ha3 = srv.start('GET', '/v1/ranked/queue?wait=30', undefined, a.token);
    await srv.advance(2000);
    await srv.call('POST', '/v1/ranked/queue', { mode: 'quick' }, b.token);
    await srv.advance(0);
    expect(ha3.settled).toBe(false);
    await srv.advance(3000);
    expect(ha3.settled).toBe(true);
    expect(ha3.at - ha3.startedAt).toBe(5000);
    expect(ha3.res.data.live).toMatchObject({ searchingRanked: 1, searchingQuick: 1 });
  });

  it('SRV-5: rapid plain queue polls within 8 s do not amplify UPDATE queue SET last_poll_ms writes', async () => {
    const srv = makeVirtual();
    const a = await signUp(srv, 'RapQ1');
    await srv.call('POST', '/v1/ranked/queue', undefined, a.token);
    let writes = 0;
    const real = srv.store.sql.exec.bind(srv.store.sql);
    srv.store.sql.exec = (q, ...b) => { if (/^\s*UPDATE queue SET last_poll_ms/i.test(q)) writes++; return real(q, ...b); };
    for (let i = 0; i < 4; i++) {
      await srv.advance(1500);
      const r = await srv.call('GET', '/v1/ranked/queue', undefined, a.token);
      expect(r.data.status).toBe('queued');
      expect(r.data.link).toBe('ok');
    }
    expect(writes).toBe(0);
    await srv.advance(2500); // total 8.5 s -> writes once
    await srv.call('GET', '/v1/ranked/queue', undefined, a.token);
    expect(writes).toBe(1);
  });

  it('SRV-11: overlapping held queue polls for the same player stay ref-counted (old poll ending does not clear presence)', async () => {
    const srv = makeVirtual({ QUEUE_BASE_WINDOW: '1000' });
    const a = await signUp(srv, 'RefQ1');
    const b = await signUp(srv, 'RefQ2');
    await srv.call('POST', '/v1/ranked/queue', undefined, a.token);
    const hOld = srv.start('GET', '/v1/ranked/queue?wait=5', undefined, a.token);
    await srv.advance(3000);
    const hNew = srv.start('GET', '/v1/ranked/queue?wait=25', undefined, a.token);
    await srv.advance(2500);
    expect(hOld.settled).toBe(true);
    expect(hNew.settled).toBe(false);
    // Advance past LINK_LOST_SEC (15 s) from last poll write while hNew is still open -> A must still be pairable
    await srv.advance(16000);
    expect(hNew.settled).toBe(false);
    const j = srv.start('POST', '/v1/ranked/queue', undefined, b.token);
    await srv.advance(0);
    expect(j.res.data.status).toBe('matched');
    expect(hNew.settled).toBe(true);
    expect(hNew.res.data.status).toBe('matched');
  });

  it('aborted AbortController immediately ends holds.wait with "abort" and cleans up parked state', async () => {
    const holds = createHolds();
    const ac1 = new AbortController();
    const p1 = holds.wait('room:ABCDEF', 60_000, ac1.signal);
    expect(holds.parked()).toBe(1);
    ac1.abort();
    expect(await p1).toBe('abort');
    expect(holds.parked()).toBe(0);
    expect(holds.has('room:ABCDEF')).toBe(false);

    // Already-aborted signal resolves immediately without parking
    const ac2 = new AbortController();
    ac2.abort();
    expect(await holds.wait('room:ABCDEF', 60_000, ac2.signal)).toBe('abort');
    expect(holds.parked()).toBe(0);

    // Aborted Request on a held room poll exits immediately without re-running handler / stamping presence
    const presence = new Map();
    const srv = makeVirtual({}, { deps: { presence } });
    const { a, code, version } = await host(srv, 'AbtH1');
    const ac3 = new AbortController();
    const req = new Request(`https://test.invalid/v1/rooms/${code}?v=${version}&wait=30`, {
      method: 'GET',
      headers: { authorization: `Bearer ${a.token}`, 'cf-connecting-ip': '198.51.100.77' },
      signal: ac3.signal,
    });
    const pReq = srv.app.handle(req);
    for (let i = 0; i < 20 && srv.app.holds.parked() === 0; i++) await new Promise((r) => setImmediate(r));
    expect(srv.app.holds.parked()).toBe(1);
    const stampBefore = presence.get(`${code}:0`);
    await srv.advance(5000);
    expect(srv.app.holds.parked()).toBe(1);
    ac3.abort();
    await pReq;
    expect(srv.app.holds.parked()).toBe(0);
    // Presence was stamped at initial request and NOT re-stamped at T+5000 on abort
    expect(presence.get(`${code}:0`)).toBe(stampBefore);
  });
});
