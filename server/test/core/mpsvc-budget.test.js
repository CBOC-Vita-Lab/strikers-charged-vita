// The daily request budget (core/budget.js): pollScale, the levels with the reserve for matches in progress, persistence, and the per-account /
// per-address daily ceilings. DAILY_REQUEST_BUDGET is this service's share of the account's 100,000 a day; the other service has its own.
import { describe, it, expect } from 'vitest';
import { makeServer, makeVirtual, signUp, startMatch } from '../helpers.js';
import { createApp } from '../../src/core/app.js';
import { classify, refusedAt, FLUSH_EVERY } from '../../src/core/budget.js';

const info = (srv, ip = '203.0.113.9') => srv.call('GET', '/v1/info', undefined, undefined, { ip });
async function use(srv, n) { for (let i = 0; i < n; i++) await info(srv, '203.0.113.' + (1 + (i % 200))); }

describe('classes', () => {
  it('every route has a class, and the levels refuse the right ones', () => {
    expect(classify('POST', '/v1/rooms')).toBe('new');
    expect(classify('GET', '/v1/rooms/ABC234')).toBe('live');
    expect(classify('POST', '/v1/rooms/join')).toBe('live'); // the object refuses a NEW guest itself; a member rejoining goes through (the reserve)
    expect(classify('POST', '/v1/ranked/queue')).toBe('new');
    expect(classify('GET', '/v1/ranked/queue')).toBe('live');
    expect(classify('POST', '/v1/rank/get')).toBe('browse');
    expect(classify('POST', '/v1/rank/put')).toBe('live');
    expect(classify('POST', '/v1/matches/abc/result')).toBe('result');
    expect(classify('GET', '/v1/admin/stats')).toBe('admin');
    expect(refusedAt('browse-over', 'browse')).toBe(true);
    expect(refusedAt('browse-over', 'new')).toBe(false);
    expect(refusedAt('new-over', 'new')).toBe(true);
    expect(refusedAt('new-over', 'live')).toBe(false);
    expect(refusedAt('over', 'live')).toBe(true);
    expect(refusedAt('over', 'result')).toBe(false);
    expect(refusedAt('over', 'admin')).toBe(false);
  });
});

