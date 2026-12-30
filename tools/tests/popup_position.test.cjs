const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const ui = fs.readFileSync(path.resolve(__dirname, '../../data/ui.js'), 'utf8');
const source = ui.match(/  function popupPosition\([\s\S]*?\n  }/)[0];
const position = vm.runInNewContext('(' + source + ')');
const viewport = { left: 8, right: 382, top: 87, bottom: 765 };
const button = top => ({ top, bottom: top + 42, left: 300, right: 342 });
const menu = (top, height = 146) => position(button(top), 210, height, viewport, 6);

test('station actions open down if they fit and up for the last visible row', () => {
  assert.equal(menu(100).top, 148);
  assert.equal(menu(571).top + 146, viewport.bottom);
  assert.equal(menu(572).top + 146, 566);
  assert.equal(menu(675).top + 146, 669);
  assert.equal(menu(675).left, 132);
});

test('a short landscape viewport leaves the trigger accessible beside the menu', () => {
  const limits = { ...viewport, bottom: 245 };
  const rect = position(button(140), 210, 146, limits, 6);
  assert.equal(rect.left + 210, button(140).left - 6);
  assert.ok(rect.top >= limits.top && rect.top + 146 <= limits.bottom);
  assert.equal(position(button(140), 210, 220, limits, 6).maxHeight, 158);
});

test('the menu scrolls on the roomier side only when it cannot fit beside the trigger', () => {
  const limits = { left: 20, right: 284, top: 95, bottom: 324 };
  const place = top => position({ ...button(top), left: 152, right: 194 }, 210, 180, limits, 6);
  assert.equal(place(200).left, 20);
  assert.equal(place(200).top, 95);
  assert.equal(place(200).maxHeight, 99);
  assert.equal(place(140).top, 188);
  assert.equal(place(140).maxHeight, 136);
});

test('the header volume control stays within an offset visual viewport', () => {
  const b = { left: 52, right: 352, top: 10, bottom: 506 };
  const pos = position({ left: 320, right: 368, top: 16, bottom: 64 }, 300, 112, b, 12);
  assert.equal(pos.left, b.left);
  assert.equal(pos.top, 76);
});
