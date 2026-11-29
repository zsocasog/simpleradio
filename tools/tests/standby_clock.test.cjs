const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');
const vm = require('node:vm');
const source = fs.readFileSync(path.resolve(__dirname, '../../src/display/display.cpp'), 'utf8');

function body(signature) {
  const at = source.indexOf(signature);
  assert.ok(at >= 0, signature);
  const start = source.indexOf('{', at);
  let depth = 0;
  for (let i = start; i < source.length; i++) {
    if (source[i] === '{') depth++;
    if (source[i] === '}' && --depth === 0) return source.slice(start, i + 1);
  }
  throw new Error(signature);
}

// Execute the production update dispatcher, retaining its actual cache and
// timing decisions. Only hardware/time acquisition and C++ type syntax differ.
function clock(style) {
  const calls = [];
  let sample = null;
  const draw = name => (...args) => calls.push([name, ...args]);
  const context = vm.createContext({
    configRef: { displayClockStyleId: style }, DisplayClockStyle: { Analog: 'analog' },
    getLocalTime(out) { if (!sample) return false; Object.assign(out, sample); return true; },
    drawAnalogClock: draw('analog-full'), drawDigitalClock: draw('digital-full'),
    drawAnalogClockHandsOnly: draw('hands'), drawAnalogClockCaption: draw('caption'),
    drawDigitalClockDate: draw('date'), drawDigitalClockTime: draw('time'), drawDigitalClockSecondBar: draw('wave'),
    resetAnalogClockHandCache() {},
  });
  const dispatcher = body('void Display::renderIdleClock(bool force)')
    .replace('AppConfig& config = AppConfig::instance();', 'const config = configRef;')
    .replace('struct tm timeinfo;', 'const timeinfo = {};')
    .replace('getLocalTime(&timeinfo, 5)', 'getLocalTime(timeinfo, 5)')
    .replace(/DisplayClockStyle::/g, 'DisplayClockStyle.')
    .replace(/(stamp|lastClockStamp) \/ 60/g, 'Math.trunc($1 / 60)')
    .replace(/const int /g, 'const ')
    .replace(/\b(?:String|bool|int) /g, 'let ');
  vm.runInContext(`let lastClockStamp=-1, lastClockDayStamp=-1;
    let lastClockHadTime=false, lastClockStyle=''; function render(force) ${dispatcher}`, context);
  return { calls, context,
    tick(next, force = false) { sample = next; vm.runInContext(`render(${force})`, context); },
    clear() { calls.length = 0; },
  };
}

function time(hour, minute, second, day = 301, year = 126) {
  return { tm_hour: hour, tm_min: minute, tm_sec: second, tm_yday: day, tm_year: year };
}
const names = clock => clock.calls.map(call => call[0]);

test('repeated ticks within one second do no drawing, then only moving elements update', () => {
  for (const style of ['analog', 'digital']) {
    const h = clock(style);
    h.tick(time(21, 18, 37));
    assert.deepEqual(names(h), [`${style}-full`]);
    h.clear(); h.tick(time(21, 18, 37)); assert.deepEqual(names(h), []);
    h.tick(time(21, 18, 38));
    assert.deepEqual(names(h), style === 'analog' ? ['hands'] : ['wave']);
    h.clear(); h.tick(time(21, 19, 0));
    assert.deepEqual(names(h), style === 'analog' ? ['hands'] : ['time', 'wave']);
    if (style === 'digital') assert.equal(h.calls[0][3], 21 * 60 + 18);
  }
});

test('midnight and calendar corrections refresh the date even at identical HH:MM:SS', () => {
  for (const style of ['analog', 'digital']) {
    const h = clock(style);
    h.tick(time(23, 59, 59)); h.clear(); h.tick(time(0, 0, 0, 302));
    assert.deepEqual(names(h), style === 'analog' ? ['hands', 'caption'] : ['date', 'time', 'wave']);
    h.clear(); h.tick(time(0, 0, 0, 302, 127));
    assert.deepEqual(names(h), style === 'analog' ? ['hands', 'caption'] : ['date', 'wave']);
  }
});

