// mpbeta27 (18 Nov 2026): the ranked / quick queue pairs only consoles of the same build. Two consoles with other builds (or other match rules) can never play
// each other: the game's link refuses every frame of the other one (its fingerprint), so pairing them is a failed match in the players' hands. A ticket
// carries the X-Msc-Build the game sends with every request; an older client that sends none pairs with anyone (as before). QUEUE_SAME_BUILD=0 turns it off.
// Migration 1004 (queue.build) is additive and the code that is live now (r22b, commit 20539dc8) runs on the migrated database.
import { describe, it, expect } from 'vitest';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';
import { makeServer, signUp, HMAC_HEX, T0 } from '../helpers.js';
import { openNodeSql } from '../../src/sqlite-node.js';
import { createApp } from '../../src/core/app.js';

const B1 = '1a2b3c4d';
const B2 = 'cafef00d';
const queue = (s, who, build, body) => s.call('POST', '/v1/ranked/queue', body, who.token, build ? { 'x-msc-build': build } : {});
const poll = (s, who) => s.call('GET', '/v1/ranked/queue', undefined, who.token);

describe('the queue pairs the same build only', () => {
  it('two consoles of one build pair at once', async () => {
    const s = makeServer();
    const a = await signUp(s, 'Aaa1');
    const b = await signUp(s, 'Bbb2');
    expect((await queue(s, a, B1)).data.status).toBe('queued');
    s.advance(1000);
    expect((await queue(s, b, B1)).data.status).toBe('matched');
  });

  it('two builds never pair, however long they wait; each pairs with its own build', async () => {
    const s = makeServer();
    const a = await signUp(s, 'Aaa1');
    const b = await signUp(s, 'Bbb2');
    await queue(s, a, B1);
    s.advance(1000);
    expect((await queue(s, b, B2)).data.status).toBe('queued');
    for (let i = 0; i < 6; ++i) {
      s.advance(5000);
      expect((await poll(s, a)).data.status).toBe('queued');
      expect((await poll(s, b)).data.status).toBe('queued');
    }
    const c = await signUp(s, 'Ccc3');
    expect((await queue(s, c, B2)).data.status).toBe('matched');   // the other B2 waiter
    expect((await poll(s, b)).data.status).toBe('matched');
    expect((await poll(s, a)).data.status).toBe('queued');
  });

  it('the build is compared without regard to case', async () => {
    const s = makeServer();
    const a = await signUp(s, 'Aaa1');
    const b = await signUp(s, 'Bbb2');
    await queue(s, a, B2.toUpperCase());
    s.advance(1000);
    expect((await queue(s, b, B2)).data.status).toBe('matched');
  });

  it('a ticket without a build (an older client) pairs with anyone, both ways', async () => {
    const s = makeServer();
    const a = await signUp(s, 'Aaa1');
    const b = await signUp(s, 'Bbb2');
    await queue(s, a, null);
    s.advance(1000);
    expect((await queue(s, b, B1)).data.status).toBe('matched');
    const c = await signUp(s, 'Ccc3');
    const d = await signUp(s, 'Ddd4');
    await queue(s, c, B2);
    s.advance(1000);
    expect((await queue(s, d, null)).data.status).toBe('matched');
  });

  it('the quick queue follows the same rule', async () => {
    const s = makeServer();
    const a = await signUp(s, 'Aaa1');
    const b = await signUp(s, 'Bbb2');
    await queue(s, a, B1, { mode: 'quick' });
    s.advance(1000);
    expect((await queue(s, b, B2, { mode: 'quick' })).data.status).toBe('queued');
    const c = await signUp(s, 'Ccc3');
    expect((await queue(s, c, B1, { mode: 'quick' })).data.status).toBe('matched');
  });

  it('QUEUE_SAME_BUILD=0 pairs any builds (the 1.3.0 rule)', async () => {
    const s = makeServer({ QUEUE_SAME_BUILD: '0' });
    const a = await signUp(s, 'Aaa1');
    const b = await signUp(s, 'Bbb2');
    await queue(s, a, B1);
    s.advance(1000);
    expect((await queue(s, b, B2)).data.status).toBe('matched');
  });

  it('a malformed build header is refused at the edge as before (and never stored)', async () => {
    const s = makeServer();
    const a = await signUp(s, 'Aaa1');
    const r = await queue(s, a, 'not-hex!');
    expect(r.status).toBe(400);
    expect(s.store.sql.exec('SELECT COUNT(*) AS n FROM queue').toArray()[0].n).toBe(0);
  });

  it('migration 1004 adds queue.build once and can run again', async () => {
    const s = makeServer();
    const cols = s.store.sql.exec('PRAGMA table_info(queue)').toArray().map((r) => r.name);
    expect(cols.filter((c) => c === 'build').length).toBe(1);
    const env = { RANK_HMAC_KEY_HEX: HMAC_HEX, ADMIN_TOKEN: 'test-admin-token-0123456789', TURN_PROVIDER: 'stub', REQUIRE_APP_VERSION: '0', RATE_LIMIT_SCALE: '1000' };
    expect(() => createApp({ sql: s.store.sql, tx: s.store.tx, env, now: () => T0 })).not.toThrow();   // a second start on the same database
    const ids = s.store.sql.exec('SELECT id FROM _migrations ORDER BY id').toArray().map((r) => r.id);
    expect(ids).toContain(1004);                           // later steps (1005, 1006) may follow it
  });

  it('415ab0c3 (2.0/2.0.1 No-Mega ON) and 435ab3e9 (standard 2.0-2.2) NEVER pair and show as otherBuild, while 435ab3e9 across 2.0-2.2 pairs normally', async () => {
    const s = makeServer();
    const oldNoMega1 = await signUp(s, 'OldNoMega');
    const oldNoMega2 = await signUp(s, 'OldNoMg2');
    const std20 = await signUp(s, 'Std200');
    const std22 = await signUp(s, 'Std220');
    const quickOld = await signUp(s, 'OldQuick1');
    const quickStd = await signUp(s, 'NewQuick2');

    // Legacy 2.0/2.0.1 No-Mega ON client queues Ranked with 415ab0c3 -> stored verbatim (lowercase), never rewritten
    const qa = await queue(s, oldNoMega1, '415ab0c3');
    expect(qa.status).toBe(200);
    expect(qa.data.status).toBe('queued');
    expect(s.store.sql.exec('SELECT build FROM queue WHERE pid = ?', oldNoMega1.pid).toArray()[0].build).toBe('415ab0c3');

    // /v1/info from 435ab3e9 sees 415ab0c3 as otherBuild=1 (searchingRanked=0), while 415ab0c3 sees searchingRanked=1, otherBuild=0
    const infoStd = (await s.call('GET', '/v1/info', undefined, undefined, { 'x-msc-build': '435ab3e9' })).data.live;
    const infoOld = (await s.call('GET', '/v1/info', undefined, undefined, { 'x-msc-build': '415ab0c3' })).data.live;
    expect(infoStd).toMatchObject({ searchingRanked: 0, searchingQuick: 0, otherBuild: 1 });
    expect(infoOld).toMatchObject({ searchingRanked: 1, searchingQuick: 0, otherBuild: 0 });

    // Standard 2.0 console (435ab3e9) joins Ranked -> must NOT pair with 415ab0c3 and sees otherBuild=1
    s.advance(1000);
    const qb = await s.call('POST', '/v1/ranked/queue', undefined, std20.token, { 'x-msc-app': '2.0.0', 'x-msc-build': '435ab3e9' });
    expect(qb.status).toBe(200);
    expect(qb.data.status).toBe('queued');
    expect(qb.data.live).toMatchObject({ searchingRanked: 1, searchingQuick: 0, otherBuild: 1 });

    // Standard 2.2 console (435ab3e9) joins Ranked -> pairs immediately with Standard 2.0 (435ab3e9), NOT with 415ab0c3
    s.advance(1000);
    const qc = await s.call('POST', '/v1/ranked/queue', undefined, std22.token, { 'x-msc-app': '2.2.0', 'x-msc-build': '435AB3E9' });
    expect(qc.status).toBe(200);
    expect(qc.data.status).toBe('matched');
    expect((await poll(s, std20)).data.status).toBe('matched');
    expect((await poll(s, oldNoMega1)).data.status).toBe('queued');

    // Two 415ab0c3 consoles still pair with each other normally
    s.advance(1000);
    expect((await queue(s, oldNoMega2, '415ab0c3')).data.status).toBe('matched');

    // Quick Play: 415ab0c3 and 435ab3e9 do NOT pair, and 405aaf30 / 425ab256 do NOT pair
    expect((await queue(s, quickOld, '415ab0c3', { mode: 'quick' })).data.status).toBe('queued');
    s.advance(1000);
    expect((await queue(s, quickStd, '435ab3e9', { mode: 'quick' })).data.status).toBe('queued');

    const nkOld = await signUp(s, 'NkOld1');
    const nkStd = await signUp(s, 'NkNew2');
    expect((await queue(s, nkOld, '405aaf30', { mode: 'quick' })).data.status).toBe('queued');
    s.advance(1000);
    expect((await queue(s, nkStd, '425ab256', { mode: 'quick' })).data.status).toBe('queued');
  });

  it('raw pre-existing 415ab0c3 / 405aaf30 DB queue rows do NOT pair with 435ab3e9 / 425ab256', async () => {
    const s = makeServer();
    const a = await signUp(s, 'RawOld1');
    const b = await signUp(s, 'RawNew2');
    const c = await signUp(s, 'RawNk1');
    const d = await signUp(s, 'RawNk2');
    s.store.sql.exec(
      `INSERT INTO queue (pid, region, rating, enqueued_ms, last_poll_ms, status, ticket_id, ticket_hash, mode, build)
       VALUES (?, 2, 1000, ?, ?, 'queued', 'rawtick01', 'rawhash01', 'ranked', '415ab0c3')`,
      a.pid, s.clock.now, s.clock.now,
    );
    s.advance(1000);
    const qb = await queue(s, b, '435ab3e9');
    expect(qb.status).toBe(200);
    expect(qb.data.status).toBe('queued');
    expect(qb.data.live).toMatchObject({ searchingRanked: 1, otherBuild: 1 });
    s.store.sql.exec(
      `INSERT INTO queue (pid, region, rating, enqueued_ms, last_poll_ms, status, ticket_id, ticket_hash, mode, build)
       VALUES (?, 2, 1000, ?, ?, 'queued', 'rawtick02', 'rawhash02', 'quick', '405AAF30')`,
      c.pid, s.clock.now, s.clock.now,
    );
    s.advance(1000);
    const qd = await queue(s, d, '425ab256', { mode: 'quick' });
    expect(qd.status).toBe(200);
    expect(qd.data.status).toBe('queued');
  });
});

