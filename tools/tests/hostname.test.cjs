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

test('discovery sees a quick reconnect and IP changes, but leaves same-address renewals alone', () => {
  const callback = wifi.match(/WiFi\.onEvent\(\[\]\(arduino_event_id_t event\) \{([^]*?)\n  \}\);/)[1];
  const policy = wifi.slice(wifi.indexOf('const bool lost = discoveryLinkLost'), wifi.indexOf('  return changed;'))
    .replaceAll('DiscoveryGroups::', 'DiscoveryGroups.')
    .replaceAll('const bool ', 'const ').replaceAll('uint32_t(', 'Number(')
    .replace(/(discovery\w+)\.exchange\(false\)/g, 'take("$1")');
  let now=100, ip=1, polls=0;
  const actions=[];
  const ctx=vm.createContext({
    ARDUINO_EVENT_WIFI_STA_DISCONNECTED:1,ARDUINO_EVENT_WIFI_STA_LOST_IP:2,ARDUINO_EVENT_WIFI_STA_GOT_IP:3,
    discoveryAddress:1,discoveryLinkLost:false,discoveryAddressChanged:false,
    take(key){const old=ctx[key];ctx[key]=false;return old;},
    WiFi:{localIP:()=>ip},millis:()=>now,connected:true,mdnsStarted:true,lastMdnsAttempt:now,
    DiscoveryGroups:{poll(t){assert.equal(t,now);assert.ok(ctx.connected && ctx.mdnsStarted);++polls;}},
    startDiscovery(){actions.push('start');ctx.discoveryAddress=ip;ctx.mdnsStarted=true;ctx.lastMdnsAttempt=now;},
    stopDiscovery(){actions.push('stop');ctx.mdnsStarted=false;ctx.lastMdnsAttempt=0;ctx.discoveryAddress=0;},
    handleReconnect(){actions.push('reconnect');}
  });
  vm.runInContext('function event(event){'+callback+'} function poll(){'+policy+'}',ctx);
  ctx.event(3);ctx.poll();assert.deepEqual(actions,[]);assert.equal(polls,1);
  ctx.event(1);ctx.event(3);assert.deepEqual(actions,[]);ctx.poll();ctx.poll();
  assert.deepEqual(actions.splice(0),['stop','start']);
  ip=2;ctx.event(3);ctx.poll();ctx.poll();
  assert.deepEqual(actions.splice(0),['stop','start']);
  ctx.connected=false;ctx.event(2);ctx.poll();
  assert.deepEqual(actions.splice(0),['stop','reconnect']);
  ctx.connected=true;ctx.poll();assert.deepEqual(actions.splice(0),['start']);
  ctx.mdnsStarted=false;now+=29999;ctx.poll();assert.deepEqual(actions,[]);
  ++now;ctx.poll();assert.deepEqual(actions,['start']);
});

test('discovery advertises HTTP only on a connected station with a usable address', () => {
  const start = wifi.match(/static void startDiscovery\(\) \{([^]*?)\n\}/)[1]
    .replaceAll('DiscoveryGroups::', 'DiscoveryGroups.')
    .replace('const uint32_t ', 'const ').replace('const String ', 'const ')
    .replace('uint32_t(', 'Number(').replace('WifiManager::instance()', 'manager');
  const calls = [];
  let ip = 0, connected = false, serviceOk = true;
  const ctx = vm.createContext({
    WiFi: { localIP: () => ip, isConnected: () => connected },
    DiscoveryLink: { prepare: () => calls.push('local') },
    DiscoveryGroups: { reset: t => calls.push(t) },
    millis: () => 10, manager: { hostname: () => 'simpleradio' },
    MDNS: {
      begin(name) { calls.push(name); return true; },
      addService(...args) { calls.push(args); return serviceOk; },
      end() { calls.push('end'); }
    }
  });
  vm.runInContext('function start(){' + start.replace('DiscoveryLink::', 'DiscoveryLink.') + '}', ctx);
  ctx.start();
  connected = true; ctx.start();
  assert.deepEqual(calls, []);
  ip = 42; ctx.start();
  assert.deepEqual(calls.splice(0), [10, 'local', 'simpleradio', ['http', 'tcp', 80]]);
  assert.equal(ctx.discoveryAddress, ip);
  assert.equal(ctx.mdnsStarted, true);
  serviceOk = false; ctx.start();
  assert.equal(ctx.mdnsStarted, false);
  assert.equal(calls.at(-1), 'end');
});