describe('daily request budget', () => {
  it('pollScale appears on poll answers from half the budget, only above 1, and reaches 1.4 at the new-session line', async () => {
    const srv = makeServer({ DAILY_REQUEST_BUDGET: '1000' });
    const a = await signUp(srv, 'Alice1');
    const room = await srv.call('POST', '/v1/rooms', undefined, a.token);
    const poll = () => srv.call('GET', `/v1/rooms/${room.data.code}`, undefined, a.token);
    expect((await poll()).data.pollScale).toBeUndefined();
    await use(srv, 520);
    const mid = (await poll()).data.pollScale;
    expect(mid).toBeGreaterThan(1);
    expect(mid).toBeLessThan(1.1);
    await use(srv, 250); // 77 % used
    const high = (await poll()).data.pollScale;
    expect(high).toBeGreaterThan(1.3);
    expect(high).toBeLessThanOrEqual(1.4);
  });

  it('pollScale is also on the queue answers, and not on other answers', async () => {
    const srv = makeServer({ DAILY_REQUEST_BUDGET: '100' });
    const a = await signUp(srv, 'Alice1');
    await use(srv, 60);
    const q = await srv.call('POST', '/v1/ranked/queue', undefined, a.token);
    expect(q.data.pollScale).toBeGreaterThan(1);
    const me = await srv.call('GET', '/v1/me', undefined, a.token);
    expect(me.data.pollScale).toBeUndefined();
  });

  it('browsing stops at 75 %, new sessions at 80 %, matches in progress go on to 100 %, and then everything but /admin stops', async () => {
    const srv = makeServer({ DAILY_REQUEST_BUDGET: '200' });
    const a = await signUp(srv, 'Alice1');
    const b = await signUp(srv, 'Bobby2');
    const c3 = await signUp(srv, 'Carol3');
    const made = await srv.call('POST', '/v1/rooms', undefined, a.token);
    const code = made.data.code;
    await srv.call('POST', '/v1/rooms/join', { code }, b.token);
    const body = { mode: 0, category: 0, region: 2, sort: 0, since: 0, limit: 10 };
    expect((await srv.call('POST', '/v1/rank/get', body, a.token)).status).toBe(200);
    await use(srv, 150 - srv.app.budget.state.used);
    expect(srv.app.budget.level(srv.clock.now)).toBe('browse-over');
    const br = await srv.call('POST', '/v1/rank/get', body, a.token);
    expect(br.status).toBe(503);
    expect(br.data.error.code).toBe('over_budget');
    expect(br.data.error.retryAfterSec).toBeGreaterThan(0);
    expect(br.headers.get('x-msc-budget')).toBe('browse-over');
    expect(br.headers.get('retry-after')).toBeTruthy();
    const c3room = await srv.call('POST', '/v1/rooms', undefined, c3.token);
    expect(c3room.status).toBe(200); // a new room is still allowed below 80 %
    await use(srv, 160 - srv.app.budget.state.used);
    expect(srv.app.budget.level(srv.clock.now)).toBe('new-over');
    for (const [m, p, bd, t] of [['POST', '/v1/rooms', undefined, a.token], ['POST', '/v1/rooms/join', { code: c3room.data.code }, a.token], ['POST', '/v1/ranked/queue', undefined, a.token], ['POST', '/v1/register', { name: 'Newbie9' }, undefined]]) {
      const r = await srv.call(m, p, bd, t);
      expect(r.status, p).toBe(503);
      expect(r.headers.get('x-msc-budget')).toBe('new-over');
    }
    // the reserve: a match in progress still works, a member who lost the link rejoins their own room
    expect((await srv.call('POST', '/v1/rooms/join', { code }, b.token)).status).toBe(200);
    expect((await srv.call('GET', `/v1/rooms/${code}`, undefined, a.token)).status).toBe(200);
    expect((await srv.call('GET', '/v1/ranked/queue', undefined, a.token)).status).toBe(200);
    expect((await srv.call('POST', `/v1/rooms/${code}/endpoint`, { public: '203.0.113.1:41000', local: '192.168.1.1:41000', nonce: 'AAAAAAAAAAA=' }, a.token)).status).toBe(200);
    await use(srv, 200 - srv.app.budget.state.used);
    expect(srv.app.budget.level(srv.clock.now)).toBe('over');
    const dead = await srv.call('GET', `/v1/rooms/${code}`, undefined, a.token);
    expect(dead.status).toBe(503);
    expect(dead.headers.get('x-msc-budget')).toBe('over');
    const adm = await srv.call('GET', '/v1/admin/stats', undefined, undefined, { authorization: 'Bearer test-admin-token-0123456789' });
    expect(adm.status).toBe(200);
    expect(adm.data.budget.level).toBe('over');
    expect(adm.data.budget.budget).toBe(200);
  });

  it('refused requests do not use up the budget, and a new UTC day starts again', async () => {
    const srv = makeServer({ DAILY_REQUEST_BUDGET: '100' });
    const a = await signUp(srv, 'Alice1');
    await use(srv, 90 - srv.app.budget.state.used);
    const before = srv.app.budget.state.used;
    for (let i = 0; i < 20; i++) await srv.call('POST', '/v1/rooms', undefined, a.token); // refused (new-over)
    expect(srv.app.budget.state.used).toBe(before);
    expect(srv.app.budget.state.refused).toBe(20);
    srv.advance(12 * 3600 * 1000);
    expect((await srv.call('POST', '/v1/rooms', undefined, a.token)).status).toBe(200);
    expect(srv.app.budget.state.used).toBeLessThan(5);
  });

  it('the count survives a restart of the object (written every FLUSH_EVERY requests, no margin)', async () => {
    const srv = makeServer({ DAILY_REQUEST_BUDGET: '100000' });
    await use(srv, 450);
    const had = srv.app.budget.state.used;
    const app2 = createApp({ sql: srv.store.sql, tx: srv.store.tx, env: srv.env, now: () => srv.clock.now });
    await app2.handle(new Request('https://x.invalid/v1/info', { headers: { 'cf-connecting-ip': '203.0.113.1' } }));
    expect(app2.budget.state.used).toBeGreaterThanOrEqual(had - FLUSH_EVERY + 1);
    expect(app2.budget.state.used).toBeLessThanOrEqual(had + 1);
  });

  it('F1: scattered traffic (a few requests per object life) is not lost: the first request after a start saves at once', async () => {
    const srv = makeServer({ DAILY_REQUEST_BUDGET: '100000' });
    const req = () => new Request('https://x.invalid/v1/info', { headers: { 'cf-connecting-ip': '203.0.113.1' } });
    let app = srv.app;
    await info(srv); // the first life: 1 request (plus whatever makeServer did)
    let floor = app.budget.state.used;
    for (let life = 0; life < 10; life++) {
      app = createApp({ sql: srv.store.sql, tx: srv.store.tx, env: srv.env, now: () => srv.clock.now });
      await app.handle(req());
      await app.handle(req());
      // the first request of each life is saved at once; the second is not (FLUSH_EVERY not reached) and is the bounded loss of the next restart
      expect(app.budget.state.used).toBeGreaterThanOrEqual(floor + 1);
      expect(app.budget.state.used).toBeLessThanOrEqual(floor + 2); // never counts what did not happen
      floor = app.budget.state.used;
    }
  });

  it('F1: hundreds of short lives (alarm-only ones included) count exactly what happened: no margin compounds, for requests or rows', async () => {
    const srv = makeServer({ DAILY_REQUEST_BUDGET: '45000', DAILY_ROWS_BUDGET: '50000' });
    await info(srv);
    const u0 = srv.app.budget.state.used;
    const r0 = srv.app.budget.state.rows;
    let app = srv.app;
    for (let life = 0; life < 300; life++) {
      app = createApp({ sql: srv.store.sql, tx: srv.store.tx, env: srv.env, now: () => srv.clock.now, log: () => {} });
      if (life % 2) app.sweep(); else await app.handle(new Request('https://x.invalid/v1/info', { headers: { 'cf-connecting-ip': '203.0.113.1' } }));
    }
    expect(app.budget.state.used).toBe(u0 + 300);
    expect(app.budget.state.rows - r0).toBeLessThan(300 * 6); // only the saves' own rows (two small upserts a life), no 400-row margin each time
    expect(app.budget.level(srv.clock.now)).toBe('');
  });

  it('F1: bursts of a few requests followed by the housekeeping alarm, then a restart, lose nothing (the alarm is the trailing save)', async () => {
    const srv = makeServer({ DAILY_REQUEST_BUDGET: '45000' });
    const req = () => new Request('https://x.invalid/v1/info', { headers: { 'cf-connecting-ip': '203.0.113.1' } });
    let app = srv.app;
    await info(srv);
    for (let i = 0; i < 4; i++) await info(srv);
    app.sweep();
    let expected = app.budget.state.used;
    for (let life = 0; life < 20; life++) {
      app = createApp({ sql: srv.store.sql, tx: srv.store.tx, env: srv.env, now: () => srv.clock.now, log: () => {} });
      expect(app.budget.summary(srv.clock.now).used).toBe(expected); // what the last life counted, exactly
      for (let i = 0; i < 5; i++) await app.handle(req());
      app.sweep();
      expected += 6;
    }
    const fresh = createApp({ sql: srv.store.sql, tx: srv.store.tx, env: srv.env, now: () => srv.clock.now, log: () => {} });
    expect(fresh.budget.summary(srv.clock.now).used).toBe(expected);
  });

  it('F1: a one-request life followed by its alarm reloads both (the alarm saves its own count)', async () => {
    const srv = makeServer({ DAILY_REQUEST_BUDGET: '45000' });
    const req = () => new Request('https://x.invalid/v1/info', { headers: { 'cf-connecting-ip': '203.0.113.1' } });
    let app = srv.app;
    await info(srv);
    app.sweep();
    let expected = app.budget.state.used;
    for (let life = 0; life < 10; life++) {
      app = createApp({ sql: srv.store.sql, tx: srv.store.tx, env: srv.env, now: () => srv.clock.now, log: () => {} });
      expect(app.budget.summary(srv.clock.now).used).toBe(expected);
      await app.handle(req());
      app.sweep();
      expected += 2;
    }
    expect(app.budget.state.used - app.budget.state.flushed).toBe(0);
  });

  it('F1: the first request of a new UTC day saves at once too', async () => {
    const srv = makeServer({ DAILY_REQUEST_BUDGET: '100000' });
    await use(srv, 5);
    srv.advance(24 * 3600 * 1000);
    await info(srv);
    const day = Math.floor(srv.clock.now / 86400000);
    const v = srv.store.sql.exec(`SELECT value FROM settings WHERE key = ?`, 'budget').toArray()[0].value;
    expect(v).toBe(`${day}:${srv.app.budget.state.used}`);
  });

  it('the housekeeping alarm counts (it is a Durable Object request)', async () => {
    const srv = makeServer({ DAILY_REQUEST_BUDGET: '1000' });
    await signUp(srv, 'Alice1');
    const u = srv.app.budget.state.used;
    srv.app.sweep();
    srv.app.sweep();
    expect(srv.app.budget.state.used).toBe(u + 2);
  });

  it('DAILY_REQUEST_BUDGET=0 switches the guard off', async () => {
    const srv = makeServer({ DAILY_REQUEST_BUDGET: '0' });
    await use(srv, 120);
    expect(srv.app.budget.level(srv.clock.now)).toBe('');
    expect((await info(srv)).headers.get('x-msc-budget')).toBeNull();
  });
});

