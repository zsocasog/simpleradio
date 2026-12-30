const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const test = require('node:test');

const source = readFileSync(path.join(__dirname, '../../data/wifi.js'), 'utf8');
const firmware = readFileSync(path.join(__dirname, '../../src/wifi/wifi_manager.cpp'), 'utf8');

test('boot tries fixed and saved networks, then actually opens setup if all attempts fail', () => {
  const body = firmware.match(/void WifiManager::begin\(\) \{([^]*?)\n\}/)[1].split('rememberHostname(automaticName);')[1];
  const fixed = ['Home','old'];
  for (const [withFixed, saved, available, expected] of [
    [true, [], '', ['Home/old', 'setup']],
    [true, [['Guest','new']], 'Home/old', ['Home/old']],
    [true, [['Guest','new']], 'Guest/new', ['Home/old','Guest/new']],
    [true, [fixed,['Home','changed']], 'Home/changed', ['Home/old','Home/changed']],
    [true, [fixed,['Guest','new']], '', ['Home/old','Guest/new','setup']],
    [false, [['Guest','new']], 'Guest/new', ['Guest/new']],
    [false, [], '', ['setup']]
  ]) {
    const calls = [];
    const context = vm.createContext({ creds:saved.map(([ssid,pass])=>({ssid,pass})),credCount:saved.length,
      loadCredentials(){}, hostname:()=>'', WiFi:{setHostname(){},persistent(){},onEvent(cb){context.onWifi=cb;},mode(){},setSleep(){},setAutoReconnect(){}},
      FIXED_WIFI_SSID:fixed[0], FIXED_WIFI_PASS:fixed[1], WIFI_STA:1, WifiRunMode:{STA_OK:'sta',AP_CONFIG:'ap'},
      tryNetwork(ssid,pass){const key=ssid+'/'+pass;calls.push(key);return key===available;},
      startConfigPortal(){assert.equal(context._mode,'ap');calls.push('setup');}
    });
    const code = body.replace(/#if defined\(SIMPLE_RADIO_FIXED_WIFI\)\r?\n([^]*?)#endif/g, (_, fixedCode)=>withFixed?fixedCode:'')
      .replace('[](arduino_event_id_t event)', '(event) =>')
      .replaceAll('.c_str()','').replaceAll('WifiRunMode::','WifiRunMode.').replace(/\b(?:bool|size_t) /g,'let ');
    vm.runInContext('(function(){'+code+'})()',context);
    assert.equal(typeof context.onWifi,'function');
    assert.deepEqual(calls,expected);assert.equal(context._mode,available?'sta':'ap');
    assert.deepEqual(context.creds.map(n=>[n.ssid,n.pass]),saved);
  }
});

test('the LCD advertises the setup AP until the selected network has a saved DHCP address', () => {
  const start = firmware.match(/void WifiManager::startConfigPortal\(\) \{([^]*?)\n\}/)[1];
  assert.match(start,/WiFi\.softAP\("ESP32-WebRadio"\)/);
  assert.match(start,/Display::instance\(\)\.render\(DisplayPresenter::build\(ps\)\)/);
  const presenter = readFileSync(path.join(__dirname,'../../src/display/display_presenter.cpp'),'utf8');
  assert.match(presenter,/setupLanAddress\(\)[^]*?joined \? IPAddress\(joined\) : WiFi\.softAPIP\(\)/);
  assert.match(presenter,/m\.setupNetwork = joined \? WiFi\.SSID\(\) : String\("ESP32-WebRadio"\)/);
  const display = readFileSync(path.join(__dirname,'../../src/display/display.cpp'),'utf8');
  assert.match(display,/drawUiText\("http:\/\/" \+ m\.ip,/);
});

test('setup and player share one listener through the AP-to-LAN transition', () => {
  const main = readFileSync(path.join(__dirname, '../../src/main.cpp'), 'utf8');
  const web = readFileSync(path.join(__dirname, '../../src/web/web_server.cpp'), 'utf8');
  assert.equal(main.match(/webServerBegin\(\);/g).length, 1);
  assert.match(main, /wifi\.begin\(\);\s*webServerBegin\(\);/);
  assert.match(main, /audioPlayer\.begin\(\);[^]*?webServerRadioReady\(\);/);
  assert.match(web, /registerSetupRoutes\(server\);\s*server\.addHandler\(new RadioStartupHandler\(\)\);[^]*?server\.addHandler\(&ws\);[^]*?server\.begin\(\);/);
  assert.match(firmware, /wifiServer\.on\("\/", HTTP_GET,[^]*?"\/wifi\.html"[^]*?setFilter\(setupApRequest\)/);
  assert.doesNotMatch(firmware, /wifiServer\.(begin|end)\(/);
});

// Run the shipped page handlers with deterministic scan, association and reachability events.
function setup({ scans = [[]], statuses = [{ state: 'idle' }], reachable = true, acknowledge = 204, setupUrl = 'http://192.168.4.1/' } = {}) {
  function element() {
    const attributes = new Map();
    return {
      children: [], hidden: false, value: '', style: {}, classList: { toggle() {} },
      setAttribute(k, v) { attributes.set(k, v); }, removeAttribute(k) { attributes.delete(k); },
      querySelector() { return element(); }, replaceChildren() { this.children = []; },
      append(...nodes) { this.children.push(...nodes); }, appendChild(node) { this.children.push(node); },
      focus() {}, remove() {}
    };
  }
  const nodes = new Map(), calls = [], probes = [], visits = [];
  const field = id => { if (!nodes.has(id)) nodes.set(id, element()); return nodes.get(id); };
  field('setupHostnameField').hidden = true;
  field('setupLanguages').hidden = true;
  field('setupLanguages').querySelectorAll = () => field('languageOptions').children.map(label => label.children[0]);
  const response = (code, data) => ({ status: code, ok: code < 400, json: async () => data, headers: new Headers() });
  const next = list => list.length > 1 ? list.shift() : list[0];
  const location = Object.assign(new URL(setupUrl), { replace: url => visits.push(url) });
  const context = {
    window: {}, location, URL, URLSearchParams, AbortController,
    document: { getElementById: field, createElement: element, addEventListener() {}, head: element(), body: element() },
    setTimeout(fn, ms) { if (ms < 2200) queueMicrotask(fn); return 1; }, clearTimeout() {},
    Image: class { set src(url) { probes.push(new URL(url)); queueMicrotask(() => reachable ? this.onload() : this.onerror()); } },
    fetch: async (url, opts) => {
      calls.push({ url, body: opts.body });
      if (url.startsWith('/scan')) {
        const data = next(scans);
        return typeof data === 'number' ? response(data, []) : response(200, data);
      }
      if (url === '/setup/status') return response(200, next(statuses));
      if (url === '/save') return response(202, {});
      if (url === '/setup/finish') return response(acknowledge, {});
      throw Error(url);
    }
  };
  vm.runInNewContext(source.replace('  init();', '  window.ready = init();'), context);
  const settle = () => new Promise(resolve => setImmediate(resolve));
  return { ready: context.window.ready, field, calls, probes, visits, settle, context };
}

test('an empty or failed scan can be retried and duplicate networks keep their strongest entry', async () => {
  const page = setup({ scans: [503, [], 202, [
    { ssid: 'Home', rssi: -81, open: false }, { ssid: 'Guest', rssi: -65, open: true },
    { ssid: 'Home', rssi: -42, open: false }
  ]] });
  const { field } = page;
  await page.ready;
  assert.equal(field('rescan').disabled, false);
  await field('rescan').onclick();
  assert.equal(field('connect').disabled, true);
  await field('rescan').onclick();
  const options = field('networks').children;
  assert.deepEqual(options.map(row => row.children[1].textContent), ['Home', 'Guest']);
  options[1].onclick();
  assert.equal(field('passwordField').hidden, true);
  assert.equal(field('connect').disabled, false);
  options[0].onclick();
  assert.equal(field('passwordField').hidden, false);
  assert.equal(field('connect').disabled, true);
});

const connected = { state: 'connected', id: 'afc01234', ip: '192.168.1.27' };
test('setup supports named and automatic hosts while older firmware keeps its original save contract', async () => {
  const defaults = { defaultHostname: 'simpleradio-ab1234', hostname: 'simpleradio-ab1234' };
  for (const [info, initial, entered, expected] of [
    [defaults, '', 'Konyha-2', 'konyha-2'],
    [{ ...defaults, hostname: 'elozo-radio' }, 'elozo-radio', '', ''],
    [{}, '', '', null]
  ]) {
    const page = setup({ scans: [[{ ssid: 'Guest', open: true }]],
      statuses: [{ state: 'idle', ...info }, { ...connected, hostname: expected || info.defaultHostname }] });
    await page.ready;
    assert.equal(page.field('setupHostnameField').hidden, expected === null);
    const input = page.field('setupHostname');
    assert.equal(input.value, initial);
    input.value = entered;
    page.field('networks').children[0].onclick();
    page.field('setupForm').onsubmit({ preventDefault() {} });
    await page.settle();
    assert.equal(page.calls.find(c => c.url === '/save').body.get('hostname'), expected);
    assert.equal(page.field('joinedHostname').hidden, expected === null);
    assert.deepEqual(page.visits, ['http://192.168.1.27/']);
  }
});

test('failed credentials leave the form usable and a corrected attempt opens the verified LAN address', async () => {
  const page = setup({ scans: [[{ ssid: 'Home', open: false }]],
    statuses: [{ state: 'idle' }, { state: 'join_failed' }, { state: 'connecting' }, connected] });
  const { field, calls, probes, visits } = page;
  await page.ready;
  field('networks').children[0].onclick();
  for (const value of ['bad-demo', 'correct-demo']) {
    field('pass').value = value; field('pass').oninput();
    field('setupForm').onsubmit({ preventDefault() {} });
    await page.settle();
    if (value === 'bad-demo') assert.equal(field('pass').disabled, false);
  }
  assert.equal(calls.filter(c => c.url === '/save').length, 2);
  assert.equal(calls.find(c => c.url === '/setup/finish').body.get('ip'), connected.ip);
  assert.equal(probes[0].searchParams.get('id'), connected.id);
  assert.deepEqual(visits, ['http://192.168.1.27/']);
  assert.equal(field('pass').value, '');
});

test('an unreachable radio leaves a usable address without navigating', async () => {
  const page = setup({ statuses: [connected], reachable: false });
  await page.ready;
  assert.ok(page.probes.length > 1);
  assert.deepEqual(page.visits, []);
  assert.equal(page.field('radioLink').href, 'http://192.168.1.27/');
  assert.equal(page.field('handoff').hidden, false);
});

test('the displayed link, readiness probe and redirect use the radio HTTP address', async () => {
  for (const setupUrl of ['https://192.168.4.1:8443/', 'https://192.168.4.1/', 'http://192.168.4.1:8080/']) {
    const state = { ...connected, ip: '192.168.0.199', ssid: 'Home & Guest' };
    const page = setup({ setupUrl, statuses: [state] });
    await page.ready;
    const url = 'http://192.168.0.199/';
    assert.equal(page.field('radioIp').textContent, url);
    assert.equal(page.field('radioLink').href, url);
    assert.ok(page.field('intro').textContent.includes(state.ssid));
    assert.equal(page.probes[0].origin, new URL(url).origin);
    assert.deepEqual(page.visits, [url]);
  }
});

test('setup offers the installed packs and submits the successfully loaded choice with the entered network details', async () => {
  const packs = [{ code: 'hu', name: 'Magyar' }, { code: 'de', name: 'Deutsch' }];
  const page = setup({ scans: [[{ ssid: 'Home', open: false }]],
    statuses: [{ state: 'idle', language: 'hu', availableLanguages: packs, defaultHostname: 'radio', hostname: 'radio' }, connected] });
  await page.ready;
  const { field, context } = page;
  const labels = field('languageOptions').children;
  assert.deepEqual(labels.map(label => label.children[1].textContent), ['Magyar', 'Deutsch']);
  field('networks').children[0].onclick();
  field('pass').value = 'fixture-password';
  field('setupHostname').value = 'kitchen';
  const german = labels[1].children[0];
  german.checked = true;
  german.onchange();
  assert.equal(field('connect').disabled, true);
  context.document.head.children.at(-1).onerror();
  assert.equal(labels[0].children[0].checked, true);
  assert.equal(german.checked, false);
  german.checked = true;
  german.onchange();
  const script = context.document.head.children.at(-1);
  assert.equal(script.src, '/i18n.js?lang=de');
  context.window.SR_I18N = { lang: 'de' };
  script.onload();
  assert.equal(field('connect').disabled, false);
  field('setupForm').onsubmit({ preventDefault() {} });
  await page.settle();
  assert.deepEqual(Object.fromEntries(page.calls.find(c => c.url === '/save').body),
    { ssid: 'Home', pass: 'fixture-password', hostname: 'kitchen', language: 'de' });
});

test('single-language and legacy firmware still allow setup without displaying a redundant picker', async () => {
  for (const info of [{ language: 'en', availableLanguages: [{ code: 'en', name: 'English' }] }, {}]) {
    const page = setup({ scans: [[{ ssid: 'Guest', open: true }]], statuses: [{ state: 'idle', ...info }, connected] });
    await page.ready;
    assert.equal(page.field('setupLanguages').hidden, true);
    page.field('networks').children[0].onclick();
    page.field('setupForm').onsubmit({ preventDefault() {} });
    await page.settle();
    assert.equal(page.calls.find(c => c.url === '/save').body.get('language'), info.language || null);
  }
});

test('a changed address or a lost link before acknowledgement returns to the join flow', async () => {
  const page = setup({ statuses: [connected, { state: 'join_failed' }], acknowledge: 409 });
  await page.ready;
  assert.equal(page.field('setupForm').hidden, false);
  assert.equal(page.probes.length, 0);
  assert.deepEqual(page.visits, []);
});
