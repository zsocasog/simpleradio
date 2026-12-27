const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const test = require('node:test');
const ui = fs.readFileSync(path.resolve(__dirname, '../../data/ui.js'), 'utf8');

function preview() {
  const frames = new Map(), nodes = {}, events = {};
  let sequence = 0, observer;
  const motion = { matches: false, addEventListener(type, fn) { this[type] = fn; } };
  const id = name => nodes[name] ??= {
    style: {}, classList: { toggle() {} }, selectedOptions: [{ textContent: name }],
    replaceChildren(...bars) { this.children = bars; },
    set innerHTML(html) { this.markup = html; this.children = []; }
  };
  class IntersectionObserver {
    constructor(fn) { observer = fn; }
    observe(element) { assert.equal(element, id('layoutPreviewFooter')); }
  }
  const document = {
    hidden: false, readyState: 'loading', documentElement: { lang: 'hu' },
    getElementById: id, addEventListener(type, fn) { events[type] = fn; },
    createElementNS(ns, name) {
      assert.equal(name, 'rect');
      return { setAttribute(key, value) { this[key] = value; } };
    }
  };
  const context = { window: { matchMedia: () => motion, IntersectionObserver }, document,
    IntersectionObserver, numberValue: () => 48,
    requestAnimationFrame(fn) { frames.set(++sequence, fn); return sequence; },
    cancelAnimationFrame(key) { frames.delete(key); } };
  vm.runInNewContext(ui, context);
  const radio = context.window.SRUI;
  radio.ready = true;
  radio.lastPlayer = { playing: false, station: 'Radio' };
  const footer = id('layoutPreviewFooter');
  return {
    frames, footer, id,
    show(mode, style = 'bars') {
      id('displayFooterMode').value = mode;
      id('displayVuStyle').value = style;
      radio.updateLayoutPreview();
    },
    visible(on) { observer([{ isIntersecting: on }]); },
    hidden(on) { document.hidden = on; events.visibilitychange(); },
    reduced(on) { motion.matches = on; motion.change(); },
    step(ms) {
      assert.equal(frames.size, 1);
      const [key, fn] = frames.entries().next().value;
      frames.delete(key);
      fn(ms);
      return Array.from(footer.children, bar => bar.height);
    }
  };
}

test('preview has four distinct synthetic meters on the LCD grid, even when playback is stopped', () => {
  const h = preview(), snapshots = new Set();
  h.show('spectrum');
  h.visible(true);
  let ms = 0;
  for (const style of ['spectrum', 'bars', 'symmetric', 'classic']) {
    h.show(style === 'spectrum' ? 'spectrum' : 'vu', style);
    const bars = h.footer.children;
    assert.equal(bars.length, 24);
    const sizes = new Set(), samples = new Set();
    for (let i = 0; i < 50; i++) {
      const heights = h.step(ms += 40);
      samples.add(heights.join(','));
      sizes.add(heights.filter(Boolean).length);
      assert.equal(h.footer.children, bars);
      bars.forEach(({x, y, width, height}, index) => {
        assert.equal(x, 51 + index * 16);
        assert.equal(width, 9);
        assert.ok(y >= 246 && y + height <= 311);
        if (style === 'bars') assert.equal(y + height, 311);
        else if (height) assert.equal(y + (height - 1) / 2, 278);
      });
      if (style === 'classic') {
        assert.ok(heights[11] && heights[12]);
        assert.match(heights.map(v => +!!v).join(''), /^0*1+0*$/);
      } else assert.ok(heights.every(Boolean));
    }
    assert.ok(samples.size > 25);
    if (style === 'classic') assert.ok(sizes.size >= 6);
    snapshots.add(samples.values().next().value);
  }
  assert.equal(snapshots.size, 4);
});

test('one preview loop survives metadata and style changes and stops for hidden, reduced or static views', () => {
  const h = preview();
  h.show('spectrum');
  assert.equal(h.frames.size, 0);
  h.visible(true);
  const initial = h.footer.children;
  const start = h.step(50);
  h.id('current-station').textContent = 'New title';
  h.show('spectrum');
  assert.deepEqual(h.step(60), start);
  h.show('vu', 'symmetric');
  assert.equal(h.footer.children, initial);
  assert.notDeepEqual(h.step(90), start);
  h.hidden(true);
  assert.equal(h.frames.size, 0);
  h.hidden(false);
  h.visible(false);
  assert.equal(h.frames.size, 0);
  h.reduced(true);
  h.visible(true);
  h.show('vu', 'classic');
  assert.equal(h.frames.size, 0);
  assert.ok(h.footer.children.some(bar => bar.height > 0));
  h.reduced(false);
  h.step(500);
  for (const mode of ['station', 'volume', 'datetime', 'controls', 'off']) {
    h.show(mode);
    assert.equal(h.frames.size, 0);
    assert.equal(h.footer.children.length, 0);
    assert.equal(!!h.footer.markup, mode !== 'off');
    h.show('spectrum');
    h.step(1000);
  }
});
