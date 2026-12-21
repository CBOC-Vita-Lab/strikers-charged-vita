// The Worker in front of the object (src/worker.js) in node: a fake object namespace runs the real application. What the Worker learns from
// the object's answers (budget level, blocks) must stop later requests there, with no object request; the memo looks at the object once a minute.
import { describe, it, expect, vi, beforeEach } from 'vitest';
import { makeServer, signUp } from '../helpers.js';

async function setup(envOverrides = {}) {
  vi.resetModules();
  const srv = makeServer(envOverrides);
  const calls = { n: 0, paths: [] };
  const env = {
    ...srv.env,
    RATE_LIMIT_SCALE: envOverrides.EDGE_SCALE || '1000',
    GAME: {
      idFromName: () => 'main',
      get: () => ({ fetch: (req) => { calls.n++; calls.paths.push(new URL(req.url).pathname); return srv.app.handle(req); } }),
    },
  };
  const worker = (await import('../../src/worker.js')).default;
  const go = async (method, path, body, token, ip = '203.0.113.7') => {
    const init = { method, headers: { 'cf-connecting-ip': ip, ...(token ? { authorization: `Bearer ${token}` } : {}), ...(body ? { 'content-type': 'application/json' } : {}) } };
    if (body !== undefined) init.body = JSON.stringify(body);
    const r = await worker.fetch(new Request(`https://svc.invalid${path}`, init), env);
    const text = await r.text();
    let data; try { data = JSON.parse(text); } catch { data = text; }
    return { status: r.status, data, headers: r.headers };
  };
  return { srv, calls, go, env, worker };
}

describe('Worker gate', () => {
  it('once the object says the budget is over for new sessions, the Worker refuses them itself: no more object requests', async () => {
    const { srv, calls, go } = await setup({ DAILY_REQUEST_BUDGET: '50', BUDGET_BROWSE_PCT: '60' });
    const a = await signUp(srv, 'Alice1');
    for (let i = 0; i < 45; i++) await go('GET', '/v1/time', undefined, undefined, `203.0.113.${1 + (i % 100)}`);
    // the first refused request reaches the object, which answers with the header; the Worker remembers
    const first = await go('POST', '/v1/rooms', undefined, a.token);
    expect(first.status).toBe(503);
    expect(first.data.error.code).toBe('over_budget');
    const before = calls.n;
    for (let i = 0; i < 20; i++) {
      const r = await go('POST', '/v1/rooms', undefined, a.token);
      expect(r.status).toBe(503);
      expect(r.headers.get('retry-after')).toBeTruthy();
    }
    expect(calls.n).toBe(before); // 20 refusals, no object request
    // matches in progress still reach the object
    const live = await go('GET', '/v1/ranked/queue', undefined, a.token);
    expect(live.status).toBe(200);
    expect(calls.n).toBe(before + 1);
  });

  it('an address over its daily ceiling is answered by the Worker until midnight; others are not affected', async () => {
    const { calls, go } = await setup({ ADDR_OPEN_DAY: '5' });
    for (let i = 0; i < 5; i++) expect((await go('GET', '/v1/time', undefined, undefined, '203.0.113.80')).status).toBe(200);
    expect((await go('GET', '/v1/time', undefined, undefined, '203.0.113.80')).status).toBe(429); // from the object, with x-msc-block
    const n = calls.n;
    for (let i = 0; i < 10; i++) {
      const r = await go('GET', '/v1/time', undefined, undefined, '203.0.113.80');
      expect(r.status).toBe(429);
      expect(r.data.error.reason).toBe('daily_cap');
    }
    expect(calls.n).toBe(n);
    expect((await go('GET', '/v1/time', undefined, undefined, '203.0.113.81')).status).toBe(200);
  });

  it('an account over its daily ceiling is answered by the Worker; other accounts go through', async () => {
    const { srv, calls, go } = await setup({ ACCOUNT_DAY_REQUESTS: '10', ADDR_DAY_REQUESTS: '0' });
    const a = await signUp(srv, 'Alice1');
    const b = await signUp(srv, 'Bobby2');
    for (let i = 0; i < 10; i++) expect((await go('GET', '/v1/me', undefined, a.token)).status).toBe(200);
    expect((await go('GET', '/v1/me', undefined, a.token)).status).toBe(429);
    const n = calls.n;
    for (let i = 0; i < 5; i++) expect((await go('GET', '/v1/me', undefined, a.token, '198.51.100.9')).status).toBe(429);
    expect(calls.n).toBe(n);
    expect((await go('GET', '/v1/me', undefined, b.token)).status).toBe(200);
  });

  it('the edge buckets are tighter than 1.3: a flood from one address is stopped at 100 requests, no object request after that', async () => {
    const { calls, go } = await setup({ ADDR_OPEN_DAY: '0', EDGE_SCALE: '1' });
    let limited = 0;
    for (let i = 0; i < 160; i++) if ((await go('GET', '/v1/info', undefined, undefined, '203.0.113.99')).status === 429) limited++;
    expect(limited).toBeGreaterThan(40);
    expect(calls.n).toBeLessThanOrEqual(110);
  });
});

