// F3 (online watch 28 Nov 2026): when the object throws (the free plan's daily Durable Object limit, a reset, overload), the Worker answers
// JSON 503 the game can read, not Cloudflare's HTML error 1101.
import { describe, it, expect, vi } from 'vitest';

async function workerWith(err) {
  vi.resetModules();
  const worker = (await import('../../src/worker.js')).default;
  const env = { RATE_LIMIT_SCALE: '1000', GAME: { idFromName: () => 'main', get: () => ({ fetch: async () => { throw err; } }) } };
  return async (path) => {
    const r = await worker.fetch(new Request(`https://svc.invalid${path}`, { method: 'GET', headers: { 'cf-connecting-ip': '203.0.113.9' } }), env);
    return { status: r.status, ct: r.headers.get('content-type') || '', retry: r.headers.get('retry-after'), data: JSON.parse(await r.text()) };
  };
}

describe('object throws', () => {
  it('the daily Durable Object limit is answered 503 over_budget JSON with a long wait', async () => {
    const go = await workerWith(new Error('Exceeded allowed volume of requests in Durable Objects free tier.'));
    const r = await go('/v1/info');
    expect(r.status).toBe(503);
    expect(r.ct).toMatch(/application\/json/);
    expect(r.data.error.code).toBe('over_budget');
    expect(r.data.error.retryAfterSec).toBe(120);
    expect(r.retry).toBe('120');
  });
  it('any other throw (a reset after a deploy, overload) is 503 busy with a short retry', async () => {
    for (const e of [new Error('Durable Object reset because its code was updated.'), Object.assign(new Error('Durable Object is overloaded. Requests queued for too long.'), { overloaded: true }), new Error('internal error'), new Error('Durable Object exceeded its memory limit and was reset.'), new Error('Durable Object exceeded its CPU time limit and was reset.'), new Error('Subrequest depth limit exceeded'), Object.assign(new Error('Exceeded allowed volume of requests in Durable Objects free tier.'), { retryable: true }), 'a string throw']) {
      const go = await workerWith(e);
      const r = await go('/v1/info');
      expect(r.status).toBe(503);
      expect(r.data.error.code).toBe('busy');
      expect(r.data.error.retryAfterSec).toBe(3);
    }
  });
  it('the public board path answers JSON 503 too', async () => {
    const go = await workerWith(new Error('Exceeded allowed volume of requests in Durable Objects free tier.'));
    const r = await go('/v1/public/leaderboard?limit=10');
    expect(r.status).toBe(503);
    expect(r.ct).toMatch(/application\/json/);
    expect(r.data.error.code).toBe('over_budget');
  });
});