// The code that is live (r22b): after this deploy a rollback runs it on a database that has migration 1004. Its queue INSERT names no `build`, so the column's
// default '' is stored, and '' pairs with anyone: the old code pairs as it always did, and the new code then treats its tickets as older clients.
const LIVE = '20539dc8';
let have = false;
try { execFileSync('git', ['cat-file', '-e', `${LIVE}^{commit}`], { stdio: 'ignore' }); have = true; } catch { have = false; }

describe.skipIf(!have)('rollback to the live code after migration 1004', () => {
  it('the live code queues and pairs on the migrated database, and the new code reads its tickets', async () => {
    const dir = mkdtempSync(join(tmpdir(), 'msc-rollback-1004-'));
    try {
      const tar = execFileSync('git', ['-C', '..', 'archive', LIVE, 'server/src']);
      execFileSync('tar', ['-x', '-C', dir], { input: tar });
      const { createApp: liveApp } = await import(pathToFileURL(join(dir, 'server/src/core/app.js')).href);
      const env = { RANK_HMAC_KEY_HEX: HMAC_HEX, ADMIN_TOKEN: 'test-admin-token-0123456789', TURN_PROVIDER: 'stub', REQUIRE_APP_VERSION: '0', RATE_LIMIT_SCALE: '1000', MIN_MATCH_SEC: '0' };
      const n = makeServer(env);                       // the new code: migrates to 1004
      const a = await signUp(n, 'Aaa1');
      const b = await signUp(n, 'Bbb2');
      const clock = { now: T0 };
      const o = liveApp({ sql: n.store.sql, tx: n.store.tx, env, now: () => clock.now });   // the rollback
      let ip = 0;
      const call = async (app, method, path, token, headers = {}) => {
        const h = { 'cf-connecting-ip': `198.51.100.${(ip++ % 250) + 1}`, authorization: `Bearer ${token}`, ...headers };
        const r = await app.handle(new Request(`https://t.invalid${path}`, { method, headers: h }));
        return { status: r.status, data: JSON.parse(await r.text()) };
      };
      const qa = await call(o, 'POST', '/v1/ranked/queue', a.token, { 'x-msc-build': B1 });
      expect(qa.status).toBe(200);
      expect(qa.data.status).toBe('queued');
      expect(n.store.sql.exec('SELECT build FROM queue').toArray()[0].build).toBe('');   // the old INSERT leaves the default
      clock.now += 1000;
      const qb = await call(o, 'POST', '/v1/ranked/queue', b.token, { 'x-msc-build': B2 });
      expect(qb.data.status).toBe('matched');           // the live rule: any build
      expect(() => o.sweep()).not.toThrow();
      // and the new code again (roll forward) on the same database: the tickets the old code wrote pair with anyone
      const c = await signUp(n, 'Ccc3');
      const d = await signUp(n, 'Ddd4');
      await call(o, 'POST', '/v1/ranked/queue', c.token, { 'x-msc-build': B1 });
      n.advance(1000);
      const qd = await n.call('POST', '/v1/ranked/queue', undefined, d.token, { 'x-msc-build': B2 });
      expect(qd.data.status).toBe('matched');
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });
});
