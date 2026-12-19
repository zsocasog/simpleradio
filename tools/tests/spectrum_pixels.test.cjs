const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');
const vm = require('node:vm');

const root = path.resolve(__dirname, '../..');
const source = fs.readFileSync(path.join(root, 'src/display/display.cpp'), 'utf8');
const graphics = fs.readFileSync(path.join(root,
  '.pio/libdeps/esp32-s3-devkitc1-n16r8/LovyanGFX/src/lgfx/v1/LGFXBase.cpp'), 'utf8');
function body(text, marker) {
  const at = text.indexOf(marker); assert.ok(at >= 0, marker);
  const start = text.indexOf('{', at); let depth = 0;
  for (let i = start; i < text.length; ++i) {
    if (text[i] === '{') ++depth;
    if (text[i] === '}' && --depth === 0) return text.slice(start, i + 1);
  }
  throw new Error(marker);
}
function translate(code) {
  return code.replace(/\b(?:constexpr|const) (?:int32_t|uint16_t|uint8_t|int|bool) /g, 'const ')
    .replace('VU_BAR_GAP / 2', 'Math.floor(VU_BAR_GAP / 2)')
    .replace(/\b(?:int32_t|uint16_t|uint8_t|int) /g, 'let ')
    .replace(/(?:min|max)<(?:int32_t|int)>/g, match => match.startsWith('min') ? 'min' : 'max');
}
// Exercise the installed drawing library's actual round-rectangle algorithm,
// not an idealized circle. This also covers its very short rounded bars.
const round = new Function('x', 'y', 'w', 'h', 'r', translate(body(graphics, 'void LGFXBase::fillRoundRect('))
  .replace('if (_adjust_abs(x, w)||_adjust_abs(y, h)) return;',
    'if (!w || !h) return; if(w<0){x+=w+1;w=-w;} if(h<0){y+=h+1;h=-h;}')
  .replace(/\b(startWrite|endWrite|writeFillRect|writeFastHLine)\(/g, 'this.$1('));
const swap = value => ((value & 255) << 8) | (value >>> 8);
class Canvas {
  constructor(parent = null) { this.parent = parent; this.events = []; this.record = false; }
  setBuffer(buffer, width, height) { this.pixels = buffer; this.width = width; this.height = height; }
  startWrite() {}
  endWrite() {}
  pixel(x, y, color) {
    assert.ok(Number.isFinite(x) && Number.isFinite(y));
    if (x < 0 || y < 0 || x >= this.width || y >= this.height) return;
    this.pixels[y * this.width + x] = this.parent ? swap(color) : color;
    if (this.record) this.events.push([x, y, color]);
  }
  drawFastHLine(x, y, w, color) { for (let i = 0; i < w; ++i) this.pixel(x + i, y, color); }
  fillScreen(color) { this.fillRect(0, 0, this.width, this.height, color); }
  writeFastHLine(x, y, w) { this.drawFastHLine(x, y, w, this.color); }
  fillRect(x, y, w, h, color) { this.color = color; this.writeFillRect(x, y, w, h); }
  writeFillRect(x, y, w, h) {
    if (w < 0) { x += w + 1; w = -w; } if (h < 0) { y += h + 1; h = -h; }
    for (let row = 0; row < h; ++row) this.drawFastHLine(x, y + row, w, this.color);
  }
  fillRoundRect(x, y, w, h, r, color) { this.color = color; round.call(this, x, y, w, h, r); }
  setAddrWindow(x, y, w, h) { this.window = { x, y, w, h }; }
  writePixels(pixels, count, native) {
    const { x, y, w, h } = this.window; assert.equal(count, w * h);
    for (let i = 0; i < count; ++i) this.pixel(x + i % w, y + Math.floor(i / w), native ? pixels[i] : swap(pixels[i]));
  }
}
function renderer(width = 480, height = 320, accent = 0xfd20, bg = 0x0821) {
  const sy = value => Math.floor((value * height + 160) / 320);
  const sx = value => Math.floor((value * width + 240) / 480);
  const barWidth = Math.min(sx(9), sy(9)), maxH = width === 480 ? 32 : 24;
  const lcd = new Canvas(); lcd.setBuffer(new Uint16Array(width * height), width, height);
  const context = vm.createContext({ lcd, Sprite: Canvas, Uint16Array, SCREEN_W: width, SCREEN_H: height,
    VU_BAR_W: barWidth, VU_BAR_GAP: Math.min(sx(7), sy(7)), VU_BAR_COUNT: 24,
    VU_MAX_H: width === 480 ? 65 : 48, VU_SYMMETRIC_MAX_H: maxH, cBg: bg, cPanel: 0x1082, cPanelAlt: 0x2104, cLine: 0x39e7,
    min: Math.min, max: Math.max, sy, constrain: (v, lo, hi) => Math.min(hi, Math.max(lo, v)),
    blend565: (a, b, alpha) => Math.round((a * alpha + b * (255 - alpha)) / 255),
    vuBarColor: () => accent });
  const definitions = [
    ['playerSurfaceColorAtY', 'y'], ['drawPlayerSurfaceRegion', 'x,y,w,h'],
    ['vuBarXInLayout', 'layout,index'], ['drawVuBarInLayout', 'layout,index,height'],
    ['drawVuBaselineInLayout', 'layout,x,w'], ['drawMeterBarBuffered', 'layout,index,height,oldHeight'],
  ].map(([name, args]) => {
    const marker = new RegExp(`static (?:void|uint16_t|int) ${name}\\(`).exec(source)[0];
    let code = body(source, marker)
      .replace(/uint16_t pixels\[([^;]+)\];/, 'const pixels = new Uint16Array($1);')
      .replace('lgfx::LGFX_Sprite bar(&lcd);', 'const bar = new Sprite(lcd);');
    return `function ${name}(${args}) ${translate(code)}`;
  }).join('\n');
  vm.runInContext(definitions, context);
  const layout = { symmetric: true, classic: false, barWidth, barGap: Math.min(sx(7), sy(7)),
    maxH, meterX: 30, axisY: height - sy(40) };
  function full(value, index = 0) {
    context.drawPlayerSurfaceRegion(0, 0, width, height);
    if (!layout.classic) context.drawVuBaselineInLayout(layout, context.vuBarXInLayout(layout, index), barWidth);
    context.drawVuBarInLayout(layout, index, value);
  }
  return { context, lcd, layout, full };
}

test('each buffered transition equals a fresh LCD drawing at every spectrum height', () => {
  for (const [width, height] of [[480, 320], [320, 240]]) {
    const { context: p, lcd, layout, full } = renderer(width, height);
    for (let old = 0; old <= layout.maxH; ++old) {
      full(old); const before = lcd.pixels.slice();
      for (let next = 0; next <= layout.maxH; ++next) {
        full(next); const expected = lcd.pixels.slice(); lcd.pixels.set(before);
        p.drawMeterBarBuffered(layout, 0, next, old);
        assert.deepEqual(lcd.pixels, expected, `${width}x${height}: ${old}->${next}`);
      }
    }
  }
});

test('a one-pixel shrink no longer blanks retained cap pixels before restoring them', () => {
  const { context: p, lcd, layout, full } = renderer();
  full(20); const before = lcd.pixels.slice(); full(19); const after = lcd.pixels.slice();
  const retained = new Set();
  for (let i = 0; i < before.length; ++i) if (before[i] === 0xfd20 && after[i] === 0xfd20) retained.add(i);
  const flashes = () => lcd.events.filter(([x, y, color]) => retained.has(y * lcd.width + x) && color !== 0xfd20).length;
  lcd.pixels.set(before); lcd.events = []; lcd.record = true;
  // Reproduce the former erase/redraw path as the negative control.
  p.drawPlayerSurfaceRegion(layout.meterX - 1, layout.axisY - 21, layout.barWidth + 2, 4);
  p.drawPlayerSurfaceRegion(layout.meterX - 1, layout.axisY + 18, layout.barWidth + 2, 4);
  p.drawVuBaselineInLayout(layout, layout.meterX, layout.barWidth);
  p.drawVuBarInLayout(layout, 0, 19);
  assert.ok(flashes() > 0, 'fixture must reproduce the direct erase/redraw defect');
  lcd.pixels.set(before); lcd.events = [];
  p.drawMeterBarBuffered(layout, 0, 19, 20);
  assert.equal(flashes(), 0);
  assert.deepEqual(lcd.pixels, after);
});

test('buffered output preserves theme color order and the existing gradient in both theme polarities', () => {
  for (const color of [0xf800, 0x07e0, 0x001f, 0xfd20]) for (const bg of [0x0000, 0xffff]) {
    const { context: p, lcd, layout, full } = renderer(480, 320, color, bg);
    full(0); p.drawMeterBarBuffered(layout, 0, 20, 0);
    assert.equal(lcd.pixels[layout.axisY * lcd.width + layout.meterX + 4], color);
    const actual = lcd.pixels.slice(); full(20); assert.deepEqual(lcd.pixels, actual);
  }
});

test('all VU styles preserve the full draw at both edges, the stereo centre and the baseline', () => {
  for (const [width, height] of [[480,320],[320,240]]) {
    for (const style of ['classic','symmetric','bars']) {
      const { context: p, lcd, layout, full } = renderer(width, height);
      layout.classic = style === 'classic';
      layout.symmetric = style === 'symmetric';
      layout.centerX = width / 2;
      layout.meterX = Math.floor((width - 24 * p.VU_BAR_W - 23 * p.VU_BAR_GAP) / 2);
      if (style === 'bars') { layout.maxH = p.VU_MAX_H; layout.axisY = height - p.sy(8) - 1; }
      for (const index of [0,11,12,23]) {
        full(0, index);
        let previous=0;
        for (const next of [1,2,7,layout.maxH,layout.maxH-1,12,4,1,0]) {
          p.drawMeterBarBuffered(layout, index, next, previous);
          if (previous===0 && next===1) assert.ok(lcd.window.h<=9);
          previous=next;
          const actual=lcd.pixels.slice(); full(next,index);
          const at=actual.findIndex((v,i)=>v!==lcd.pixels[i]);
          assert.equal(at,-1,[width,style,index,next,at%width,Math.floor(at/width),actual[at],lcd.pixels[at]].join('/'));
        }
      }
    }
  }
});

test('ordinary VU and other panels still buffer only the columns that change', () => {
  const draw = body(source, 'static void drawVuMeter(');
  assert.match(draw, /if \(renderedVuBars\[i\] == vuBars\[i\]\) continue;\s*drawMeterBarBuffered/);
  assert.doesNotMatch(draw, /restoreShrinkingVuBar/);
  const buffered = body(source, 'static void drawMeterBarBuffered(');
  assert.doesNotMatch(buffered, /createSprite|malloc|heap_caps|pushImageDMA|writePixelsDMA|restoreVuRect/);
  assert.match(buffered, /writePixels\(pixels, VU_BAR_W \* bufferH, false\)/);
});

// Use the real MSP4031 grid and execute the scanline renderer against a
// deferred DMA reader. The reference paints the whole grid with the original
// LovyanGFX rounded rectangles, without clipping those shapes to a scanline.
function spectrumPanel(bg = 0, correct = c => c) {
  const { context: p, lcd, layout } = renderer(480, 320, 0xfd20, bg);
  const { context: original } = renderer(480, 320, 0xfd20, bg);
  Object.assign(layout, { meterX: 51, meterW: 377, axisY: 278, barCount: 24, clearY: 242, clearH: 78 });
  Object.assign(p, { abs: Math.abs, correct, vuBars: new Uint8Array(24) });
  const code = body(source, 'static void drawSpectrumFrame(')
    .replace('alignas(4) lgfx::swap565_t pixels[2][SCREEN_W + 2];',
      'const pixels = [new Uint16Array(SCREEN_W+2), new Uint16Array(SCREEN_W+2)];')
    .replace('lgfx::LGFX_Sprite rows[2];', 'const rows = [new Sprite(lcd), new Sprite(lcd)];')
    .replace('auto& row', 'const row')
    .replaceAll('Msp4031Color::correct', 'correct');
  vm.runInContext('function frame(layout, full) ' + translate(code), p);
  let pending, next, windows, writing;
  lcd.startWrite = () => { writing = true; windows = 0; };
  lcd.setSpectrumWindow = (y, h) => {
    assert.ok(writing && !pending);
    lcd.setAddrWindow(0, y, lcd.width, h);
    next = y;
    ++windows;
  };
  lcd.writePreparedDMA = (pixels, count) => {
    assert.ok(writing && !pending);
    assert.equal(count, lcd.width);
    pending = { pixels, snapshot: pixels.slice() };
  };
  lcd.waitDMA = () => {
    if (!pending) return;
    assert.deepEqual(pending.pixels, pending.snapshot, 'row overwritten before DMA completed');
    for (let x = 0; x < lcd.width; ++x) lcd.pixel(x, next, swap(pending.pixels[x]));
    ++next;
    pending = null;
  };
  lcd.endWrite = () => {
    assert.equal(windows, 1);
    assert.ok(!pending);
    assert.equal(next, lcd.window.y + lcd.window.h);
    writing = false;
  };
  function reference() {
    original.drawPlayerSurfaceRegion(0, 0, lcd.width, lcd.height);
    original.drawVuBaselineInLayout(layout, layout.meterX, layout.meterW);
    for (let i = 0; i < layout.barCount; ++i) original.drawVuBarInLayout(layout, i, p.vuBars[i]);
    return original.lcd.pixels.map(correct);
  }
  return { p, lcd, layout, reference };
}

test('a stripe survives column updates in the gaps, then disappears in one MSP4031 frame', () => {
  const { p, lcd, layout, reference } = spectrumPanel();
  p.vuBars.fill(21);
  lcd.pixels.set(reference());
  const row = (layout.axisY - 18) * lcd.width;
  lcd.pixels.fill(0xfd20, row, row + lcd.width);
  p.vuBars.fill(4);
  for (let i = 0; i < layout.barCount; ++i) {
    p.drawMeterBarBuffered(layout, i, 4, 21);
    const x = p.vuBarXInLayout(layout, i);
    assert.notEqual(lcd.pixels[row + x], 0xfd20);
    assert.equal(lcd.pixels[row + x + layout.barWidth], 0xfd20);
  }
  // Only one band moves. All the other bands and gaps must also be correct.
  p.vuBars[10] = 5;
  p.frame(layout, false);
  assert.deepEqual(lcd.window, { x: 0, y: 246, w: 480, h: 65 });
  assert.deepEqual(lcd.pixels, reference());
});

test('MSP4031 scanlines preserve every bar height, the axis and gradient, with one color correction', () => {
  // This mapping is intentionally non-idempotent so a second pass is visible.
  for (const bg of [0, 0xffff]) {
    const { p, lcd, layout, reference } = spectrumPanel(bg, c => c ^ 0x3926);
    lcd.pixels.set(reference());
    lcd.pixels.fill(0xaaaa, layout.clearY * lcd.width);
    for (let frame = 0; frame <= layout.maxH; ++frame) {
      for (let i = 0; i < layout.barCount; ++i) p.vuBars[i] = (frame + 7 * i) % (layout.maxH + 1);
      p.frame(layout, frame === 0);
      if (!frame) assert.deepEqual(lcd.window, { x: 0, y: layout.clearY, w: 480, h: layout.clearH });
      const expected = reference();
      const at = lcd.pixels.findIndex((v, i) => v !== expected[i]);
      assert.equal(at, -1, [bg, frame, at % 480, Math.floor(at / 480)].join('/'));
    }
  }
});

test('only ST7796 spectrum uses a fresh window with no intermediate erase or timed sweep', () => {
  const draw = body(source, 'static void drawVuMeter(');
  assert.match(draw, /#if DISPLAY_DRIVER == DISPLAY_ST7796\s+if \(spectrum\) \{\s*if \(!forceFull && std::equal[^;]+return;\s*drawSpectrumFrame\(layout, forceFull\);\s*std::copy_n[^]*?rememberVuLayout\(layout\);[^]*?return;\s*\}\s*#endif/);
  assert.match(source, /panel\.invalidateWindow\(\);\s*setAddrWindow\(0, top, width\(\), height\)/);
  assert.doesNotMatch(body(source, 'static void drawSpectrumFrame('), /malloc|createSprite|lcd\.fill|millis\(|clearRenderedVuArea/);
});
