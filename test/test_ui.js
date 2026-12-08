const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const script = fs.readFileSync('src/index.html', 'utf8').match(/<script>([\s\S]*?)<\/script>/)[1];
const flush = () => new Promise(resolve => setImmediate(resolve));
const response = data => ({ ok: true, json: async () => data, text: async () => '' });

async function setup(fetch) {
  const elements = new Map(), listeners = new Map(), timers = new Map();
  let nextTimer = 0;
  function element(id) {
    if (!elements.has(id)) elements.set(id, {
      value: id === 'speed' ? '125' : '60', style: {}, classList: { add() {}, remove() {} },
      setPointerCapture() {}, addEventListener(type, fn) { listeners.set(id + type, fn); },
    });
    return elements.get(id);
  }
  vm.runInNewContext(script, {
    fetch, URLSearchParams, AbortController,
    document: { getElementById: element, addEventListener(type, fn) { listeners.set(type, fn); } },
    window: { addEventListener(type, fn) { listeners.set(type, fn); } },
    setTimeout(fn, delay) { timers.set(++nextTimer, { fn, delay }); return nextTimer; },
    clearTimeout(id) { timers.delete(id); },
  });
  await flush();
  return {
    element,
    press(id) { listeners.get(id + 'pointerdown')({ button: 0, pointerId: 7, preventDefault() {} }); },
    release(id) { listeners.get(id + 'pointerup')({ pointerId: 7 }); },
    timer(delay) { const entry = [...timers].find(([, v]) => v.delay === delay); if (entry) { timers.delete(entry[0]); entry[1].fn(); } },
  };
}

(async () => {
  const calls = [];
  const controls = await setup(async (url, options) => {
    if (url === '/status') return response({ busy: false, ready: true, token: 'step', actuatorSteps: -72 });
    calls.push([url, options.body && Object.fromEntries(options.body)]);
    return response({ token: url === '/actuator/prepare' ? 'session' : 'next' });
  });
  assert.equal(controls.element('actuator-count').textContent, '-1,50');
  controls.press('raise');
  await flush();
  assert.deepEqual(calls.slice(0, 2), [
    ['/actuator/prepare', undefined],
    ['/actuator', { token: 'session', direction: '1', speed: '125' }],
  ]);
  assert.equal(controls.element('raise').disabled, false, 'held button remains enabled to receive release');
  assert.equal(controls.element('lower').disabled, true);
  controls.release('raise');
  await flush();
  assert.deepEqual(calls[2], ['/actuator/stop', { token: 'session' }]);
  controls.timer(150);
  await flush();
  assert.equal(calls.length, 3, 'release cancels renewal');
  controls.press('lower');
  await flush();
  assert.equal(calls[4][1].direction, '0');
  controls.release('lower');
  await flush();

  let finish;
  const pending = new Promise(resolve => { finish = resolve; });
  const lateCalls = [];
  const late = await setup(async url => {
    if (url === '/status') return response({ busy: false, ready: true, token: 'step', actuatorSteps: 0 });
    lateCalls.push(url);
    return url === '/actuator/prepare' ? pending : response({ token: 'late' });
  });
  late.press('raise');
  late.release('raise');
  finish(response({ token: 'late' }));
  await flush();
  assert.deepEqual(lateCalls, ['/actuator/prepare'], 'release before offer must not start motion');
  console.log('Actuator UI: PASS');
})().catch(error => { console.error(error); process.exitCode = 1; });
