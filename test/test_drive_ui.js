const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');

const script = fs.readFileSync('src/index.html', 'utf8').match(/<script>([\s\S]*?)<\/script>/)[1];
const flush = () => new Promise(resolve => setImmediate(resolve));
const response = data => ({ ok: true, json: async () => data });

async function setup(fetch) {
  const elements = new Map(), listeners = new Map(), timers = new Map();
  let nextTimer = 0;
  function element(id) {
    if (!elements.has(id)) elements.set(id, {
      value: '60', dataset: { drive: 'left' }, setPointerCapture() {}, setAttribute() {},
      addEventListener(type, handler) { listeners.set(id + type, handler); },
    });
    return elements.get(id);
  }
  const left = element('left');
  vm.runInNewContext(script, {
    fetch, URLSearchParams, AbortController,
    document: {
      getElementById: element, querySelectorAll: () => [left],
      addEventListener(type, handler) { listeners.set(type, handler); },
    },
    window: { addEventListener(type, handler) { listeners.set(type, handler); } },
    setTimeout(fn, delay) { timers.set(++nextTimer, { fn, delay }); return nextTimer; },
    clearTimeout(id) { timers.delete(id); },
  });
  await flush();
  return {
    press: () => listeners.get('leftpointerdown')?.({ pointerId: 1, button: 0, preventDefault() {} }),
    release: () => listeners.get('leftpointerup')?.({ pointerId: 1 }),
    text: () => element('drive-status').textContent,
    runTimer(delay) {
      const scheduled = [...timers].find(([, timer]) => timer.delay === delay);
      if (!scheduled) return;
      const [id, timer] = scheduled;
      timers.delete(id);
      return timer.fn();
    },
  };
}

(async () => {
  const calls = [];
  const controls = await setup(async (url, options) => {
    if (url === '/status') return response({ busy: false, ready: true, token: 'step' });
    calls.push([url, options.body ? Object.fromEntries(options.body) : undefined]);
    return response({ token: 'token-' + calls.length });
  });
  controls.press();
  await flush();
  assert.deepEqual(calls, [
    ['/drive/prepare', undefined],
    ['/drive', { direction: 'left', power: '60', token: 'token-1' }],
  ]);
  controls.runTimer(200);
  await flush();
  assert.deepEqual(calls[2], ['/drive', { token: 'token-2' }]);
  controls.release();
  await flush();
  assert.deepEqual(calls[3], ['/drive/stop', { token: 'token-1' }]);
  controls.runTimer(200);
  await flush();
  assert.equal(calls.length, 4, 'release must cancel renewal');

  let finishPrepare;
  const delayedPrepare = new Promise(resolve => { finishPrepare = resolve; });
  const delayedCalls = [];
  const delayed = await setup(async url => {
    if (url === '/status') return response({ busy: false, ready: true, token: 'step' });
    delayedCalls.push(url);
    if (url === '/drive/prepare') return delayedPrepare;
    return response();
  });
  delayed.press();
  delayed.release();
  finishPrepare(response({ token: 'late' }));
  await flush();
  assert.deepEqual(delayedCalls, ['/drive/prepare']);

  const stalled = await setup(async (url, options) => {
    if (url === '/status') return response({ busy: false, ready: true, token: 'step' });
    if (url === '/drive/prepare') return response({ token: 'session' });
    if (url === '/drive/stop') return response();
    return {
      ok: true,
      json: () => new Promise((resolve, reject) => {
        options.signal.addEventListener('abort', () => reject(new Error('aborted')));
      }),
    };
  });
  stalled.press();
  await flush();
  stalled.runTimer(750);
  await flush();
  assert.match(stalled.text(), /Управление прервано/, 'the timeout must include the response body');
  console.log('Tank drive UI: PASS');
})().catch(error => { console.error(error); process.exitCode = 1; });
