// Execute the delivered viewer against browser boundary doubles. Assertions
// observe displayed cels and user controls; no source tokens are inspected.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const page = JSON.parse(fs.readFileSync(process.argv[2], 'utf8'));

async function openPage(failImage = false) {
  const state = {now: 0, callbacks: [], frames: [], shown: undefined};
  const elements = page.elements.map(row => ({...row, checked: false}));
  const buttons = elements.filter(row => row.tag === 'button');
  const control = label => buttons.find(row => row.textContent === label);
  const controls = Object.fromEntries(['Play', 'Restart', 'Previous cel', 'Next cel']
    .map(label => [label, control(label)]));
  assert(Object.values(controls).every(Boolean), 'viewer controls are available');
  const status = elements.find(row => row.tag === 'p' && /Loading/.test(row.textContent));
  const loop = elements.find(row => row.tag === 'input' && row.type === 'checkbox');
  const events = new Map();
  const context = {
    clearRect() {},
    drawImage(image) {state.shown = state.frames.indexOf(image.src);},
  };
  elements.filter(row => row.tag === 'canvas').forEach(row => {
    row.getContext = kind => {assert.equal(kind, '2d'); return context;};
  });
  const document = {
    hidden: false,
    getElementById(id) {const result = elements.find(row => row.id === id); assert(result); return result;},
    querySelectorAll(selector) {assert.equal(selector, 'button'); return buttons;},
    addEventListener(event, callback) {
      if (!events.has(event)) events.set(event, []);
      events.get(event).push(callback);
    },
  };
  class Image {
    set src(value) {
      assert(value.startsWith('data:image/png;base64,'), 'offline images are embedded');
      this.value = value;
      const index = state.frames.push(value) - 1;
      queueMicrotask(() => failImage && index === 0 ? this.onerror(new Error('decode failed')) : this.onload());
    }
    get src() {return this.value;}
  }
  vm.runInNewContext(page.scripts.join('\n'), {
    document, Image, performance: {now: () => state.now},
    requestAnimationFrame: callback => state.callbacks.push(callback),
    fetch() {throw new Error('offline viewer attempted a network request');},
  });
  await new Promise(resolve => setImmediate(resolve));
  const advance = now => {
    state.now = now;
    const pending = state.callbacks.splice(0);
    pending.forEach(callback => callback(now));
  };
  const click = label => {
    const button = controls[label]; assert(!button.disabled); button.onclick();
  };
  const hide = hidden => {
    document.hidden = hidden;
    (events.get('visibilitychange') || []).forEach(callback => callback());
  };
  return {state, buttons, controls, status, loop, advance, click, hide};
}

(async () => {
  const page = await openPage();
  const {state, click, advance, hide, controls, loop} = page;
  assert.equal(state.shown, 0);
  assert(page.buttons.every(button => !button.disabled));
  click('Next cel'); assert.equal(state.shown, 1);
  click('Next cel'); assert.equal(state.shown, 2);
  click('Previous cel'); assert.equal(state.shown, 1);
  click('Restart'); assert.equal(state.shown, 0);
  click('Previous cel'); assert.equal(state.shown, 0);
  for (let i = 0; i < 12; ++i) click('Next cel');
  assert.equal(state.shown, 8);
  click('Restart'); assert.equal(state.shown, 0);

  // An old callback must not advance a newly restarted playback session.
  click('Play');
  const stale = state.callbacks.shift(); assert(stale);
  click('Play'); click('Restart'); click('Play');
  stale(1000); assert.equal(state.shown, 0);
  advance(51); assert.equal(state.shown, 1);
  hide(true);
  advance(5000); assert.equal(state.shown, 1);
  hide(false); advance(5001); assert.equal(state.shown, 1);
  assert.equal(controls.Play.textContent, 'Play');
  click('Play'); advance(5101); assert.equal(state.shown, 2);

  click('Restart'); click('Play'); advance(7101);
  assert.equal(state.shown, 8);
  assert.equal(controls.Play.textContent, 'Play');
  advance(9101); assert.equal(state.shown, 8);
  click('Restart'); loop.checked = true; loop.onchange(); click('Play');
  advance(9101 + 80 * 1000 / 60); assert.equal(state.shown, 1);
  click('Restart'); assert.equal(state.shown, 0);

  const failed = await openPage(true);
  assert(failed.buttons.every(button => button.disabled));
  assert.match(failed.status.textContent, /Cannot decode/);
  assert.equal(failed.state.shown, undefined);
  process.stdout.write(JSON.stringify(state.frames));
})().catch(error => {console.error(error); process.exitCode = 1;});
