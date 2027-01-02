const assert = require('node:assert/strict'), fs = require('node:fs'), path = require('node:path'), vm = require('node:vm');
const test = require('node:test');
const policy = require('../../data/led-settings.js');
const read = file => fs.readFileSync(path.join(__dirname, '../..', file), 'utf8');
const driver = read('src/led/status_led.cpp');
const nativePolicy = read('src/led/front_led_policy.h');
function body(marker, source = driver) {
  const at = source.indexOf(marker); assert.ok(at >= 0, marker);
  const start = source.indexOf('{', at); let depth = 0;
  for (let i = start; i < source.length; i++) { if (source[i] === '{') depth++; else if (source[i] === '}' && --depth === 0) return source.slice(start, i + 1); }
}
function harness(type = 'neopixel', count = 16, separateLogoCount = 0) {
  const writes = [], context = vm.createContext({ Type: { NeoPixel: 'neopixel', Pwm: 'pwm' },
    configured: true, displayOff: false, displayStandby: false,
    config: { frontLedEnabled: true, frontLedVolumeEnabled: false, frontLedStartPixel: 1, frontLedReverse: false },
    requestedFrame: { color: [0, 0, 0], volume: 0, weight: 0, startPixel: 1, reverse: false },
    volumeCue: { volume: 0, value: 0, cancel() { this.value = 0; }, weight() { return this.value; } },
    activeHardware: { type, count, order: 'GRB', dataPin: 47, redPin: 40, greenPin: 39, bluePin: 41,
      logoDataPin: separateLogoCount ? 42 : -1, logoCount: separateLogoCount,
      separateLogo: () => !!separateLogoCount, ringCount: () => count - separateLogoCount },
    now: 10, completed: false, logoCompleted: false, writeOk: true,
    ordered: (_order, r, g, b) => [g, r, b], highTicks: bit => bit ? 8 : 4, lowTicks: bit => bit ? 4 : 8,
  });
  context.micros = () => context.now;
  context.millis = () => context.now;
  context.AppConfig = { instance: () => context.config };
  context.structuredClone = structuredClone;
  context.rmtTransmitCompleted = pin => pin === 42 ? context.logoCompleted : context.completed;
  context.rmtWriteAsync = (pin, data, length) => {
    writes.push({ pin, data: structuredClone(data.slice(0, length)) });
    if (context.writeOk) context[pin === 42 ? 'logoCompleted' : 'completed'] = false;
    return context.writeOk;
  };
  context.writePwmPin = (pin, value) => writes.push({ pin, value });
  context.fail = error => { context.configured = false; context.error = error; };
  const output = n => ({ buffer:Array.from({length:n*24+1},()=>({})), failures:0, sentOnce:false,
    transfer:{ inFlight: false, startedUs: 0, started(now) { this.inFlight = true; this.startedUs = now; },
      ready(completed) { return !this.inFlight || completed; }, stalled(completed, now) { return this.inFlight && !completed && now - this.startedUs >= 100000; } } });
  context.ringOutput = output(count - separateLogoCount); context.logoOutput = output(separateLogoCount);
  context.pixelSymbols = context.ringOutput.buffer;
  const flush = body('void StatusLed::flush()').replace('using namespace FrontLedPolicy;', '')
    .replace('Frame ring = requestedFrame;', 'const ring = structuredClone(requestedFrame);')
    .replace('Frame logo;', 'const logo = {weight:0, logoCount:0};');
  const send = body('void StatusLed::flushOutput(').replace('using namespace FrontLedPolicy;', '').replace(/Type::/g, 'Type.')
    .replace(/const bool |const auto /g, 'const ').replace('unsigned index', 'let index')
    .replace('for (int position', 'for (let position').replace('for (uint8_t color : colors)', 'for (const color of colors)')
    .replace('for (int bit', 'for (let bit').replace(/auto& (symbol|latch)/g, 'const $1').replace(/\b1U\b/g, '1')
    .replace('output.sentFrame = frame;', 'output.sentFrame = structuredClone(frame);');
  vm.runInContext('function flushOutput(output,pin,count,frame)'+send,context);
  const prepare = body('void StatusLed::prepareFrame()').replace('const auto& config = AppConfig::instance();', 'const config = AppConfig.instance();').replaceAll('const bool ', 'const ');
  const same = body('constexpr bool sameFrame(', nativePolicy);
  const logical = body('constexpr unsigned logicalPixel(', nativePolicy).replace('const unsigned', 'const');
  const filled = body('constexpr unsigned filledPixels(', nativePolicy).replace('return (', 'return Math.trunc((').replace('/ 100;', '/ 100);');
  const pixel = body('constexpr std::array<uint8_t, 3> pixel(', nativePolicy)
    .replace('auto result = frame.color;', 'const result = [...frame.color];').replace('const bool', 'const')
    .replace('unsigned channel', 'let channel').replace('const uint8_t cue =', 'const cue = Math.trunc(')
    .replace(' : 0;', ' : 0);').replace(/uint(?:16|32)_t\(([^)]+)\)/g, 'Number($1)')
    .replace('result[channel] = (', 'result[channel] = Math.trunc((').replace('/ 255;', '/ 255);');
  const request = body('void StatusLed::writeFrontLed(').replace('{r, g, b}', '[r, g, b]');
  vm.runInContext(`function sameFrame(a,b) ${same}\nfunction logicalPixel(physical,count,start,reverse) ${logical}\nfunction filledPixels(count,volume) ${filled}\nfunction pixel(frame,physical,count) ${pixel}\nfunction prepareFrame() ${prepare}\nfunction flush() ${flush}\nfunction request(r,g,b) ${request}`, context);
  return { context, writes, request: (r, g, b) => context.request(r, g, b), flush: () => context.flush() };
}
const cap = { maxCount: 64, pins: [1, 2, 39, 40, 41, 42, 47], separateLogoPin: true };
test('browser validation enforces type, count, occupied pins, separate PWM channels and all orders', () => {
  const data = { ...policy.defaults, frontLedType: 'neopixel', frontLedDataPin:47 };
  for (const order of ['RGB', 'RBG', 'GRB', 'GBR', 'BRG', 'BGR']) assert.equal(policy.validate({ ...data, frontLedOrder: order }, cap), '');
  for (const count of [0, 65, 1.5, NaN]) assert.equal(policy.validate({ ...data, frontLedCount: count }, cap), 'countError');
  assert.equal(policy.validate({ ...data, frontLedDataPin: 14 }, cap), 'pinError');
  assert.equal(policy.validate({ ...data, frontLedType: 'rgbw' }, cap), 'invalid');
  assert.equal(policy.validate({ ...data, frontLedType: 'pwm' }, cap), '');
  assert.equal(policy.validate({ ...data, frontLedType: 'pwm', frontLedBluePin: 39 }, cap), 'duplicatePins');
});
test('actual driver encodes every pixel MSB first plus a 300us low latch', () => {
  for (const count of [1, 16, 24, 64]) {
    const h = harness('neopixel', count); h.request(0x55, 0xaa, 0xff); h.flush();
    const frame = h.writes[0].data; assert.equal(frame.length, count * 24 + 1);
    for (let pixel = 0; pixel < count; pixel++) {
      let decoded = [];
      for (let channel = 0; channel < 3; channel++) {
        let value = 0;
        for (let bit = 0; bit < 8; bit++) { const symbol = frame[pixel * 24 + channel * 8 + bit];
          assert.equal(symbol.level0, 1); assert.equal(symbol.level1, 0); assert.equal(symbol.duration0 + symbol.duration1, 12);
          value = (value << 1) | Number(symbol.duration0 === 8);
        }
        decoded.push(value);
      }
      assert.deepEqual(decoded, [0xaa, 0x55, 0xff]);
    }
    assert.deepEqual(frame.at(-1), { level0: 0, duration0: 3000, level1: 0, duration1: 1 });
  }
});
test('pending RMT frames keep their buffer immutable and coalesce subsequent updates', () => {
  const h = harness(); h.request(1, 2, 3); h.flush(); const before = structuredClone(h.context.pixelSymbols);
  h.request(20, 30, 40); h.flush(); h.request(90, 100, 110); h.flush();
  assert.deepEqual(structuredClone(h.context.pixelSymbols), before); assert.equal(h.writes.length, 1);
  h.context.completed = true; h.flush(); assert.equal(h.writes.length, 2);
  assert.deepEqual(Array.from(h.context.ringOutput.sentFrame.color), [90, 100, 110]);
  h.context.completed = true; h.flush(); h.request(90, 100, 110); h.flush(); assert.equal(h.writes.length, 2);
});
test('a stalled channel and repeated transmit errors disable only LED output', () => {
  const h = harness(); h.request(1, 2, 3); h.flush(); h.context.now += 100000; h.flush();
  assert.equal(h.context.error, 'rmt-timeout'); assert.equal(h.writes.length, 1);
  const f = harness(); f.context.writeOk = false; f.request(1, 2, 3); f.flush(); f.flush(); f.flush(); f.flush();
  assert.equal(f.context.error, 'rmt-write'); assert.equal(f.writes.length, 3);
});
test('PWM sends three channels once; zero brightness and display off remain truly off', () => {
  const h = harness('pwm'); h.request(0, 0, 0); h.flush(); h.flush();
  assert.deepEqual(h.writes, [{ pin: 40, value: 0 }, { pin: 39, value: 0 }, { pin: 41, value: 0 }]);
  assert.match(body('void StatusLed::applyConfig()'), /brightness = displayOff \? 0/);
  assert.match(body('void StatusLed::writePwmPin('), /pwm\(value, activeHardware.inverted\)/);
});
test('hardware is frozen at boot; disabled LEDs allocate no pixel buffer or task', () => {
  const boot = body('void StatusLed::begin()'), setup = body('void StatusLed::configureFrontLed()');
  assert.match(boot, /activeHardware = AppConfig::instance\(\).frontLedHardware\(\)/);
  assert.ok(setup.indexOf('Type::None) { parkPwmPins(); return; }') < setup.indexOf('heap_caps_calloc'));
  assert.doesNotMatch(driver, /xTaskCreate|rmtWrite\(|RMT_WAIT_FOR_EVER/);
  assert.doesNotMatch(body('void StatusLed::flush()'), /heap_caps_|malloc|delay\(/);
  assert.doesNotMatch(body('void StatusLed::flushOutput('), /heap_caps_|malloc|delay\(/);
});
test('both onboard LED variants are blanked and release RMT before external output setup', () => {
  const off = body('void StatusLed::disableBoardLed()')
    .replace('for (int pin : {BOARD_RGB_LED_PIN, BOARD_RGB_LED_ALT_PIN})','for (const pin of [48,38])')
    .replaceAll('FrontLedPolicy::','');
  const boot = body('void StatusLed::begin()');
  assert.ok(boot.indexOf('disableBoardLed();') < boot.indexOf('configureFrontLed();'));
  for (const reserved of [[],[38],[48]]) {
    const calls=[];
    vm.runInNewContext('(function()'+off+')()',{
      boardLedPin:()=>true,primaryPin:pin=>reserved.includes(pin),OUTPUT:1,LOW:0,
      rgbLedWrite:(...v)=>calls.push(['rgb',...v]), rmtDeinit:pin=>calls.push(['release',pin]),
      pinMode:(...v)=>calls.push(['pin',...v]),digitalWrite:(...v)=>calls.push(['level',...v])
    });
    assert.deepEqual(calls,[48,38].filter(pin=>!reserved.includes(pin)).flatMap(pin=>
      [['rgb',pin,0,0,0],['release',pin],['pin',pin,1],['level',pin,0]]));
  }
});
test('previous built-in GPIO choices are cleared without changing counts or rerouting live outputs', () => {
  const cfg = read('src/config/app_config.cpp');
  const migration = cfg.slice(cfg.indexOf('const auto savedType = FrontLedPolicy::parseType'),cfg.indexOf('// Recover a malformed optional zone'))
    .replace(/const auto savedType = .*?;/,'const savedType = doc.frontLedType;')
    .replace('bool needsWiring','let needsWiring').replace(/for \(const char\* key : \{([^}]*)\}\)/,'for (const key of [$1])')
    .replace('const bool','const').replaceAll('FrontLedPolicy::','').replaceAll('Type::','Type.').replace('doc[key] | -1','doc[key] ?? -1');
  const migrate = new Function('doc','boardLedPin','Type','strcmp','Serial',migration);
  for(const [type,pin,blue,active] of [['none',38,38,false],['neopixel',48,38,false],['neopixel',38,41,false],
    ['neopixel',47,38,true],['pwm',48,41,true],['pwm',47,38,false]]) {
    const doc = {frontLedType:type,frontLedDataPin:pin,frontLedBluePin:blue,frontLedEnabled:type!=='none',
      frontLedCount:13,frontLedLogoCount:1};
    migrate(doc,p=>[38,48].includes(p),{NeoPixel:'neopixel',Pwm:'pwm'},(a,b)=>a!==b,{println(){}});
    assert.equal(doc.frontLedEnabled,active);
    assert.equal(doc.frontLedType,active?type:'none');
    assert.equal(doc.frontLedDataPin,pin===47?47:-1);
    assert.equal(doc.frontLedBluePin,blue===41?41:-1);
    assert.equal(doc.frontLedCount,13);assert.equal(doc.frontLedLogoCount,1);
  }
});
test('no LED parks only eligible saved RGB pins at the polarity-correct off level', () => {
  const source = body('void StatusLed::parkPwmPins()').replace(/for \(int pin : \{([^}]+)\}\)/,
    'for (const pin of [$1])').replace('FrontLedPolicy::allowedPin', 'allowedPin');
  for (const inverted of [false, true]) {
    const calls = [];
    new Function('activeHardware', 'allowedPin', 'pinMode', 'digitalWrite', 'OUTPUT', 'HIGH', 'LOW', source)(
      { redPin: 40, greenPin: 39, bluePin: 14, inverted }, pin => cap.pins.includes(pin),
      (pin, mode) => calls.push(['mode', pin, mode]), (pin, value) => calls.push(['level', pin, value]), 'output', 1, 0);
    assert.deepEqual(calls, [['mode', 40, 'output'], ['level', 40, Number(inverted)], ['mode', 39, 'output'], ['level', 39, Number(inverted)]]);
  }
});

function decodedPixels(frame, count) {
  return Array.from({ length: count }, (_, position) => Array.from({ length: 3 }, (_, channel) => {
    let value = 0;
    for (let bit = 0; bit < 8; bit++) value = (value << 1) | Number(frame[position * 24 + channel * 8 + bit].duration0 === 8);
    return value;
  }));
}
test('the logo is opt-in and must leave a volume pixel', () => {
  const old = policy.normalized({ frontLedType: 'neopixel', frontLedCount: 15, frontLedDataPin:47 });
  assert.equal(policy.ringCount(old), 15);
  for (const n of [-1, 1.5, 15, 20, NaN]) assert.equal(policy.validate({ ...old, frontLedLogoCount: n }, cap), 'logoError');
  for (const n of [0, 1, 3, 14]) {
    const value = { ...old, frontLedLogoCount: n };
    assert.equal(policy.validate(value, cap), '');
    assert.equal(policy.ringCount(value), 15 - n);
    assert.equal(policy.same(old, value), !n);
  }
});
test('form counts map to the legacy total and only distinct free pins are accepted', () => {
  const form = { ...policy.defaults, frontLedType:'neopixel', frontLedRingCount:'12', frontLedLogoCount:'3',
    frontLedDataPin:'47',frontLedLogoDataPin:'42' };
  const data = policy.fromForm(form);
  assert.equal(data.frontLedCount,15); assert.equal(policy.ringCount(data),12);
  assert.equal(policy.validate(data,cap),'');
  assert.equal(policy.validate(data,{...cap,separateLogoPin:false}),'pinError');
  assert.equal(policy.validate({...data,frontLedLogoDataPin:47},cap),'sharedPinError');
  for (const pin of [38,48,14,-2]) for (const key of ['frontLedDataPin','frontLedLogoDataPin']) {
    assert.equal(policy.validate({...data,[key]:pin},cap),'pinError');
  }
  const ringOnly = policy.fromForm({...form,frontLedLogoCount:'0'});
  assert.equal(ringOnly.frontLedCount,12); assert.equal(ringOnly.frontLedLogoDataPin,-1);
  for (const key of ['frontLedRingCount','frontLedLogoCount']) for (const n of ['', '-1','1.5','64']) {
    assert.ok(policy.validate(policy.fromForm({...form,[key]:n}),cap));
  }
  assert.equal(policy.validate(policy.fromForm({...form,frontLedRingCount:'61'}),cap),'');
  assert.equal(policy.validate({...data,frontLedLogoDataPin:-1},cap),'');
});
test('separate outputs keep independent buffers and only refresh a changed group', () => {
  for (const n of [1,3,52]) {
    const h=harness('neopixel',12+n,n), c=h.context;
    Object.assign(c.requestedFrame,{logoCount:n,logoColor:[7,13,35]});
    c.config.frontLedVolumeEnabled=true;
    h.request(100,120,140); h.flush();
    assert.deepEqual(h.writes.map(w=>[w.pin,w.data.length]),[[47,289],[42,24*n+1]]);
    for (const p of decodedPixels(h.writes[1].data,n)) assert.deepEqual(p,[13,7,35]);
    const original = structuredClone(c.logoOutput.buffer);
    c.completed=true; c.volumeCue.volume=50; c.volumeCue.value=255;
    h.request(100,120,140); h.flush();
    assert.deepEqual(h.writes.map(w=>w.pin),[47,42,47]);
    assert.equal(decodedPixels(h.writes.at(-1).data,12).filter(p=>p[0]!==0).length,6);
    c.requestedFrame.logoColor=[20,0,1]; h.request(100,120,140); h.flush();
    assert.deepEqual(structuredClone(c.logoOutput.buffer),original);
    c.logoCompleted=true; h.flush();
    assert.deepEqual(h.writes.map(w=>w.pin),[47,42,47,42]);
    for(const p of decodedPixels(h.writes.at(-1).data,n)) assert.deepEqual(p,[0,20,1]);
    c.completed=true; c.logoCompleted=true; c.volumeCue.value=0; h.request(100,120,140); h.flush();
    assert.deepEqual(h.writes.map(w=>w.pin),[47,42,47,42,47]);
    c.completed=true; c.displayOff=true; c.requestedFrame.logoColor=[1,2,3]; h.request(0,0,0); h.flush();
    for(const p of decodedPixels(h.writes.at(-2).data,12)) assert.deepEqual(p,[0,0,0]);
    for(const p of decodedPixels(h.writes.at(-1).data,n)) assert.deepEqual(p,[2,1,3]);
  }
});
test('shared RMT frames keep the logo steady through wrap, reverse, fade and standby', () => {
  for (const logoCount of [1, 3]) for (const reverse of [false, true]) {
    const count = 12 + logoCount, h = harness('neopixel', count), c = h.context;
    Object.assign(c.config, { frontLedVolumeEnabled: true, frontLedStartPixel: 12, frontLedReverse: reverse });
    Object.assign(c.requestedFrame, { logoCount, logoColor: [100, 120, 140] });
    for (const [volume, weight] of [[0, 255], [50, 255], [100, 255], [35, 127], [35, 0]]) {
      c.volumeCue.volume = volume; c.volumeCue.value = weight;
      c.completed = true; h.request(100, 120, 140); h.flush();
      const pixels = decodedPixels(h.writes.at(-1).data, count);
      const expected = policy.preview(12, 12, reverse, volume).map(item =>
        [120,100,140].map(channel => item.lit ? channel : Math.round(channel * (255-weight)/255)));
      assert.deepEqual(pixels.slice(0,12), expected);
      for (const p of pixels.slice(12)) assert.deepEqual(p, [120,100,140]);
    }
    c.displayOff = true;
    for (const rgb of [[2,5,9], [0,0,0]]) {
      c.completed = true; c.requestedFrame.logoColor = rgb; h.request(0,0,0); h.flush();
      const pixels = decodedPixels(h.writes.at(-1).data, count);
      for (const p of pixels.slice(0,12)) assert.deepEqual(p, [0,0,0]);
      for (const p of pixels.slice(12)) assert.deepEqual(p, [rgb[1],rgb[0],rgb[2]]);
    }
    assert.equal(h.writes.length, 7);
  }
});
test('volume frames use the selected start and direction and restore the ambient frame', () => {
  for (const reverse of [false, true]) {
    const h = harness('neopixel', 8), c = h.context;
    Object.assign(c.config, { frontLedVolumeEnabled: true, frontLedStartPixel: 3, frontLedReverse: reverse });
    c.volumeCue.volume = 50; c.volumeCue.value = 255;
    h.request(100, 120, 140); h.flush();
    const expected = policy.preview(8, 3, reverse).map(item => item.lit ? [120, 100, 140] : [0, 0, 0]);
    assert.deepEqual(decodedPixels(h.writes[0].data, 8), expected);
    const buffer = structuredClone(c.pixelSymbols);
    c.volumeCue.value = 0; h.request(100, 120, 140); h.flush();
    assert.deepEqual(structuredClone(c.pixelSymbols), buffer); // In-flight frame is not overwritten.
    c.completed = true; h.flush();
    assert.deepEqual(decodedPixels(h.writes[1].data, 8), Array.from({ length: 8 }, () => [120, 100, 140]));
    c.completed = true; h.flush(); h.request(100, 120, 140); h.flush();
    assert.equal(h.writes.length, 2);
  }
});
test('LCD sleep, wake, independent colors and master switch use the same main-loop frame', () => {
  const h = harness('neopixel', 15), c = h.context;
  const red = {r:255,g:0,b:0}, blue = {r:0,g:0,b:255}, green = {r:0,g:255,b:0};
  c.activeHardware.logoCount = 3;
  Object.assign(c.config, { revision:()=>1, frontLedUseTheme:true, theme:red, frontLedColor:green,
    frontLedRingEnabled:true, frontLedBrightness:80, frontLedStandby:{mode:'display',color:green,brightness:10},
    frontLedLogo:{mode:'sync',color:blue,brightness:100},
    frontLedLogoStandby:{mode:'custom',color:blue,brightness:12} });
  Object.assign(c, { displayStandby:false, lastVolumeCheckMs:0, requestedDisplay:{value:'active',
    load(){return this.value;},store(v){this.value=v;}}, DisplayMode:{Active:'active',Standby:'standby',Off:'off'},
    LightMode:{Sync:'sync',Theme:'theme',Custom:'custom',Display:'display'}, scaled:(v,b)=>Math.trunc(v*b/255),
    parseHexColor:v=>v, configThemeRgb:cfg=>cfg.theme, writeFrontLed:c.request });
  const logo = body('constexpr Color lightColor(', nativePolicy).replaceAll('LightMode::','LightMode.')
    .replaceAll('return {};','return [0,0,0];').replace('const Color rgb','const rgb')
    .replace('return {scaled','return [scaled').replace('brightness)};', 'brightness)];');
  const apply = body('void StatusLed::applyConfig()').replace('AppConfig& config = AppConfig::instance()', 'const config = AppConfig.instance()')
    .replaceAll('const LedRgb ','const ').replace('uint8_t brightness','let brightness').replace('using FrontLedPolicy::scaled;', '')
    .replace('FrontLedPolicy::Color base{','let base = [').replace('brightness)};', 'brightness)];')
    .replaceAll('const bool ','const ').replaceAll('const auto& ','const ')
    .replaceAll('FrontLedPolicy::','').replace('Type::','Type.').replace('LightMode::','LightMode.')
    .replace(/\{(theme|custom)\.r, \1\.g, \1\.b\}/g,'[$1.r,$1.g,$1.b]');
  const modeCode = source => source.replaceAll('DisplayMode::','DisplayMode.').replace(/,?\s*std::memory_order_relaxed/g,'');
  const update = modeCode(body('void StatusLed::setDisplayBacklight('));
  const loop = modeCode(body('void StatusLed::loop()')).replace('const DisplayMode mode','const mode')
    .replace('const uint32_t now','const now').replace('uint32_t(now - lastVolumeCheckMs)','(now - lastVolumeCheckMs)')
    .replace('const auto& config = AppConfig::instance()', 'const config = AppConfig.instance()')
    .replace('uint8_t volume','let volume').replace('PlayerState::','PlayerState.');
  vm.runInContext('function lightColor(enabled,mode,ringBase,theme,custom,brightness)'+logo+
    '\nfunction applyConfig()'+apply+'\nfunction update(standby,screenOff)'+update+'\nfunction loop()'+loop,c);
  const check = (ring, light) => {
    c.completed=true; c.now+=30; c.loop();
    const frame = decodedPixels(h.writes.at(-1).data,15);
    for (const p of frame.slice(0,12)) assert.deepEqual(p,ring);
    for (const p of frame.slice(12)) assert.deepEqual(p,light);
  };
  c.applyConfig(); check([0,80,0],[0,80,0]);
  c.update(true,false); assert.equal(c.displayStandby,false); // LCD task only publishes.
  check([0,10,0],[0,0,12]);
  c.update(false,true); check([0,0,0],[0,0,12]);
  c.config.frontLedLogoStandby.mode='sync'; c.applyConfig(); check([0,0,0],[0,0,0]);
  // Blank display, then standby clock. Only "display" depends on that distinction.
  for (const [mode,ring] of [['custom',[10,0,0]], ['theme',[0,10,0]], ['sync',[0,80,0]], ['off',[0,0,0]]]) {
    c.config.frontLedStandby.mode=mode; c.applyConfig(); check(ring,ring);
    c.update(true,false); check(ring,ring);
    c.update(false,true); check(ring,ring);
  }
  c.config.frontLedStandby.mode='custom'; c.config.frontLedRingEnabled=false;
  c.config.frontLedLogoStandby.mode='custom'; c.applyConfig(); check([10,0,0],[0,0,12]);
  c.config.frontLedEnabled=false; c.applyConfig(); check([0,0,0],[0,0,0]);
  c.config.frontLedEnabled=true; c.update(false,false); check([0,0,0],[0,0,0]);
  c.config.frontLedRingEnabled=true; c.applyConfig();
  c.update(false,false); check([0,80,0],[0,80,0]);
  c.config.frontLedUseTheme=false; c.applyConfig(); check([80,0,0],[80,0,0]);
  c.config.frontLedLogo.mode='theme'; c.applyConfig(); check([80,0,0],[0,100,0]);
  c.config.theme=blue; c.applyConfig(); check([80,0,0],[0,0,100]);
  c.config.frontLedEnabled=false; c.applyConfig(); check([0,0,0],[0,0,0]);
});
test('standby previews follow the steady ring and retain a separate custom logo', () => {
  const active = policy.lightPreview(true,'custom','#102030',80);
  const off = policy.lightPreview(true,'display','',20,active,true);
  assert.equal(off.brightness,0);
  assert.equal(policy.lightPreview(true,'sync','',30,off,true).brightness,0);
  assert.equal(policy.lightPreview(true,'sync','',0,active,true),active);
  const dim = policy.lightPreview(true,'display','',20,active,false);
  assert.equal(dim.color,active.color); assert.equal(dim.brightness,20);
  const custom = policy.lightPreview(true,'custom','#789abc',18,off,true);
  assert.equal(custom.color,'#789abc'); assert.equal(custom.brightness,18);
  assert.equal(policy.lightPreview(true,'sync','',3,custom,true),custom);
  assert.equal(policy.lightPreview(false,'custom','#789abc',18,active,true).brightness,0);
  assert.equal(policy.lightPreview(true,'off','',12,active,false).brightness,0);
});
test('continuous volume tracks the first sample, stays lit, respects mute and releases the ring in standby', () => {
  const h=harness('neopixel',13), c=h.context;
  Object.assign(c.config,{frontLedVolumeEnabled:true,frontLedVolumeAlways:true,frontLedStartPixel:2,frontLedReverse:true});
  Object.assign(c.requestedFrame,{logoCount:1,logoColor:[9,17,30]});
  const frame=(lit,volume,known=true)=>{
    Object.assign(c.volumeCue,{volume,known});
    c.now+=6000;c.completed=true;h.request(20,50,80);h.flush();
    const data=decodedPixels(h.writes.at(-1).data,13);
    assert.deepEqual(data.pop(),[17,9,30]);
    assert.equal(data.filter(p=>p[0]!==0).length,lit);
    return data;
  };
  frame(0,100,false);
  const half=frame(6,50);
  assert.deepEqual(half.map(p=>!!p[0]),policy.preview(12,2,true,50).map(p=>p.lit));
  const writes=h.writes.length;
  frame(6,50);assert.equal(h.writes.length,writes);
  frame(12,100);frame(0,0);
  c.displayStandby=true;frame(12,25);
  c.displayStandby=false;c.displayOff=true;frame(12,25);
  c.displayOff=false;frame(3,25);
  c.config.frontLedVolumeAlways=false;frame(12,25);
  c.config.frontLedVolumeAlways=true;c.config.frontLedVolumeEnabled=false;frame(12,25);
});
test('single LED volume is proportional; off and disabled feedback cancel the cue', () => {
  const h = harness('pwm'), c = h.context;
  c.config.frontLedVolumeEnabled = true; c.volumeCue.volume = 50; c.volumeCue.value = 255;
  h.request(100, 120, 140); h.flush();
  assert.deepEqual(h.writes.map(w => w.value), [50, 60, 70]);
  c.config.frontLedVolumeEnabled = false; h.request(100, 120, 140); h.flush();
  assert.deepEqual(h.writes.slice(-3).map(w => w.value), [100, 120, 140]);
  c.config.frontLedVolumeEnabled = true; c.volumeCue.value = 255; c.displayOff = true;
  h.request(0, 0, 0); h.flush();
  assert.deepEqual(h.writes.slice(-3).map(w => w.value), [0, 0, 0]);
  assert.equal(c.volumeCue.value, 0);
});
test('browser mapping covers every pixel once without changing the LED count', () => {
  for (let count = 1; count <= 64; count++) for (const start of [1, count]) for (const reverse of [false, true]) {
    for (const volume of [0, 1, 50, 100]) {
      const p = policy.preview(count, start, reverse, volume);
      assert.equal(p.length, count); assert.equal(p.filter(x => x.first).length, 1);
      assert.ok(p[start - 1].first); assert.equal(p.filter(x => x.lit).length, Math.ceil(count * volume / 100));
    }
  }
});
test('volume observation never copies metadata, allocates memory, or waits for the player mutex', () => {
  const getter = body('bool PlayerState::tryVolume(', read('src/state/player_state.cpp'));
  assert.match(getter, /xSemaphoreTakeRecursive\(mutex, 0\)/);
  assert.doesNotMatch(getter.replace(/\/\/[^\n]*/g, ''), /snapshot|String|malloc|ensure|portMAX_DELAY/);
  const loop = body('void StatusLed::loop()');
  assert.ok(loop.indexOf('config.frontLedVolumeEnabled && config.frontLedEnabled') < loop.indexOf('tryVolume'));
  assert.doesNotMatch(loop, /snapshot|delay\(|xTaskCreate|malloc/);
});