describe('daily ceilings', () => {
  it('an account has a ceiling of requests a day: over it, 429 daily_cap with x-msc-block: acct; other accounts are not affected; it resets at midnight UTC', async () => {
    const srv = makeServer({ ACCOUNT_DAY_REQUESTS: '30', ADDR_DAY_REQUESTS: '0' });
    const a = await signUp(srv, 'Alice1');
    const b = await signUp(srv, 'Bobby2');
    let last;
    for (let i = 0; i < 30; i++) last = await srv.call('GET', '/v1/me', undefined, a.token, { ip: '203.0.113.5' });
    expect(last.status).toBe(200);
    const over = await srv.call('GET', '/v1/me', undefined, a.token, { ip: '203.0.113.5' });
    expect(over.status).toBe(429);
    expect(over.data.error.reason).toBe('daily_cap');
    expect(over.data.error.retryAfterSec).toBeGreaterThan(0);
    expect(over.headers.get('x-msc-block')).toBe('acct');
    expect((await srv.call('GET', '/v1/me', undefined, b.token, { ip: '203.0.113.6' })).status).toBe(200);
    srv.advance(13 * 3600 * 1000);
    expect((await srv.call('GET', '/v1/me', undefined, a.token, { ip: '203.0.113.5' })).status).toBe(200);
  });

  it('an address has two ceilings: open routes (1,000 by default) and everything (30,000); over one, x-msc-block: addr', async () => {
    const srv = makeServer({ ADDR_OPEN_DAY: '5', ADDR_DAY_REQUESTS: '12', ACCOUNT_DAY_REQUESTS: '0' });
    for (let i = 0; i < 5; i++) expect((await info(srv, '203.0.113.50')).status).toBe(200);
    const over = await info(srv, '203.0.113.50');
    expect(over.status).toBe(429);
    expect(over.headers.get('x-msc-block')).toBe('addr-open');
    expect((await info(srv, '203.0.113.51')).status).toBe(200); // another address is not affected
    const a = await signUp(srv, 'Alice1');
    let n = 0;
    let last;
    do { last = await srv.call('GET', '/v1/me', undefined, a.token, { ip: '203.0.113.60' }); n++; } while (last.status === 200 && n < 40);
    expect(last.status).toBe(429);
    expect(n).toBe(13);
    expect(last.headers.get('x-msc-block')).toBe('addr');
  });

  it('the defaults leave an honest evening alone: a player polling a held room all day stays far below the account ceiling', () => {
    const srv = makeServer({});
    expect(srv.app.cfg.budget.accountDay).toBe(9000);
    expect(srv.app.cfg.budget.addrOpenDay).toBe(1000);
    expect(srv.app.cfg.budget.addrDay).toBe(30000);
    expect(srv.app.cfg.budget.daily).toBe(45000);
  });

  it('UTC-midnight rollback guard: stale pre-midnight timestamp never rolls budget day backward or wipes day D+1 maps', async () => {
    const srv = makeServer({ DAILY_REQUEST_BUDGET: '1000', ADDR_OPEN_DAY: '2' });
    const d0 = Date.UTC(2026, 10, 15, 23, 59, 59, 900);
    const d1 = Date.UTC(2026, 10, 16, 0, 0, 0, 100);
    const day1 = Math.floor(d1 / 86400000);
    srv.clock.now = d0;
    expect((await info(srv, '203.0.113.70')).status).toBe(200);
    srv.clock.now = d1;
    expect((await info(srv, '203.0.113.71')).status).toBe(200);
    expect((await info(srv, '203.0.113.71')).status).toBe(200);
    // Simulate a late/stale timestamp from before midnight reaching budget directly
    srv.app.budget.admit(d0, 'open', '203.0.113.72');
    srv.app.budget.flush(d0);
    expect(srv.app.budget.summary(d1).day).toBe(day1);
    const saved = srv.store.sql.exec(`SELECT value FROM settings WHERE key = ?`, 'budget').toArray()[0].value;
    expect(saved.startsWith(`${day1}:`)).toBe(true);
    // Day D+1 per-address ceiling must remain intact (2 already used -> 3rd refused)
    expect((await info(srv, '203.0.113.71')).status).toBe(429);
  });

  it('SRV-8: POST /v1/matches/:id/result stays allowed even when budget is at over', async () => {
    const srv = makeServer({ DAILY_REQUEST_BUDGET: '200' });
    const a = await signUp(srv, 'ResA1');
    const b = await signUp(srv, 'ResB2');
    await srv.call('POST', '/v1/ranked/queue', undefined, a.token);
    const q = await srv.call('POST', '/v1/ranked/queue', undefined, b.token);
    await startMatch(srv, a, b, q.data.roomCode);
    const matchId = q.data.room.matchId;
    await use(srv, 200 - srv.app.budget.state.used);
    expect(srv.app.budget.level(srv.clock.now)).toBe('over');
    expect((await srv.call('GET', `/v1/rooms/${q.data.roomCode}`, undefined, a.token)).status).toBe(503);
    const body = { result: 0, score0: 3, score1: 1, checksum: 'deadbeefcafe0001' };
    expect((await srv.call('POST', `/v1/matches/${matchId}/result`, body, a.token)).status).toBe(200);
    const r2 = await srv.call('POST', `/v1/matches/${matchId}/result`, body, b.token);
    expect(r2.status).toBe(200);
    expect(r2.data.status).toBe('verified');
  });

  it('SRV-2: /v1/admin/stats budget reports approximate active DO wall time (doActiveMs, doGbSec) without double-counting overlapping holds', async () => {
    const srv = makeVirtual();
    const a = await signUp(srv, 'DurA1');
    const b = await signUp(srv, 'DurB2');
    const r1 = (await srv.call('POST', '/v1/rooms', undefined, a.token)).data;
    const r2 = (await srv.call('POST', '/v1/rooms', undefined, b.token)).data;
    // Two overlapping 10 s held polls starting 2 s apart -> union wall time = 12 s (NOT 20 s)
    const h1 = srv.start('GET', `/v1/rooms/${r1.code}?v=${r1.version}&wait=10`, undefined, a.token);
    await srv.advance(2000);
    const h2 = srv.start('GET', `/v1/rooms/${r2.code}?v=${r2.version}&wait=10`, undefined, b.token);
    await srv.advance(11000);
    expect(h1.settled).toBe(true);
    expect(h2.settled).toBe(true);
    const st = await srv.call('GET', '/v1/admin/stats', undefined, undefined, { authorization: 'Bearer test-admin-token-0123456789' });
    expect(st.status).toBe(200);
    expect(st.data.budget.doActiveMs).toBe(12000);
    expect(st.data.budget.doGbSec).toBeCloseTo(12 * 0.128, 3);
    // Rolls over on new UTC day
    await srv.advance(24 * 3600_000);
    const st2 = await srv.call('GET', '/v1/admin/stats', undefined, undefined, { authorization: 'Bearer test-admin-token-0123456789' });
    expect(st2.data.budget.doActiveMs).toBe(0);
    expect(st2.data.budget.doGbSec).toBe(0);
  });

  it('DAILY_DO_GB_SEC_BUDGET triggers browse (/v1/friends) shedding at 75 % and persists budget_active_ms across reload', async () => {
    // 10 GB-s daily budget -> 75 % is 7.5 GB-s = 58.59375 s active wall time (at 0.128 GB).
    const srv = makeVirtual({ DAILY_DO_GB_SEC_BUDGET: '10', DAILY_REQUEST_BUDGET: '100000', DAILY_ROWS_BUDGET: '100000' });
    const a = await signUp(srv, 'DoDurA1');
    const r1 = (await srv.call('POST', '/v1/rooms', undefined, a.token)).data;
    // Before 75 %: /v1/friends succeeds
    expect((await srv.call('GET', '/v1/friends', undefined, a.token)).status).toBe(200);
    // Run two 30 s held polls -> 60 s active wall time = 7.68 GB-s (76.8 % of 10 GB-s)
    const h1 = srv.start('GET', `/v1/rooms/${r1.code}?v=${r1.version}&wait=30`, undefined, a.token);
    await srv.advance(31000);
    expect(h1.settled).toBe(true);
    const h2 = srv.start('GET', `/v1/rooms/${r1.code}?v=${r1.version}&wait=30`, undefined, a.token);
    await srv.advance(31000);
    expect(h2.settled).toBe(true);
    expect(srv.app.budget.level(srv.clock.now)).toBe('browse-over');
    const shed = await srv.call('GET', '/v1/friends', undefined, a.token);
    expect(shed.status).toBe(503);
    expect(shed.data.error.code).toBe('over_budget');
    expect(shed.headers.get('x-msc-budget')).toBe('browse-over');
    // Persist and reload into a fresh app instance over the same SQLite store
    srv.app.budget.flush();
    const saved = srv.store.sql.exec(`SELECT value FROM settings WHERE key = ?`, 'budget_active_ms').toArray()[0]?.value;
    expect(saved).toMatch(/^\d+:60000$/);
    const app2 = createApp({ sql: srv.store.sql, tx: srv.store.tx, env: srv.env, now: () => srv.clock.now, log: () => {} });
    expect(app2.budget.level(srv.clock.now)).toBe('browse-over');
    expect(app2.budget.summary(srv.clock.now).doActiveMs).toBe(60000);
    const shed2 = await app2.handle(new Request('https://x.invalid/v1/friends', {
      headers: { authorization: `Bearer ${a.token}`, 'cf-connecting-ip': '203.0.113.10' },
    }));
    expect(shed2.status).toBe(503);
    expect(shed2.headers.get('x-msc-budget')).toBe('browse-over');
  });

  it('activeEnd() automatically flushes doActiveMs after >= 60_000 ms across DO restart with fewer than FLUSH_EVERY requests', async () => {
    const srv = makeVirtual({ DAILY_DO_GB_SEC_BUDGET: '5500', DAILY_REQUEST_BUDGET: '45000', DAILY_ROWS_BUDGET: '50000' });
    const a = await signUp(srv, 'FlushDoA1');
    const f0 = await srv.call('GET', '/v1/friends', undefined, a.token);
    expect(f0.status).toBe(200);
    // Only 2 held /v1/friends polls (35 s each = 70 s total active time), far fewer than FLUSH_EVERY (20) requests and no alarm/sweep
    const h1 = srv.start('GET', `/v1/friends?v=${f0.data.rev}&wait=35`, undefined, a.token);
    await srv.advance(36000);
    expect(h1.settled).toBe(true);
    // Below 60 s: not flushed yet by activeEnd
    expect(srv.store.sql.exec(`SELECT value FROM settings WHERE key = ?`, 'budget_active_ms').toArray().length).toBe(0);
    const h2 = srv.start('GET', `/v1/friends?v=${f0.data.rev}&wait=35`, undefined, a.token);
    await srv.advance(36000);
    expect(h2.settled).toBe(true);
    expect(srv.app.budget.state.used).toBeLessThan(FLUSH_EVERY);
    // >= 60_000 ms reached -> automatically persisted by activeEnd() without explicit flush() or sweep()
    const saved = srv.store.sql.exec(`SELECT value FROM settings WHERE key = ?`, 'budget_active_ms').toArray()[0]?.value;
    expect(saved).toMatch(/^\d+:70000$/);
    // Simulate DO eviction/restart: fresh app over the same SQLite DB reloads persisted doActiveMs
    const app2 = createApp({ sql: srv.store.sql, tx: srv.store.tx, env: srv.env, now: () => srv.clock.now, log: () => {} });
    expect(app2.budget.summary(srv.clock.now).doActiveMs).toBe(70000);
  });

  it('app.needsAlarm() is false when idle or serving /v1/friends, and true with an active room, queue row, or unresolved match', async () => {
    const srv = makeServer();
    expect(srv.app.needsAlarm()).toBe(false);
    const a = await signUp(srv, 'AlarmA1');
    const b = await signUp(srv, 'AlarmB2');
    expect((await srv.call('GET', '/v1/friends', undefined, a.token)).status).toBe(200);
    expect(srv.app.needsAlarm()).toBe(false);

    // Active room -> true; after leaving (closed) -> false
    const room = await srv.call('POST', '/v1/rooms', undefined, a.token);
    expect(room.status).toBe(200);
    expect(srv.app.needsAlarm()).toBe(true);
    expect((await srv.call('POST', `/v1/rooms/${room.data.code}/leave`, undefined, a.token)).status).toBe(200);
    expect(srv.app.needsAlarm()).toBe(false);

    // Active queue row -> true; after leaving queue -> false
    expect((await srv.call('POST', '/v1/ranked/queue', undefined, a.token)).status).toBe(200);
    expect(srv.app.needsAlarm()).toBe(true);
    expect((await srv.call('DELETE', '/v1/ranked/queue', undefined, a.token)).status).toBe(200);
    expect(srv.app.needsAlarm()).toBe(false);

    // Active unresolved match -> true even after room closes; after both submit results -> false
    await srv.call('POST', '/v1/ranked/queue', undefined, a.token);
    const q = await srv.call('POST', '/v1/ranked/queue', undefined, b.token);
    await startMatch(srv, a, b, q.data.roomCode);
    const matchId = q.data.room.matchId;
    await srv.call('POST', `/v1/rooms/${q.data.roomCode}/leave`, undefined, a.token);
    await srv.call('POST', `/v1/rooms/${q.data.roomCode}/leave`, undefined, b.token);
    expect(srv.app.needsAlarm()).toBe(true);
    const body = { result: 0, score0: 2, score1: 1, checksum: 'deadbeefcafe0002' };
    expect((await srv.call('POST', `/v1/matches/${matchId}/result`, body, a.token)).status).toBe(200);
    expect((await srv.call('POST', `/v1/matches/${matchId}/result`, body, b.token)).status).toBe(200);
    expect(srv.app.needsAlarm()).toBe(false);
  });
});
