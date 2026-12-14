// Live activity stats (/v1/info, /v1/ranked/queue, /v1/public/leaderboard) & matchmaking responsiveness improvements.
import { describe, it, expect } from 'vitest';
import { makeServer, signUp } from '../helpers.js';
import { PAGE_JS } from '../../src/core/leaderboard_page.js';

const APP = (build = '1a2b3c4d') => ({ 'x-msc-proto': '1', 'x-msc-app': '2.0.1', 'x-msc-build': build });

describe('live activity snapshot', () => {
  it('reports online, searchingRanked, searchingQuick, otherBuild, inMatch, openRooms, matchesToday, and lastMatchMs', async () => {
    const s = makeServer();
    const a = await signUp(s, 'LiveA1', 2);
    const b = await signUp(s, 'LiveB2', 4);
    const c = await signUp(s, 'LiveC3', 2);
    const d = await signUp(s, 'LiveD4', 2);

    // Queue A in ranked (build 1a2b3c4d), B in quick (same build), C in ranked (different build)
    const qa = await s.call('POST', '/v1/ranked/queue', {}, a.token, APP('1a2b3c4d'));
    expect(qa.data.status).toBe('queued');
    expect(qa.data.live).toMatchObject({ online: 1, searchingRanked: 1, searchingQuick: 0, otherBuild: 0, inMatch: 0, openRooms: 0, matchesToday: 0, lastMatchMs: null });

    const qb = await s.call('POST', '/v1/ranked/queue', { mode: 'quick' }, b.token, APP('1a2b3c4d'));
    expect(qb.data.status).toBe('queued');
    expect(qb.data.live).toMatchObject({ online: 2, searchingRanked: 1, searchingQuick: 1, otherBuild: 0 });

    const qc = await s.call('POST', '/v1/ranked/queue', {}, c.token, APP('deadbeef'));
    expect(qc.data.status).toBe('queued');
    expect(qc.data.live).toMatchObject({ online: 3, searchingRanked: 1, searchingQuick: 0, otherBuild: 2 });

    // A's poll sees 1 quick searcher on its build + 1 otherBuild searcher
    const pa = await s.call('GET', '/v1/ranked/queue', undefined, a.token, APP('1a2b3c4d'));
    expect(pa.data.live).toMatchObject({ online: 3, searchingRanked: 1, searchingQuick: 1, otherBuild: 1 });

    // D opens a private room
    const room = await s.call('POST', '/v1/rooms', undefined, d.token, APP('1a2b3c4d'));
    expect(room.status).toBe(200);

    // /v1/info carries live activity (filtered to caller's build when header present; aggregate when absent)
    const infoAll = (await s.call('GET', '/v1/info')).data.live;
    expect(infoAll).toMatchObject({ online: 4, searchingRanked: 2, searchingQuick: 1, otherBuild: 0, inMatch: 0, openRooms: 1, matchesToday: 0, lastMatchMs: null });
    const infoBuild = (await s.call('GET', '/v1/info', undefined, undefined, APP('1a2b3c4d'))).data.live;
    expect(infoBuild).toMatchObject({ online: 4, searchingRanked: 1, searchingQuick: 1, otherBuild: 1, inMatch: 0, openRooms: 1 });

    // /v1/public/leaderboard carries aggregate live activity without otherBuild or private data
    const board = (await s.call('GET', '/v1/public/leaderboard')).data;
    expect(board.live).toEqual({ online: 4, searchingRanked: 2, searchingQuick: 1, inMatch: 0, openRooms: 1, matchesToday: 0, lastMatchMs: null });
    expect(Object.hasOwn(board.live, 'otherBuild')).toBe(false);
  });

  it('tracks inMatch, matchesToday, and minute-rounded lastMatchMs once a match starts', async () => {
    const s = makeServer();
    const a = await signUp(s, 'PlayA1', 2);
    const b = await signUp(s, 'PlayB2', 2);
    const r = await s.call('POST', '/v1/rooms', undefined, a.token, APP());
    await s.call('POST', '/v1/rooms/join', { code: r.data.code }, b.token, APP());
    expect((await s.call('GET', '/v1/info')).data.live).toMatchObject({ inMatch: 2, openRooms: 0, matchesToday: 0, lastMatchMs: null });

    const ep = (n) => ({ public: `203.0.113.${n}:41000`, local: `192.168.${n}.10:41000`, nonce: 'AAAAAAAAAAA=', nat: 'cone' });
    await s.call('POST', `/v1/rooms/${r.data.code}/endpoint`, ep(1), a.token, APP());
    await s.call('POST', `/v1/rooms/${r.data.code}/endpoint`, ep(2), b.token, APP());
    await s.call('POST', `/v1/rooms/${r.data.code}/started`, {}, a.token, APP());
    await s.call('POST', `/v1/rooms/${r.data.code}/started`, {}, b.token, APP());

    const live = (await s.call('GET', '/v1/info')).data.live;
    expect(live.inMatch).toBe(2);
    expect(live.matchesToday).toBe(1);
    expect(live.lastMatchMs).toBe(Math.floor(s.clock.now / 60_000) * 60_000);
  });

  it('leaderboard page script renders the live status pill bar safely via textContent only', async () => {
    const byId = {};
    class El {
      constructor(tag) { this.tag = tag; this.children = []; this.attrs = {}; this.listeners = {}; this._text = ''; this.className = ''; this.hidden = true; }
      set textContent(v) { this._text = String(v); this.children = []; }
      get textContent() { return this._text + this.children.map((c) => c.textContent).join(''); }
      set innerHTML(_) { throw new Error('innerHTML used'); }
      appendChild(c) { this.children.push(c); return c; }
      replaceChildren(...c) { this.children = c; this._text = ''; }
      setAttribute(k, v) { this.attrs[k] = String(v); }
      addEventListener(t, f) { (this.listeners[t] ||= []).push(f); }
    }
    const doc = {
      title: '', hidden: false,
      createElement: (t) => new El(t),
      getElementById: (id) => (byId[id] ||= Object.assign(new El('div'), { id })),
      querySelectorAll: () => [new El('button'), new El('button')],
      addEventListener() {},
      write() { throw new Error('document.write used'); },
    };
    const win = { location: { hash: '' }, history: { replaceState() {} }, addEventListener() {} };
    const fetchFn = async () => ({
      ok: true, status: 200,
      json: async () => ({
        board: 'season',
        season: { endMs: Date.now() + 3600_000 },
        rows: [],
        live: { online: 5, searchingRanked: 1, searchingQuick: 2, inMatch: 2, openRooms: 1, matchesToday: 4, lastMatchMs: Date.now() - 120_000 },
      }),
    });
    // eslint-disable-next-line no-new-func
    new Function('document', 'window', 'location', 'history', 'fetch', 'setInterval', PAGE_JS)(doc, win, win.location, win.history, fetchFn, () => 0);
    await new Promise((r) => setTimeout(r, 20));
    expect(byId.live.hidden).toBe(false);
    expect(byId.live.className).toBe('live on');
    expect(byId.live.textContent).toContain('5 ONLINE');
    expect(byId.live.textContent).toContain('3 SEARCHING (2 QUICK / 1 RANKED)');
    expect(byId.live.textContent).toContain('2 IN MATCH');
    expect(byId.live.textContent).toContain('1 OPEN ROOM');
    expect(byId.live.textContent).toContain('4 MATCHES TODAY');
  });
});

