const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const test = require('node:test');
const root = path.resolve(__dirname, '../..');
const read = file => fs.readFileSync(path.join(root, file), 'utf8');

test('both browser tabs use the six-bar front-panel wave in a standalone square favicon', () => {
  const icon = read('data/favicon.svg');
  const symbol = read('data/icons.svg').match(/<symbol id="radio-wave"[^>]*>([\s\S]+?)<\/symbol>/)[1];
  const bars = svg => svg.match(/<rect [^>]*\/>/g);
  assert.equal(bars(icon).length, 6);
  assert.deepEqual(bars(icon), bars(symbol));
  assert.match(icon, /viewBox="\.5 -1 12 12"/);
  assert.match(icon, /fill="currentColor"/);
  assert.doesNotMatch(icon, /<use|<mask|<image/);
  for (const file of ['data/index.html', 'data/wifi.html'])
    assert.match(read(file), /<link rel="icon"[^>]*href="favicon\.svg\?/);
});

test('favicon preserves legible accent colors and adapts extreme custom colors to the tab', () => {
  const theme = vm.createContext({});
  vm.runInContext(read('data/theme.js'), theme);
  assert.equal(theme.iconColorForTab('#bd855e', true), '#bd855e');
  assert.equal(theme.iconColorForTab('#ffffff', true), '#ffffff');
  assert.equal(theme.iconColorForTab('#000000', false), '#000000');
  assert.notEqual(theme.iconColorForTab('#ffffff', false), '#ffffff');
  assert.notEqual(theme.iconColorForTab('#000000', true), '#000000');
  assert.equal(theme.normalizeThemeAccent('ruby'), 'red');
});

test('a slow favicon load uses the latest preview color and reuses the original SVG on subsequent changes', async () => {
  const link = { href: '/favicon.svg?v=test' }, mark = {}, properties = {};
  const requests = [];
  let complete;
  const theme = vm.createContext({
    document: { querySelector: selector => selector === 'link[rel="icon"]' ? link : mark },
    fetch: url => { requests.push(url); return new Promise(resolve => { complete = resolve; }); },
    DOMParser: class {
      parseFromString() { return { documentElement: { localName: 'svg', style: {
        setProperty(key, value) { properties[key] = value; }
      } } }; }
    },
    XMLSerializer: class { serializeToString() { return JSON.stringify(properties); } }
  });
  vm.runInContext(read('data/theme.js'), theme);
  await theme.setThemeIconColor('invalid');
  assert.equal(requests.length, 0);
  const first = theme.setThemeIconColor('#84b2ff'), latest = theme.setThemeIconColor('#bc85ee');
  complete({ ok: true, text: async () => read('data/favicon.svg') });
  await Promise.all([first, latest]);
  assert.equal(properties['--icon-dark'], '#bc85ee');
  assert.equal(mark.src, link.href);
  await theme.setThemeIconColor('#70e1eb');
  assert.equal(properties['--icon-dark'], '#70e1eb');
  assert.equal(mark.src, link.href);
  assert.deepEqual(requests, ['/favicon.svg?v=test']);
});

function language(lang) {
  const context = { window: {}, document: { readyState: 'loading', addEventListener() {} } };
  vm.createContext(context);
  vm.runInContext(read('data/i18n-catalog.js'), context);
  vm.runInContext(read(`data/i18n/${lang}.js`), context);
  return context;
}

test('Hungarian, English and the translation template cover the same complete UI', () => {
  const bundles = ['hu', 'en', 'template'].map(language);
  const keys = Object.keys(bundles[0].window.SR_I18N.dict).sort();
  for (const bundle of bundles.slice(1)) assert.deepEqual(Object.keys(bundle.window.SR_I18N.dict).sort(), keys);
  for (const key of Object.values(bundles[0].window.SR_TEXT_KEYS)) assert.ok(keys.includes(key), key);
  const placeholders = s => [...s.matchAll(/\{(\w+)\}/g)].map(m => m[1]).sort();
  for (const key of keys) {
    const expected = placeholders(bundles[0].window.SR_I18N.dict[key]);
    for (const bundle of bundles.slice(1)) assert.deepEqual(placeholders(bundle.window.SR_I18N.dict[key]), expected, key);
  }
  // Include keys passed through view-definition tables as well as direct calls.
  for (const match of read('data/ui.js').matchAll(/"(ui\.[\w]+)"/g)) assert.ok(keys.includes(match[1]), match[1]);
});

test('Hungarian uses localized ordinary controls and English retains its own terms', () => {
  const hu = language('hu').window, en = language('en').window;
  for (const [source, expected] of [['Reset','Alaphelyzet'],['Bass','Mély'],['Treble','Magas'],['Host','Kiszolgáló címe'],['Root topic','Alaptéma']]) {
    assert.equal(hu.srT(hu.SR_TEXT_KEYS[source]), expected);
    assert.notEqual(en.srT(en.SR_TEXT_KEYS[source]), expected);
  }
  assert.equal(hu.srT('player.play'), 'Lejátszás');
  assert.equal(en.srT('ui.preview'), 'Layout preview');
  assert.equal(hu.srT('ui.mappingCount', '', { count: 3, total: 21 }), 'Összes hozzárendelés (3/21)');
});

test('static translation preserves controls and never translates a user station or track', () => {
  const context = language('en');
  const textNode = (value, user = false) => ({ nodeValue: value, parentElement: { closest: () => user } });
  const nodes = [textNode('  Hang  '), textNode('Hang', true), textNode('Reset')];
  const input = { value: 'my station', attributes: { placeholder: 'Mentett állomás...' },
    hasAttribute(k) { return k in this.attributes; }, getAttribute(k) { return this.attributes[k]; },
    setAttribute(k, v) { this.attributes[k] = v; } };
  let cursor = -1;
  context.NodeFilter = { SHOW_TEXT: 4 };
  context.document.createTreeWalker = () => ({ nextNode() { return ++cursor < nodes.length; }, get currentNode() { return nodes[cursor]; } });
  context.document.documentElement = {};
  context.document.querySelectorAll = selector => selector === '[data-i18n]' ? [] : [input];
  context.window.srApplyI18n();
  assert.equal(nodes[0].nodeValue, '  Sound  ');
  assert.equal(nodes[1].nodeValue, 'Hang');
  assert.equal(nodes[2].nodeValue, 'Reset');
  assert.equal(input.value, 'my station');
  assert.equal(input.attributes.placeholder, 'Search saved stations');
});

function ui() {
  const context = { window: {}, document: { readyState: 'loading', addEventListener() {} },
    currentConfig: { mqttEnabled: true, mqttHost: 'saved.example', mqttPort: 1883,
      mqttUser: '', mqttPassword: '', mqttRootTopic: 'radio' }, configSaving: false,
    sliderGestures: new Map(), meterSensitivityEditing: false, setTimeout, Date,
    postConfig: async () => true, refreshSystemStatus: async () => {} };
  vm.createContext(context); vm.runInContext(read('data/ui.js'), context);
  context.document.getElementById = () => ({ textContent: '', classList: { remove() {}, add() {} } });
  const U = context.window.SRUI;
  U.ready = true; U.mqttFields = ['mqttEnabled','mqttHost','mqttPort','mqttUser','mqttPassword','mqttRootTopic'];
  return { context, U };
}
test('icon assets inherit the generated WebUI cache key without a copied version', () => {
  const context = { window: {}, document: { readyState: 'loading', addEventListener() {},
    currentScript: { getAttribute() { return 'ui.js?v=5.6.7&ui=abc123'; } } } };
  vm.createContext(context); vm.runInContext(read('data/ui.js'), context);
  assert.match(context.window.SRUI.icon('wifi'), /href="icons\.svg\?v=5\.6\.7&amp;ui=abc123#wifi"/);
});

test('unsaved slider changes are distinct from an actual network save', () => {
  const { context, U } = ui();
  const classes = new Set(), attributes = {};
  const node = { innerHTML: '', classList: { toggle(name, on) { if (on) classes.add(name); else classes.delete(name); } },
    setAttribute(name, value) { attributes[name] = value; } };
  context.document.querySelectorAll = () => [node];
  U.saveState('pending');
  assert.match(node.innerHTML, /Még nincs elmentve/);
  assert.doesNotMatch(node.innerHTML, /loader-2|Mentés…/);
  assert.equal(attributes['aria-busy'], 'false'); assert.equal(classes.has('is-saving'), false);
  U.saveState('busy');
  assert.match(node.innerHTML, /loader-2/);
  assert.equal(attributes['aria-busy'], 'true'); assert.equal(classes.has('is-saving'), true);
  U.saveState('success');
  assert.equal(classes.has('is-pending'), false); assert.equal(classes.has('is-saving'), false);
  assert.match(node.innerHTML, /Minden módosítás mentve/);
  assert.match(read('data/ui.css'), /\.config-save-status\.is-saving \.ui-icon \{ animation:/);
  assert.doesNotMatch(read('data/ui.css'), /\.config-save-status\.is-pending \.ui-icon \{ animation:/);
});

test('unrelated autosaves cannot persist uncommitted MQTT drafts', () => {
  const { U } = ui();
  U.connectionKind = 'mqtt'; U.draft = { mqttHost: 'unsaved.example' };
  const request = U.configData({ themeAccent: 'blue', mqttHost: 'unsaved.example', mqttEnabled: '0' });
  assert.equal(request.themeAccent, 'blue');
  assert.equal(request.mqttHost, 'saved.example');
  assert.equal(request.mqttEnabled, '1');
  assert.equal(request.mqttUser, ''); // Intentional anonymous login must stay anonymous.
  assert.equal(request.mqttPassword, '');
  assert.equal(U.protectsConfig('mqttHost'), true);
  assert.equal(U.protectsConfig('brightness'), false);
});
test('the MQTT editor sends its draft only on an explicit save', () => {
  const { U } = ui(); U.committing = 'mqtt';
  const request = U.configData({ mqttHost: 'new.example', mqttEnabled: '1' });
  assert.equal(request.mqttHost, 'new.example');
  U.committing = '';
  assert.equal(U.configData({ mqttHost: 'unsaved.example' }).mqttHost, 'saved.example');
});
test('failed connection saves retain the draft; a successful retry closes the editor', async () => {
  const { context, U } = ui(); let closed = 0, request;
  U.connectionKind = 'mqtt'; U.draft = { mqttHost: 'new.example' };
  U.connectionSave = { mqtt: { disabled: false } };
  U.connectionDialog = { close() { closed++; } };
  context.postConfig = async () => { request = U.configData({ mqttHost: U.draft.mqttHost }); return false; };
  await U.saveConnection('mqtt');
  assert.equal(closed, 0); assert.equal(U.draft.mqttHost, 'new.example');
  assert.equal(U.committing, ''); assert.equal(U.connectionSave.mqtt.disabled, false);
  context.postConfig = async () => { request = U.configData({ mqttHost: U.draft.mqttHost }); return true; };
  await U.saveConnection('mqtt');
  assert.equal(request.mqttHost, 'new.example'); assert.equal(closed, 1);
  assert.equal(U.connectionKind, ''); assert.equal(Object.keys(U.draft).length, 0);
});
test('file selection is deferred; only the explicit upload action starts an update', () => {
  const { context, U } = ui(); const uploads = [];
  U.file = { name: 'firmware.bin' };
  context.document.getElementById = () => ({ value: 'firmware' });
  context.uploadOtaFile = (...args) => uploads.push(args);
  assert.equal(uploads.length, 0); U.upload(); assert.equal(uploads.length, 1);
  assert.equal(uploads[0][0], 'firmware');
  U.otaBusy = true; U.upload(); assert.equal(uploads.length, 1);
});

test('manual status refresh retains focusability, coalesces clicks and reports success only after a valid response', async () => {
  const app = read('data/app.js');
  const attributes = new Map(), timers = new Map();
  const button = { textContent: 'Állapot frissítése', dataset: {}, classList: { toggle() {} },
    getAttribute: key => attributes.get(key), setAttribute: (key, value) => attributes.set(key, value) };
  let requests = 0, finishRequest;
  const context = vm.createContext({
    window: { SRRemoteProfiles: { ACTIONS: [] } }, console: { warn() {} },
    fetch: () => { requests++; return new Promise(resolve => { finishRequest = resolve; }); },
    setTimeout: fn => { timers.set(fn, fn); return fn; }, clearTimeout: id => timers.delete(id)
  });
  vm.runInContext(app.slice(0, app.lastIndexOf('\napplyLanguage();')), context);
  context.renderSystemStatus = context.setText = context.setStatusCard = () => {};
  const ok = { ok: true, json: async () => ({}) };
  const automatic = context.refreshSystemStatus();
  finishRequest(ok); await automatic;
  assert.equal(timers.size, 0);
  const manual = context.refreshSystemStatus(button);
  assert.equal(button.disabled, false);
  assert.equal(attributes.get('aria-busy'), 'true');
  await context.refreshSystemStatus(button);
  assert.equal(requests, 2);
  finishRequest(ok); await manual;
  assert.equal(button.textContent, 'Állapot frissítve');
  assert.equal(attributes.get('aria-busy'), 'false');
  const retry = context.refreshSystemStatus(button);
  assert.equal(timers.size, 0);
  finishRequest({ ok: false, status: 503 }); await retry;
  assert.equal(button.textContent, 'Sikertelen lekérés');
  assert.equal(timers.size, 1);
  for (const reset of timers.values()) reset();
  assert.equal(button.textContent, 'Állapot frissítése');
});

function volumeUi() {
  const { context, U } = ui();
  const nodes = { volume: { value: '35', setAttribute(k, v) { this[k] = v; } }, volValue: { value: '' } };
  context.document.getElementById = name => nodes[name];
  context.numberValue = (name, fallback) => Number(nodes[name]?.value ?? fallback);
  context.document.querySelector = () => ({ classList: { toggle() {} } });
  const stored = {};
  context.localStorage = { setItem(k, v) { stored[k] = v; } };
  U.muteButton = { setAttribute(k, v) { this[k] = v; } };
  U.volumePills = Array.from({ length: 24 }, () => ({ style: { setProperty() {} } }));
  U.restoreVolume = 15;
  return { context, U, nodes, stored };
}

test('mute restores the last audible volume and sends one ordinary control per click', () => {
  const { context, U, nodes } = volumeUi(); const sent = [];
  context.setVolume = value => { sent.push(value); nodes.volume.value = String(value); U.volume(value); };
  U.volume(35); U.toggleMute();
  assert.deepEqual(sent, [0]);
  assert.equal(U.muteButton['aria-pressed'], 'true');
  assert.match(U.muteButton.innerHTML, /#volume-off/);
  U.toggleMute();
  assert.deepEqual(sent, [0, 35]);
  assert.equal(U.muteButton['aria-pressed'], 'false');
});

test('status frames keep mute accessible and preserve a partially typed percentage', () => {
  const { context, U, nodes, stored } = volumeUi();
  context.setVolume = () => assert.fail('Rendering must never send a player command');
  U.volume(57); U.volume(0);
  assert.equal(nodes.volValue.value, '0');
  U.editingVolume = true;
  nodes.volValue.value = '7';
  U.volume(0);
  assert.equal(nodes.volValue.value, '7');
  assert.equal(nodes.volume['aria-valuetext'], 'Némítva');
  assert.equal(stored['simpleradio.lastAudibleVolume'], '57');
});

test('both play buttons respond on send, reconcile acknowledgements and recover from a dropped command', () => {
  const app = read('data/app.js'), buttons = {}, sent = [];
  for (const id of ['playButton', 'playButtonSmall', 'playState']) {
    const b = buttons[id] = { classList: { toggle(_, value) { b.active = value; } }, setAttribute() {},
      set innerHTML(_) { assert.fail('state changes must keep the mounted icons'); } };
  }
  let timeout, connected = true;
  const c = vm.createContext({ playing:false, pendingPlayback:null, currentStationId:3, window:{SRUI:{ready:true}},
    $:id=>buttons[id], t:key=>key, setText(){}, setTimeout:fn=>(timeout=fn,1), clearTimeout:()=>{timeout=null;},
    sendCommand:cmd=>{if(connected) sent.push(cmd.play); return connected;} });
  for (const name of ['clearPendingPlayback','togglePlay','updatePlayButtons','showDisconnectedState']) {
    vm.runInContext(app.match(new RegExp('function '+name+'\\([^]*?\\n\\}'))[0], c);
  }
  const actions = value => {
    for (const b of [buttons.playButton,buttons.playButtonSmall]) {
      assert.equal(b.active,value); assert.equal(b.title,value?'player.stop':'player.play');
    }
  };
  c.togglePlay(); actions(true);
  c.updatePlayButtons(true); actions(true); // A status broadcast still carries the old state.
  c.togglePlay(); actions(false); assert.deepEqual(sent,[true,false]);
  c.updatePlayButtons(true); assert.equal(c.pendingPlayback,null);
  c.togglePlay(); timeout(); actions(false);
  c.togglePlay(); c.playing=true; c.updatePlayButtons(true); actions(true); assert.equal(timeout,null);
  c.togglePlay(); c.showDisconnectedState('offline'); actions(false); assert.equal(timeout,null);
  connected=false; c.togglePlay(); actions(false); assert.equal(c.pendingPlayback,null);
});

test('station activity waits for audio connection and follows stop/resume without rebuilding controls', () => {
  const { context, U } = ui(); let writes = 0;
  const indicator = { hidden: true };
  context.document.getElementById = () => ({ set innerHTML(value) { writes++; } });
  context.document.querySelectorAll = () => [indicator];
  context.streamConnectionMessage = state => state.streamConnectionState === 'connecting' ? 'Connecting' : '';
  context.playing = true;
  U.lastPlayer = { playing: true, streamConnectionState: 'connecting' };
  U.transport(); assert.equal(indicator.hidden, true);
  U.lastPlayer.streamConnectionState = 'playing';
  U.transport(); assert.equal(indicator.hidden, false);
  U.transport(); assert.equal(indicator.hidden, false);
  assert.equal(writes, 0, 'status updates must retain the mounted transport and activity bars');
  context.playing = false;
  U.transport(); assert.equal(indicator.hidden, true);
  context.playing = true;
  U.transport(); assert.equal(indicator.hidden, false);
});