describe('public board memo recheck', () => {
  it('a busy page costs the object about one info look a minute, not twelve', async () => {
    const { calls, go } = await setup({});
    const realNow = Date.now;
    let t = realNow();
    Date.now = () => t;
    try {
      for (let i = 0; i < 600; i++) {
        await go('GET', '/v1/public/leaderboard?board=season', undefined, undefined, `203.0.113.${1 + (i % 200)}`);
        t += 1000;
      }
    } finally { Date.now = realNow; }
    const infos = calls.paths.filter((p) => p === '/v1/info').length;
    const boards = calls.paths.filter((p) => p === '/v1/public/leaderboard').length;
    expect(infos).toBeLessThanOrEqual(11);
    expect(boards).toBeLessThanOrEqual(11);
    expect(calls.n).toBeLessThanOrEqual(22);
  });

  it('boardMemo strips internal x-msc-budget and x-msc-block headers before caching', async () => {
    const { env, worker } = await setup({});
    const mockEnv = {
      ...env,
      GAME: {
        idFromName: () => 'main',
        get: () => ({
          fetch: async () => new Response(JSON.stringify({ board: 'season', rows: [] }), {
            status: 200,
            headers: {
              'content-type': 'application/json',
              'cache-control': 'public, max-age=60',
              'x-msc-budget': 'browse-over',
              'x-msc-block': 'addr',
            },
          }),
        }),
      },
    };
    const r1 = await worker.fetch(new Request('https://svc.invalid/v1/public/leaderboard?board=season', {
      headers: { 'cf-connecting-ip': '203.0.113.10' },
    }), mockEnv);
    expect(r1.status).toBe(200);
    // Second request hits boardMemo (different IP so gate doesn't block addr, and route is on): stripped internal headers must not appear
    const r2 = await worker.fetch(new Request('https://svc.invalid/v1/public/leaderboard?board=season', {
      headers: { 'cf-connecting-ip': '203.0.113.11' },
    }), mockEnv);
    expect(r2.status).toBe(200);
    expect(r2.headers.get('x-msc-cache')).toBe('hit');
    expect(r2.headers.get('x-msc-budget')).toBeNull();
    expect(r2.headers.get('x-msc-block')).toBeNull();
  });

  it('memoizes GET /v1/info for 5 s keyed by X-Msc-Build and clears on /v1/admin/switches', async () => {
    const { srv, calls, go, env, worker } = await setup({ ADMIN_TOKEN: 'adm-secret-test' });
    const a = await signUp(srv, 'MemoA1', 2);
    const b = await signUp(srv, 'MemoB2', 2);
    await srv.call('POST', '/v1/ranked/queue', {}, a.token, { 'x-msc-proto': '1', 'x-msc-app': '2.1.0', 'x-msc-build': '1a2b3c4d' });
    await srv.call('POST', '/v1/ranked/queue', { mode: 'quick' }, b.token, { 'x-msc-proto': '1', 'x-msc-app': '2.1.0', 'x-msc-build': 'deadbeef' });

    const getInfo = async (build, ip = '203.0.113.44') => {
      const h = { 'cf-connecting-ip': ip, 'x-msc-proto': '1', 'x-msc-app': '2.1.0' };
      if (build) h['x-msc-build'] = build;
      const r = await worker.fetch(new Request('https://svc.invalid/v1/info', { method: 'GET', headers: h }), env);
      return { status: r.status, data: await r.json(), cache: r.headers.get('x-msc-cache') };
    };

    const realNow = Date.now;
    let t = realNow();
    Date.now = () => t;
    try {
      const before = calls.n;
      const r1 = await getInfo('1a2b3c4d');
      expect(r1.status).toBe(200);
      expect(r1.cache).toBeNull();
      expect(r1.data.live).toMatchObject({ searchingRanked: 1, searchingQuick: 0, otherBuild: 1 });
      const r2 = await getInfo('1A2B3C4D', '203.0.113.45');
      expect(r2.cache).toBe('hit');
      expect(r2.data.live).toMatchObject({ searchingRanked: 1, searchingQuick: 0, otherBuild: 1 });
      expect(calls.n).toBe(before + 1);

      // Different build misses and gets its own slice
      const r3 = await getInfo('deadbeef', '203.0.113.46');
      expect(r3.cache).toBeNull();
      expect(r3.data.live).toMatchObject({ searchingRanked: 0, searchingQuick: 1, otherBuild: 1 });
      expect(calls.n).toBe(before + 2);

      // Admin switches clears infoMemo immediately
      const swBody = JSON.stringify({ kill: [], message: 'hi' });
      const swResp = await worker.fetch(new Request('https://svc.invalid/v1/admin/switches', {
        method: 'POST',
        headers: { 'cf-connecting-ip': '203.0.113.7', authorization: 'Bearer adm-secret-test', 'content-type': 'application/json', 'content-length': String(swBody.length) },
        body: swBody,
      }), env);
      expect(swResp.status).toBe(200);
      const r4 = await getInfo('1a2b3c4d', '203.0.113.47');
      expect(r4.cache).toBeNull();
      expect(r4.data.message).toBe('hi');

      // Expiry after 5 s misses memo
      t += 5001;
      const r5 = await getInfo('1a2b3c4d', '203.0.113.48');
      expect(r5.cache).toBeNull();
      // Cache hit preserves x-msc-proto and survives 70 distinct bogus X-Msc-Build probes (bounded LRU, not clear())
      const r6 = await worker.fetch(new Request('https://svc.invalid/v1/info', { headers: { 'cf-connecting-ip': '203.0.113.49', 'x-msc-build': '1a2b3c4d' } }), env);
      expect(r6.headers.get('x-msc-cache')).toBe('hit');
      expect(r6.headers.get('x-msc-proto')).toBe('1');
      for (let i = 0; i < 70; i++) {
        const fake = `b00000${String(i).padStart(2, '0')}`;
        await getInfo(fake, `203.0.113.${100 + (i % 100)}`);
        if (i % 20 === 0) await getInfo('1a2b3c4d', '203.0.113.50');
      }
      const r7 = await getInfo('1a2b3c4d', '203.0.113.51');
      expect(r7.cache).toBe('hit');
    } finally { Date.now = realNow; }
  });

  it('never whitelists forged Authorization tokens in gate.good via open GET /v1/info', async () => {
    const { env, worker } = await setup();
    const badEnv = {
      ...env,
      GAME: {
        idFromName: () => 'main',
        get: () => ({
          fetch: async (req) => {
            const u = new URL(req.url);
            if (u.pathname === '/v1/info') return new Response(JSON.stringify({ proto: 1, live: { online: 0 } }), { status: 200, headers: { 'content-type': 'application/json', 'x-msc-proto': '1' } });
            return new Response(JSON.stringify({ error: { code: 'daily_cap', reason: 'addr-bad' } }), { status: 429, headers: { 'content-type': 'application/json', 'x-msc-block': 'addr-bad' } });
          },
        }),
      },
    };
    const ip = '203.0.113.88';
    const forged = 'Bearer ' + 'A'.repeat(43);
    // Step 1: Learn addr-bad for ip
    const blocked = await worker.fetch(new Request('https://svc.invalid/v1/me', { headers: { 'cf-connecting-ip': ip, authorization: forged } }), badEnv);
    expect(blocked.status).toBe(429);
    // Step 2: Hit open /v1/info with forged Authorization (cache miss via unique X-Msc-Build)
    const infoResp = await worker.fetch(new Request('https://svc.invalid/v1/info', { headers: { 'cf-connecting-ip': ip, authorization: forged, 'x-msc-build': '99887766' } }), badEnv);
    expect(infoResp.status).toBe(200);
    // Step 3: Authenticated /v1/me with forged token must STILL be rejected at the edge by addr-bad (NOT whitelisted in gate.good)
    let hitDo = false;
    const checkEnv = {
      ...env,
      GAME: { idFromName: () => 'main', get: () => ({ fetch: async () => { hitDo = true; return new Response('{}', { status: 200 }); } }) },
    };
    const retry = await worker.fetch(new Request('https://svc.invalid/v1/me', { headers: { 'cf-connecting-ip': ip, authorization: forged } }), checkEnv);
    expect(retry.status).toBe(429);
    expect(hitDo).toBe(false);
  });
});