test('only the guarded link may create an IPv6 address and discovery does not configure DNS', () => {
  const link = read('src/wifi/discovery_link.cpp');
  const groups = read('src/wifi/discovery_groups.cpp');
  assert.doesNotMatch(groups, /esp_netif_create_ip6_linklocal|enableIPv6|dns_setserver|esp_netif_set_dns_info|WiFi(?:\.STA)?\.(?:config|dnsIP|reconnect|disconnect)|(?:igmp|mld6)_(?:join|leave)group|MDNS\.(?:begin|end)/);
  assert.match(read('tools/configure_wifi_tx.py'), /--wrap=nd6_input/);
  assert.doesNotMatch(link, /\bdns_setserver|esp_netif_set_dns_info|WiFi(?:\.STA)?\.(?:config|dnsIP|enableIPv6)\s*\(/);
  assert.match(link, /linkedInput != __wrap_nd6_input[^]*?esp_netif_tcpip_exec\(selectStation, station\) != ESP_OK\) return;[^]*?esp_netif_create_ip6_linklocal/);
  assert.doesNotMatch(wifi, /esp_netif_create_ip6_linklocal|netif_set_ip6_autoconfig_enabled|enableIPv6\s*\(|\bdns_setserver|esp_netif_set_dns_info|WiFi(?:\.STA)?\.(?:config|dnsIP)\s*\(/);
  const status = web.slice(web.indexOf('static String systemStatusJson('), web.indexOf('static String hardwareCapabilitiesJson('));
  assert.match(status, /wifi\["dns1"\].*WiFi\.STA\.dnsIP\(0\)/);
  assert.match(status, /wifi\["dns2"\].*WiFi\.STA\.dnsIP\(1\)/);
  assert.doesNotMatch(status, /hostByName\s*\(|getaddrinfo\s*\(/);
});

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

test('player startup does not launch hostname checks in the background', () => {
  const start = ui.indexOf('U.systemStatus = status => {');
  const code = ui.slice(start, ui.indexOf('const system = status.system', start)) + '};';
  const names = [];
  let hidden = true;
  const U = { ready: true, networkName: wifi => names.push(wifi.hostname) };
  vm.runInNewContext(code, { U, id: key => {
    assert.equal(key, 'systemView');
    return { classList: { contains: cls => cls === 'hidden' && hidden } };
  } });
  U.systemStatus({ wifi: status });
  assert.deepEqual(names, []);
  hidden = false;
  U.systemStatus({ wifi: status });
  assert.deepEqual(names, ['radio']);
});

test('a responsive .local works without router DNS and the IP remains available', async () => {
  const e = editor({ 'radio.local': true });
  const pending = e.show(status);
  assert.equal(e.link.href, undefined);
  assert.equal(e.ip.href, 'http://192.168.1.23/');
  await pending;
  assert.equal(e.link.href, 'http://radio.local/');
  assert.equal(e.note.textContent, '');
  assert.deepEqual(e.probes.map(p => p.hostname), ['radio', 'radio.local']);
});

test('a verified short name is immediately usable while multicast is still pending', async () => {
  const e = editor({ radio: true, 'radio.local': 'timeout' });
  const pending = e.show(status);
  await new Promise(resolve => setImmediate(resolve));
  assert.equal(e.link.href, 'http://radio/');
  assert.equal(e.link.textContent, 'http://radio/');
  assert.equal(e.ip.href, 'http://192.168.1.23/');
  assert.equal(e.id('networkAliasLink').hidden, true);
  assert.equal(e.note.textContent, '');
  e.expire();
  await pending;
  assert.equal(e.link.href, 'http://radio/');
  assert.equal(e.probes.length, 2);
});

test('a slow LAN lookup does not block .local and a second verified link never replaces the first', async () => {
  const e = editor({ radio: 'timeout', 'radio.local': true });
  const pending = e.show(status);
  await new Promise(resolve => setImmediate(resolve));
  assert.equal(e.link.href, 'http://radio.local/');
  e.expire();
  await pending;
  const both = editor({ radio: true, 'radio.local': true });
  await both.show(status);
  assert.equal(both.link.href, 'http://radio/');
  assert.equal(both.id('networkAliasLink').href, 'http://radio.local/');
  assert.equal(both.id('networkAliasLink').hidden, false);
  await both.show({ ...status, hostname: 'other' });
  assert.equal(both.id('networkAliasLink').href, undefined);
  assert.equal(both.id('networkAliasLink').hidden, true);
});

test('LAN-only radios, malformed replies, localhost and numeric addresses', async () => {
  const e = editor({ radio: true, localhost: true });
  await e.show({ ...status, mdnsReady: false });
  assert.equal(e.link.href, 'http://radio/');
  assert.equal(e.probes.length, 1);
  for (const hostname of ['localhost', '123', '0x7f000001']) {
    await e.show({ ...status, hostname, mdnsReady: false });
    assert.equal(e.link.href, undefined);
    assert.equal(e.probes.length, 1);
  }
  const wrong = editor({ radio: 'wrong', 'radio.local': true });
  await wrong.show(status);
  assert.equal(wrong.link.href, 'http://radio.local/');
  assert.equal(wrong.id('networkAliasLink').href, undefined);
});

test('a started responder is not evidence this browser can resolve .local', async () => {
  for (const failure of [false, 'wrong', 'timeout']) {
    const e = editor({ 'radio.local': failure, 'radio.': true });
    const pending = e.show(status);
    if (failure === 'timeout') e.expire();
    await pending;
    assert.deepEqual(e.probes.map(p => p.hostname), ['radio', 'radio.local', 'radio.']);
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
  assert.equal(e.probes.length, 3, 'numeric input must not turn into a different IP');
  await e.show({ ...status, probeId: undefined });
  assert.equal(e.probes.length, 3);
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
