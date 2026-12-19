const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const { join } = require('node:path');
const test = require('node:test');
const vm = require('node:vm');
const read = file => readFileSync(join(__dirname, '../..', file), 'utf8');
const ui = read('data/ui.js');
const wifi = read('src/wifi/wifi_manager.cpp');
const web = read('src/web/web_server.cpp');
const status = { hostname: 'radio', defaultHostname: 'simpleradio-12abcd',
  ip: '192.168.1.23', probeId: '4ab132c0', mdnsReady: true };

function editor(outcomes, origin = 'http://192.168.1.23/') {
  const nodes = {}, probes = [], posts = [], timers = new Map();
  const id = key => nodes[key] ??= { hidden: true, textContent: '', focus() {}, setAttribute() {},
    removeAttribute(k) { delete this[k]; }, querySelector() { return id('submit'); } };
  const context = {
    U: {}, location: new URL(origin), id, URL, URLSearchParams, tr: k => k,
    setTimeout(fn) { timers.set(fn, fn); return fn; }, clearTimeout(fn) { timers.delete(fn); },
    Image: class {
      set src(url) {
        const parts = new URL(url);
        probes.push(parts);
        assert.equal(this.referrerPolicy, 'no-referrer');
        assert.equal(parts.pathname, '/setup/ready.gif');
        assert.equal(parts.searchParams.get('id'), status.probeId);
        const outcome = outcomes[parts.hostname];
        this.naturalHeight = this.naturalWidth = outcome === 'wrong' ? 32 : 1;
        if (outcome !== 'timeout') queueMicrotask(() => outcome ? this.onload?.() : this.onerror?.());
      }
    },
    fetch: async (url, options) => {
      assert.equal(url, '/api/system/hostname');
      assert.equal(options.method, 'POST');
      const name = options.body.get('hostname');
      posts.push(name);
      return { ok: true, json: async () => ({ ...status, hostname: name || status.defaultHostname }) };
    }
  };
  const source = ui.slice(ui.indexOf('function radioAddressWorks('), ui.indexOf('function buildLanguageSelector('));
  vm.runInNewContext(source + '\nbuildHostnameEditor({appendChild(){}});', context);
  return { show: context.U.networkName, link: id('networkNameLink'), ip: id('networkIpLink'),
    note: id('networkNameNote'), id, posts, probes, expire() { for (const fn of [...timers.keys()]) fn(); } };
}

test('a responsive .local wins and the IP remains available', async () => {
  const e = editor({ 'radio.local': true });
  const pending = e.show(status);
  assert.equal(e.link.href, undefined);
  assert.equal(e.ip.href, 'http://192.168.1.23/');
  await pending;
  assert.equal(e.link.href, 'http://radio.local/');
  assert.equal(e.note.textContent, '');
  assert.equal(e.probes.length, 1);
});

test('a started responder is not evidence this browser can resolve .local', async () => {
  for (const failure of [false, 'wrong', 'timeout']) {
    const e = editor({ 'radio.local': failure, 'radio.': true });
    const pending = e.show(status);
    if (failure === 'timeout') e.expire();
    await pending;
    assert.deepEqual(e.probes.map(p => p.hostname), ['radio.local', 'radio.']);
    assert.equal(e.link.href, 'http://radio./');
    assert.equal(e.link.textContent, e.link.href);
    assert.equal(e.note.textContent, 'wifi.hostnameShort');
  }
});

test('a failed check leaves only the explicit HTTP address clickable', async () => {
  const e = editor({}, 'https://proxy.example:9443/');
  await e.show(status);
  assert.equal(e.link.href, undefined);
  assert.equal(e.note.textContent, 'wifi.hostnamePending');
  assert.equal(e.ip.href, 'http://192.168.1.23/');
  assert.ok(e.probes.every(u => u.protocol === 'http:' && !u.port));
  await e.show({ ...status, mdnsReady: false, hostname: '123' });
  assert.equal(e.probes.length, 2, 'numeric input must not turn into a different IP');
  await e.show({ ...status, probeId: undefined });
  assert.equal(e.probes.length, 2);
  assert.equal(e.link.href, undefined);
});

test('late lookups cannot overwrite a renamed radio or a reset to its default', async () => {
  const e = editor({ 'radio.local': 'timeout', 'kitchen.local': true, 'simpleradio-12abcd.local': true });
  const stale = e.show(status);
  for (const [value, host] of [['KitChen', 'kitchen'], ['', status.defaultHostname]]) {
    e.id('editHostname').onclick();
    e.id('radioHostname').value = value;
    await e.id('hostnameForm').onsubmit({ preventDefault() {} });
    await new Promise(resolve => setImmediate(resolve));
    e.expire();
    await stale;
    assert.equal(e.link.href, 'http://' + host + '.local/');
    assert.equal(e.ip.href, 'http://192.168.1.23/');
    assert.equal(e.id('hostnameStatus').textContent, 'wifi.hostnameSaved');
  }
  assert.deepEqual(e.posts, ['kitchen', '']);
});

test('the setup pixel identifies this boot on saved Wi-Fi and after changing names', () => {
  assert.match(wifi, /void WifiManager::begin\(\)[^]*probeId = String\(esp_random\(\), HEX\);\s*rememberHostname\(automaticName\)/);
  assert.match(wifi, /return probeId.length\(\) && id == probeId/);
  assert.match(web, /wifi\["probeId"\] = WifiManager::instance\(\).addressProbeId\(\)/);
  assert.match(web, /result\["probeId"\] = wifi.addressProbeId\(\)/);
  assert.match(web, /server.on\("\/setup\/ready.gif"[^]*?matchesSetupHandoff[^]*?404[^]*?Cache-Control", "no-store"/);
  const save = wifi.match(/bool WifiManager::saveHostname\([^]*?\n\}/)[0];
  assert.match(save, /next == hostname\(\)[^]*?stopDiscovery\(\);\s*startDiscovery\(\);\s*return true;[^]*?writeJsonAtomic/);
  assert.match(save, /writeJsonAtomic[^]*?rememberHostname\(next\)[^]*?mdns_hostname_set\(next.c_str\(\)\) == ESP_OK/);
  assert.doesNotMatch(save, /WiFi\.(?:disconnect|reconnect|begin)\(/);
});
