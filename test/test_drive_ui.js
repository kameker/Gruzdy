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
      value: '60', style: {}, classList: { add() {}, remove() {} }, setPointerCapture() {},
      getBoundingClientRect: () => ({ left: 0, top: 0, width: 200, height: 200 }),
      addEventListener(type, handler) { listeners.set(id + type, handler); },
    });
    return elements.get(id);
  }
  vm.runInNewContext(script, {
    fetch, URLSearchParams, AbortController,
    document: {
      getElementById: element,
      addEventListener(type, handler) { listeners.set(type, handler); },
    },
    window: { addEventListener(type, handler) { listeners.set(type, handler); } },
    setTimeout(fn, delay) { timers.set(++nextTimer, { fn, delay }); return nextTimer; },
    clearTimeout(id) { timers.delete(id); },
  });
  await flush();
  const point = (type, x, y, buttons = 1) => listeners.get('joystick' + type)?.({
    clientX: x, clientY: y, pointerId: 1, pointerType: 'mouse', button: 0, buttons, preventDefault() {},
  });
  return {
    press: (x = 100, y = 100) => point('pointerdown', x, y),
    move: (x, y, buttons) => point('pointermove', x, y, buttons),
    release: () => point('pointerup'),
    keyDown: key => listeners.get('joystickkeydown')?.({ key, preventDefault() {} }),
    keyUp: key => listeners.get('keyup')?.({ key, preventDefault() {} }),
    stick: () => element('joystick-thumb').style.transform,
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
  assert.deepEqual(calls, [], 'touching the center must not start a motion session');
  controls.move(100, 66);
  await flush();
  assert.deepEqual(calls, [
    ['/drive/prepare', undefined],
    ['/drive', { x: '0', y: '44', power: '60', token: 'token-1' }],
  ]);
  controls.move(200, 30);
  controls.runTimer(150);
  await flush();
  assert.deepEqual(calls[2], ['/drive', { x: '82', y: '57', power: '60', token: 'token-2' }]);
  controls.move(104, 100);
  await flush();
  assert.deepEqual(calls[3], ['/drive/stop', { token: 'token-1' }]);
  controls.move(100, 168);
  await flush();
  assert.deepEqual(calls[5], ['/drive', { x: '0', y: '-100', power: '60', token: 'token-5' }]);
  controls.release();
  await flush();
  assert.deepEqual(calls[6], ['/drive/stop', { token: 'token-5' }]);
  assert.equal(controls.stick(), '');
  controls.runTimer(150);
  await flush();
  assert.equal(calls.length, 7, 'release must cancel renewal');

  controls.keyDown('ArrowUp');
  controls.keyDown('ArrowRight');
  await flush();
  assert.deepEqual(calls[8], ['/drive', { x: '71', y: '71', power: '60', token: 'token-8' }]);
  controls.keyUp('ArrowRight');
  controls.runTimer(150);
  await flush();
  assert.deepEqual(calls[9], ['/drive', { x: '0', y: '100', power: '60', token: 'token-9' }]);
  controls.keyUp('ArrowUp');
  await flush();
  assert.deepEqual(calls[10], ['/drive/stop', { token: 'token-8' }]);

  controls.press(100, 32);
  await flush();
  controls.move(100, 32, 2);
  await flush();
  assert.deepEqual(calls[13], ['/drive/stop', { token: 'token-12' }]);

  let finishPrepare;
  const delayedPrepare = new Promise(resolve => { finishPrepare = resolve; });
  const delayedCalls = [];
  const delayed = await setup(async url => {
    if (url === '/status') return response({ busy: false, ready: true, token: 'step' });
    delayedCalls.push(url);
    if (url === '/drive/prepare') return delayedPrepare;
    return response();
  });
  delayed.press(100, 32);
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
  stalled.press(100, 32);
  await flush();
  stalled.runTimer(900);
  await flush();
  assert.match(stalled.text(), /Управление прервано/, 'the timeout must include the response body');

  let finishMotion;
  const delayedMotion = new Promise(resolve => { finishMotion = resolve; });
  const centerCalls = [];
  const centering = await setup(async (url, options) => {
    if (url === '/status') return response({ busy: false, ready: true, token: 'step' });
    centerCalls.push([url, options.body ? Object.fromEntries(options.body) : undefined]);
    if (url === '/drive') return delayedMotion;
    return response({ token: 'held' });
  });
  centering.press(100, 32);
  await flush();
  centering.move(100, 100);
  await flush();
  assert.deepEqual(centerCalls[2], ['/drive/stop', { token: 'held' }]);
  finishMotion(response({ token: 'late-motion' }));
  await flush();
  centering.runTimer(150);
  assert.equal(centerCalls.length, 3, 'a late reply cannot resume motion while centered');
  assert.match(centering.text(), /Тяга отключена/);

  let grant;
  const pendingOffer = new Promise(resolve => { grant = resolve; });
  const pendingCalls = [];
  const reSteer = await setup(async (url, options) => {
    if (url === '/status') return response({ busy: false, ready: true, token: 'step' });
    pendingCalls.push([url, options.body ? Object.fromEntries(options.body) : undefined]);
    return url === '/drive/prepare' ? pendingOffer : response({ token: 'next' });
  });
  reSteer.press(100, 32);
  reSteer.move(100, 100);
  reSteer.move(168, 100);
  grant(response({ token: 'offered' }));
  await flush();
  assert.deepEqual(pendingCalls, [
    ['/drive/prepare', undefined],
    ['/drive', { x: '100', y: '0', power: '60', token: 'offered' }],
  ]);
  console.log('Tank drive UI: PASS');
})().catch(error => { console.error(error); process.exitCode = 1; });