test('NTP acquisition/loss redraws placeholders, including the same-second coincidence', () => {
  for (const style of ['analog', 'digital']) {
    const h = clock(style);
    h.tick(null); h.clear(); h.tick(time(0, 0, 7, 0));
    assert.deepEqual(names(h), [`${style}-full`]);
    h.clear(); h.tick(null);
    assert.deepEqual(names(h), [`${style}-full`]);
  }
});

test('theme changes can force a fresh clock without changing the time', () => {
  const h = clock('digital');
  h.tick(time(21, 18, 37)); h.clear(); h.tick(time(21, 18, 37), true);
  assert.deepEqual(names(h), ['digital-full']);
});

test('every minute of a day replaces only the changed digit cells at both LCD sizes', () => {
  const fonts = fs.readFileSync(path.resolve(__dirname, '../../src/display/lcd_clock_font_data.h'), 'utf8');
  const routine = body('static void drawDigitalClockTime(')
    .replace('const LcdFont& font = COMPACT_LCD ? kClockFontTimeCompact : kClockFontTime;', 'const font = metrics;')
    .replace(/const (String|int) /g, 'const ').replace(/\b(int x|unsigned i) =/g, (_, s) => 'let ' + s.split(' ')[1] + ' =')
    .replace(/GlyphInfo (zero|glyph);/g, 'const $1 = {};')
    .replaceAll('.length()', '.length').replace(/(zero.height|glyph.height|SCREEN_W|uiTextWidth\(digits, font\)) \/ 2/g, 'Math.floor($1 / 2)')
    .replace('const PlayerLayout::Rect cell{x, cellTop, glyph.xAdvance, cellBottom - cellTop};',
             'const cell = {x, top:cellTop, width:glyph.xAdvance, height:cellBottom - cellTop};').replace('&cell', 'cell');
  const format = m => [Math.floor(m / 60), m % 60].map(n => String(n).padStart(2, '0')).join(':');
  for (const [width, height, font] of [[480, 320, 'Time'], [320, 240, 'TimeCompact']]) {
    const table = fonts.split('kClockFont' + font + 'Glyphs[] PROGMEM = {')[1].split('};')[0];
    const metrics = new Map([...table.matchAll(/\{(\d+), \d+, (\d+), (\d+), (-?\d+), (-?\d+), (\d+)\}/g)]
      .map(m => [String.fromCharCode(+m[1]), { width:+m[2], height:+m[3], xOffset:+m[4], yOffset:+m[5], xAdvance:+m[6] }]));
    const cells = [];
    const context = vm.createContext({
      SCREEN_W:width, metrics, min:Math.min, max:Math.max, cAccent:1, cText:2, middle_left:0, digitalClockText:format,
      sy:n => Math.round(n * height / 320), findGlyph:(font, ch, out) => Object.assign(out, font.get(ch)),
      uiTextWidth:(text, font) => [...text].reduce((w, ch) => w + font.get(ch).xAdvance, 0),
      drawClockText(ch, x, center, font, color, datum, from, to, cell) {
        const g = font.get(ch);
        const top = center - Math.floor(g.height / 2);
        assert.ok(x + g.xOffset >= cell.x && x + g.xOffset + g.width <= cell.x + cell.width);
        assert.ok(top >= cell.top && top + g.height <= cell.top + cell.height, 'opaque cell must contain all glyph rows');
        cells.push({ch, x, color, originY:top-g.yOffset});
      },
    });
    vm.runInContext('function paint(timeinfo, haveTime, previousMinute) ' + routine, context);
    const initial = [...format(0)];
    context.paint(time(0, 0, 0), true, -1);
    assert.deepEqual(cells.map(c => c.ch), initial);
    const slots = cells.slice();
    for (let tick = 1; tick <= 1440; tick++) {
      const now = tick % 1440;
      cells.length = 0;
      context.paint(time(Math.floor(now / 60), now % 60, 0), true, tick - 1);
      const expected = [...format(now)].flatMap((ch, i) => ch === format(tick - 1)[i] ? [] : [{...slots[i], ch}]);
      assert.deepEqual(cells, expected);
    }
  }
});

