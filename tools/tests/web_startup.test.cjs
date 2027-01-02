const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const { join } = require('node:path');
const test = require('node:test');
const vm = require('node:vm');

const page = readFileSync(join(__dirname, '../../data/index.html'), 'utf8');
const [, template, loader] = page.match(/<template id="startupFiles">([^]*?)<\/template>\s*<script>([^]*?)<\/script>/);
const sources = [...template.matchAll(/<script src="([^"]+)"/g)].map(m => m[1].replace('&amp;', '&'));

function startup() {
  const pending = [], seen = [];
  const progress = { hidden: false }, link = { hidden: true };
  const state = { started: 0, inert: true, removed: false, pending, seen, link, progress };
  const status = {
    querySelector: tag => tag === 'progress' ? progress : link,
    remove() { state.removed = true; }
  };
  const content = { querySelectorAll: () => sources.map(url => ({ getAttribute: () => url })) };
  const document = {
    getElementById: name => name === 'startupFiles' ? { content } : status,
    querySelector: () => ({ removeAttribute(name) { if (name === 'inert') state.inert = false; } }),
    createElement: () => ({}),
    head: { appendChild(script) {
      assert.equal(script.async, false);
      seen.push(script.src);
      pending.push(script);
      assert.ok(pending.length <= 3);
    } }
  };
  vm.runInNewContext(loader, { document, window: { SRUI: { start() { state.started++; } } } });
  return state;
}

test('player startup bounds concurrent files and starts once after all ordered scripts', () => {
  const s = startup();
  assert.equal(s.pending.length, 3);
  while (s.pending.length) {
    assert.equal(s.started, 0);
    assert.equal(s.inert, true);
    s.pending.shift().onload();
  }
  assert.deepEqual(s.seen, sources);
  assert.deepEqual(sources.map(src => src.split('?')[0]), ['theme.js', 'i18n-catalog.js', 'i18n.js',
    'ir-profiles.js', 'ir-editor.js', 'station-playlist.js', 'led-settings.js', 'ui.js', 'app.js']);
  assert.equal(s.started, 1);
  assert.equal(s.inert, false);
  assert.equal(s.removed, true);
});

test('a failed download leaves a retry link and prevents partial player startup', () => {
  const s = startup();
  s.pending.shift().onerror();
  while (s.pending.length) s.pending.shift().onload();
  assert.equal(s.seen.length, 3);
  assert.equal(s.started, 0);
  assert.equal(s.link.hidden, false);
  assert.equal(s.progress.hidden, true);
  assert.equal(s.inert, true);
});