describe('cross-region matchmaking responsiveness', () => {
  it('quick play pairs cross-region immediately (no 20 s region lock)', async () => {
    const s = makeServer();
    const us = await signUp(s, 'QuickUS1', 2);
    const eu = await signUp(s, 'QuickEU1', 4);
    expect((await s.call('POST', '/v1/ranked/queue', { mode: 'quick' }, us.token)).data.status).toBe('queued');
    const q = await s.call('POST', '/v1/ranked/queue', { mode: 'quick' }, eu.token);
    expect(q.data.status).toBe('matched');
  });

  it('ranked pairs immediately when an already-waiting player has passed regionStrictMs', async () => {
    const s = makeServer();
    const us = await signUp(s, 'WaitUS1', 2);
    const eu = await signUp(s, 'JoinEU1', 4);
    expect((await s.call('POST', '/v1/ranked/queue', {}, us.token)).data.status).toBe('queued');
    s.advance(10_000);
    await s.call('GET', '/v1/ranked/queue', undefined, us.token);
    s.advance(11_000);
    await s.call('GET', '/v1/ranked/queue', undefined, us.token);
    // US has waited 21 s (>= 20 s default regionStrictMs); EU joins fresh -> pairs immediately
    const q = await s.call('POST', '/v1/ranked/queue', {}, eu.token);
    expect(q.data.status).toBe('matched');
  });

  it('JOIN_ACK_SEC=15 keeps a newly paired room alive past a 10 s poll gap', async () => {
    const s = makeServer({ JOIN_ACK_SEC: '15' });
    const a = await signUp(s, 'AckA1', 2);
    const b = await signUp(s, 'AckB2', 2);
    await s.call('POST', '/v1/ranked/queue', {}, a.token);
    const qb = await s.call('POST', '/v1/ranked/queue', {}, b.token);
    expect(qb.data.status).toBe('matched');
    s.advance(10_000);
    const pa = await s.call('GET', '/v1/ranked/queue', undefined, a.token);
    expect(pa.data.status).toBe('matched');
    expect(pa.data.roomCode).toBe(qb.data.roomCode);
  });

  it('indexes matches(started_ms), closes Quick Play rooms on settle, and excludes expired-ack rooms from inMatch', async () => {
    const s = makeServer({ JOIN_ACK_SEC: '10' });
    const plan = s.store.sql.exec(`EXPLAIN QUERY PLAN SELECT COUNT(*) FROM matches WHERE started_ms >= 1`).toArray();
    expect(plan.map((r) => r.detail).join(' ')).toContain('matches_started');

    const a = await signUp(s, 'QCloseA', 2);
    const b = await signUp(s, 'QCloseB', 2);
    await s.call('POST', '/v1/ranked/queue', { mode: 'quick' }, a.token, APP());
    const qb = await s.call('POST', '/v1/ranked/queue', { mode: 'quick' }, b.token, APP());
    expect(qb.data.status).toBe('matched');
    const code = qb.data.roomCode;

    // Before A acks, if ackMs elapses, liveStats excludes the expired-ack room from inMatch even before sweep()
    s.advance(11_000);
    expect((await s.call('GET', '/v1/info')).data.live.inMatch).toBe(0);

    // Start a fresh Quick Play match, ack both, start, submit both results -> room auto-closes on settle
    const c = await signUp(s, 'QCloseC', 2);
    const d = await signUp(s, 'QCloseD', 2);
    await s.call('POST', '/v1/ranked/queue', { mode: 'quick' }, c.token, APP());
    const qd = await s.call('POST', '/v1/ranked/queue', { mode: 'quick' }, d.token, APP());
    const qCode = qd.data.roomCode;
    await s.call('GET', '/v1/ranked/queue', undefined, c.token, APP());
    const ep = (n) => ({ public: `203.0.113.${n}:41000`, local: `192.168.${n}.10:41000`, nonce: 'AAAAAAAAAAA=', nat: 'cone' });
    await s.call('POST', `/v1/rooms/${qCode}/endpoint`, ep(3), c.token, APP());
    await s.call('POST', `/v1/rooms/${qCode}/endpoint`, ep(4), d.token, APP());
    const s0 = await s.call('POST', `/v1/rooms/${qCode}/started`, {}, c.token, APP());
    const s1 = await s.call('POST', `/v1/rooms/${qCode}/started`, {}, d.token, APP());
    const mid = s0.data.matchId || s1.data.matchId;
    expect((await s.call('GET', '/v1/info')).data.live.inMatch).toBe(2);

    const resBody = { result: 0, score0: 3, score1: 1, checksum: 'deadbeef01' };
    await s.call('POST', `/v1/matches/${mid}/result`, resBody, c.token, APP());
    await s.call('POST', `/v1/matches/${mid}/result`, resBody, d.token, APP());

    const roomAfter = s.store.sql.exec(`SELECT state, closed_reason FROM rooms WHERE code = ?`, qCode).toArray()[0];
    expect(roomAfter).toEqual({ state: 'closed', closed_reason: 'match_over' });
    expect((await s.call('GET', '/v1/info')).data.live.inMatch).toBe(0);
    // C can immediately re-queue without hitting 409 in_ranked_match
    const requeue = await s.call('POST', '/v1/ranked/queue', { mode: 'quick' }, c.token, APP());
    expect(requeue.status).toBe(200);
    expect(code).toBeTruthy();
  });

  it('counts the first post-midnight alarm on the new UTC day instead of zeroing it in rollover', async () => {
    const s = makeServer();
    s.app.sweep();
    s.advance(24 * 60 * 60 * 1000);
    s.app.sweep();
    const st = await s.call('GET', '/v1/admin/stats', undefined, undefined, { authorization: `Bearer ${s.env.ADMIN_TOKEN}` });
    expect(st.data.budget.alarms).toBe(1);
  });

  it('DELETE /v1/ranked/queue?switch=1 returns alreadyMatched room instead of voiding a freshly paired match', async () => {
    const s = makeServer();
    const a = await signUp(s, 'SwRaceA', 2);
    const b = await signUp(s, 'SwRaceB', 2);
    await s.call('POST', '/v1/ranked/queue', {}, a.token, APP());
    const jb = await s.call('POST', '/v1/ranked/queue', {}, b.token, APP());
    expect(jb.status).toBe(200);
    expect(jb.data.status).toBe('matched');
    const code = jb.data.roomCode;
    // Player A hits Triangle-to-switch just after B paired with them: must return matched room, NOT delete & void
    const sw = await s.call('DELETE', '/v1/ranked/queue?switch=1', undefined, a.token, APP());
    expect(sw.status).toBe(200);
    expect(sw.data.ok).toBe(false);
    expect(sw.data.alreadyMatched).toBe(true);
    expect(sw.data.status).toBe('matched');
    expect(sw.data.roomCode).toBe(code);
    expect(sw.data.room?.code).toBe(code);
    const room = s.store.sql.exec(`SELECT state FROM rooms WHERE code = ?`, code).toArray()[0];
    expect(room.state).toBe('joined');
  });
});