test('seconds use the shared volume bars, progress monotonically and reset without repainting the page', () => {
  const cleared = [], drawn = [];
  const shape = source.match(/kVuShape\[VU_BAR_COUNT\] = \{([^]*?)\};/)[1];
  const context = vm.createContext({
    SCREEN_W: 480, VU_BAR_COUNT: 24, VU_BAR_W: 9, VU_BAR_GAP: 7, VU_MIN_H: 2,
    VOLUME_METER_MAX_H: 25, VOLUME_METER_AXIS_Y: 186,
    clockWaveLastFilled: -1, cLine: 10, cBg: 0, cAccent: 65504, kVuSeed: Array(24).fill(0),
    sx: Math.round, sy: Math.round, ss: Math.round,
    constrain: (value, lo, hi) => Math.max(lo, Math.min(hi, value)), max: Math.max, min: Math.min,
    blend565: () => 1,
    lcd: { startWrite() {}, endWrite() {}, fillRect(...args) { cleared.push(args); },
      fillRoundRect(...args) { drawn.push(args); } },
  });
  function translate(text) {
    return text.replace(/(?:max|min)<[^>]+>/g, match => match.slice(0, match.indexOf('<')))
      .replace(/static_cast<(?:int|u?int\d+_t)>\(/g, 'Math.trunc(')
      .replace(/\b(\d+)U\b/g, '$1')
      .replace(/\b(const )?(?:int|u?int\d+_t) (\w+) = ([^;]+);/g,
        (_, constant, name, value) => `${constant || 'let '}${name} = Math.trunc(${value});`)
      .replace(/\bconst (?:int|bool|u?int\d+_t) /g, 'const ')
      .replace(/\b(?:int|u?int\d+_t) /g, 'let ')
      .replace('VuLayout layout;', 'let layout = { barWidth: VU_BAR_W, barGap: VU_BAR_GAP };')
      .replace('VuLayout layout =', 'const layout =')
      .replace('(SCREEN_W - meterW) / 2', 'Math.trunc((SCREEN_W - meterW) / 2)')
      .replace(/->/g, '.')
      .replace(/\bnullptr\b/g, 'null');
  }
  const functions = [
    ['volumeMeterLayout', '', 'static VuLayout volumeMeterLayout('],
    ['volumeMeterGhostHeight', 'index,maxH', 'static uint8_t volumeMeterGhostHeight('],
    ['volumeMeterTargetHeight', 'index,maxH,now,animate', 'static uint8_t volumeMeterTargetHeight('],
    ['drawVolumeMeterBar', 'sprite,layout,index,originX,height,color', 'static void drawVolumeMeterBar('],
    ['vuBarXInLayout', 'layout,index', 'static int vuBarXInLayout('],
    ['wave', 'timeinfo,haveTime', 'static void drawDigitalClockSecondBar('],
  ].map(([name,args,signature]) => `function ${name}(${args}) ${translate(body(signature))}`).join('\n');
  vm.runInContext(`const kVuShape=[${shape}]; ${functions}`, context, { filename: 'shared-meter.js' });
  const heights = Array(24).fill(0);
  const measure = () => {
    for (const [x] of cleared) heights[(x - 51) / 16] = 0;
    for (const [x, , , height, , color] of drawn) if (color === 65504) heights[(x - 51) / 16] = height;
    return heights.reduce((sum, height) => sum + height, 0);
  };
  const tick = (sec, valid = true) => vm.runInContext(`wave({tm_sec:${sec}}, ${valid})`, context);
  tick(0); assert.equal(drawn.length, 24);
  assert.ok(drawn.every(rect => rect[5] === 1));
  let previous = measure();
  for (let second = 1; second < 60; second++) {
    cleared.length = 0; drawn.length = 0; tick(second);
    assert.ok(cleared.length <= 2);
    assert.ok(drawn.every(rect => rect[2] === 9));
    const next = measure(); assert.ok(next >= previous); previous = next;
  }
  assert.ok(heights.every(height => height > 0));
  cleared.length = 0; drawn.length = 0; tick(0);
  assert.equal(cleared.length, 24);
  assert.ok(drawn.every(rect => rect[5] === 1));
  assert.equal(measure(), 0);
  cleared.length = 0; drawn.length = 0; tick(37, false); assert.equal(cleared.length, 0);
  tick(37); assert.ok(cleared.length > 0);
  cleared.length = 0; drawn.length = 0; tick(37); assert.equal(cleared.length, 0);
});
