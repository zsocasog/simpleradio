const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const test = require("node:test");
const vm = require("node:vm");

const root = path.resolve(__dirname, "../..");
const app = fs.readFileSync(path.join(root, "data/app.js"), "utf8");
const sync = app.match(/function syncDisplayFooterMode\(\) \{[\s\S]*?\n\}/)[0];

function visibility(mode) {
  const hidden = {};
  const fields = { displayFooterMode: { value: mode } };
  for (const id of ["displayVuStyleField"]) {
    fields[id] = { classList: { toggle: (name, enabled) => { hidden[id] = enabled; } } };
  }
  vm.runInNewContext(sync + "\nsyncDisplayFooterMode();", { $: (id) => fields[id] });
  return hidden;
}

test("spectrum is a separate footer option, not an existing VU style", () => {
  const html = fs.readFileSync(path.join(root, "data/index.html"), "utf8");
  const footer = html.match(/<select id="displayFooterMode"[\s\S]*?<\/select>/)[0];
  const styles = html.match(/<select id="displayVuStyle"[\s\S]*?<\/select>/)[0];
  assert.match(footer, /value="spectrum"/);
  for (const style of ["bars", "symmetric", "classic"]) assert.match(styles, new RegExp(`value="${style}"`));
  assert.doesNotMatch(styles, /value="spectrum"/);
});

test("spectrum hides the VU style control", () => {
  assert.deepEqual(visibility("spectrum"), { displayVuStyleField: true });
});

test("the controls option follows touch detection and preserves a saved choice after a display swap", () => {
  for (const [available, mode, hidden] of [[true, "off", false], [false, "off", true], [false, "controls", false]]) {
    const option = {}, select = { value: mode };
    vm.runInNewContext(sync + "\nsyncDisplayFooterMode();", {
      hardwareCapabilities: {touchControls: available},
      $: id => ({displayFooterMode:select, displayFooterControls:option})[id]
    });
    assert.equal(option.disabled, !available); assert.equal(option.hidden, hidden); assert.equal(select.value,mode);
  }
});

test("existing VU controls stay visible", () => {
  assert.deepEqual(visibility("vu"), { displayVuStyleField: false });
});

test("non-audio footers hide the VU style control", () => {
  for (const mode of ["volume", "station", "datetime", "off"]) {
    assert.deepEqual(visibility(mode), { displayVuStyleField: true });
  }
});

test("all shipped language bundles contain the spectrum label", () => {
  for (const language of ["hu", "en", "template"]) {
    const bundle = fs.readFileSync(path.join(root, `data/i18n/${language}.js`), "utf8");
    assert.match(bundle, /"display\.footer\.spectrum":/);
  }
});

test("web asset cache keys and manifest match the single application version", () => {
  const html = fs.readFileSync(path.join(root, "data/index.html"), "utf8");
  const header = fs.readFileSync(path.join(root, "src/config/version.h"), "utf8");
  const version = header.match(/#define APP_VERSION "([^"]+)"/)[1];
  const manifest = JSON.parse(fs.readFileSync(path.join(root, "data/build-info.json"), "utf8"));
  assert.equal(manifest.webuiVersion, version);
  for (const asset of ["style.css", "i18n.js", "app.js"]) {
    assert.ok(html.includes(`${asset}?v=${encodeURIComponent(version)}`), `${asset} cache key must match WebUI`);
  }
});

test("spectrum uses the complete 24-column VU grid without widening the bars", () => {
  const display = fs.readFileSync(path.join(root, "src/display/display.cpp"), "utf8");
  const layout = display.match(/struct VuLayout \{[\s\S]*?\n\};/)[0];
  const current = display.match(/static VuLayout currentVuLayout\(\) \{[\s\S]*?\n\}/)[0];
  assert.match(layout, /barWidth = VU_BAR_W/);
  assert.match(layout, /barGap = VU_BAR_GAP/);
  assert.match(current, /spectrum \? DisplayVuStyle::Symmetric/);
  assert.match(current, /layout\.barCount = SpectrumMath::BAND_COUNT/);
  assert.doesNotMatch(current, /layout\.barWidth\s*=/);
  assert.doesNotMatch(current, /layout\.barGap\s*=/);
  assert.match(display, /VU_BAR_COUNT = 24/);
  assert.match(fs.readFileSync(path.join(root, "src/audio/spectrum_math.h"), "utf8"), /BAND_COUNT = 24/);
});

test("analyzer sleeps until PCM arrives and retains the fractional display envelope", () => {
  const analyzer = fs.readFileSync(path.join(root, "src/audio/audio_spectrum.cpp"), "utf8");
  const display = fs.readFileSync(path.join(root, "src/display/display.cpp"), "utf8");
  assert.match(analyzer, /ulTaskNotifyTake\(pdTRUE, active \? pdMS_TO_TICKS\(1000\) : portMAX_DELAY\)/);
  assert.match(analyzer, /if \(ready && task_\) xTaskNotifyGive\(task_\)/);
  assert.match(display, /std::array<float, SpectrumMath::BAND_COUNT> spectrumEnvelope/);
  assert.match(display, /SpectrumDynamics::smoothRhythmLevel\(spectrumEnvelope\[i\], level, elapsedMs\)/);
});

test("FFT is below audio priority but not idle, and self-tests the linked backend", () => {
  const analyzer = fs.readFileSync(path.join(root, "src/audio/audio_spectrum.cpp"), "utf8");
  assert.match(analyzer, /SPECTRUM_TASK_PRIORITY = 1/);
  assert.match(analyzer, /if \(!fftSelfTest\(\)\)/);
  assert.match(analyzer, /SpectrumMath::cachedBandPowers\(work_, \*bandPlan_, windowEnergy_\)/);
  assert.doesNotMatch(analyzer, /meanBandPower|weights\[band\]/);
  assert.match(analyzer, /void AudioSpectrum::reportDiagnostics\(\)/);
});

test("drawing stalls do not clear the envelope, and the fixed display preserves spectral contrast", () => {
  const display = fs.readFileSync(path.join(root, "src/display/display.cpp"), "utf8");
  const update = display.match(/static bool updateSpectrumBars\(bool playing, AudioSpectrumSnapshot& spectrum\) \{[\s\S]*?\n\}/)[0];
  assert.doesNotMatch(update, /spectrumEnvelope\.fill\(0\)/);
  assert.match(update, /SpectrumMath::usableFrame/);
  assert.match(update, /SpectrumDynamics::bandDisplayLevel\(spectrum.bandDb\[i\], i\)/);
  assert.match(update, /steadyLevel\(fresh \? spectrumRhythm\[i\].previousLevel : 0\) \+ spectrumRhythm\[i\].accent/);
  assert.match(update, /rhythmicDisplayLevel\(spectrumEnvelope\[i\], 0\)/);
  assert.doesNotMatch(update, /spectrumLevelTracker|gainDb/);
  assert.doesNotMatch(update, /log10f\(sensitivity/);
  assert.doesNotMatch(update, /spectrum\.bands\[i\] \* sensitivity/);
  const visibility = display.match(/static void setSpectrumDisplayVisibility\(bool visible\) \{[\s\S]*?\n\}/)[0];
  assert.match(visibility, /spectrumDisplayVisible != visible/);
  assert.match(visibility, /clearVuBars\(\)/);
});

test("the spectrum selector uses the same short name as the LCD in every shipped language", () => {
  const html = fs.readFileSync(path.join(root, "data/index.html"), "utf8");
  assert.match(html, /value="spectrum" data-i18n="display\.footer\.spectrum">Spektrum</);
  for (const language of ["hu", "en", "template"]) {
    const bundle = fs.readFileSync(path.join(root, `data/i18n/${language}.js`), "utf8");
    const lcdName = bundle.match(/"TOUCH_SPECTRUM": "([^"]+)"/)[1];
    assert.equal(bundle.match(/"display\.footer\.spectrum": "([^"]+)"/)[1], lcdName);
  }
});

test("stop releases spectrum while still clearing the conventional VU immediately", () => {
  const display = fs.readFileSync(path.join(root, "src/display/display.cpp"), "utf8");
  const render = display.match(/void Display::renderAudioMeterFrame\(bool force\) \{[\s\S]*?\n\}/)[0];
  assert.match(render, /if \(!lastModel.playing && !spectrum\) \{[\s\S]*?if \(vuRendered \|\| vuBarsHaveSignal\(\) \|\| force\)/);
  assert.match(render, /setSpectrumDisplayVisibility\(visible && spectrum\)/);
  assert.doesNotMatch(render, /setSpectrumDisplayVisibility\([^;]*lastModel.playing/);
  assert.match(render, /updateSpectrumBars\(lastModel.playing, measurement\)/);
  assert.match(render, /const bool releaseFinished = spectrum && !lastModel.playing && !vuBarsHaveSignal\(\) && vuRendered/);
  assert.match(render, /drawVuMeter\(lastModel, force\)/);
  const draw = display.match(/static void drawVuMeter\(const DisplayModel& m, bool forceFull = false\) \{[\s\S]*?\n\}/)[0];
  assert.match(display, /layout\.styleKey = spectrum \? VuLayout::SpectrumKey :/);
  assert.match(draw, /const bool spectrum = layout\.styleKey == VuLayout::SpectrumKey;\s*const bool spectrumRelease = spectrum && vuBarsHaveSignal\(\)/);
  assert.match(draw, /if \(!m.playing && !spectrumRelease\) \{\s*clearVuBars\(\);\s*if \(vuRendered \|\| forceFull\) \{\s*clearRenderedVuArea\(layout\);/);
  assert.doesNotMatch(draw, /!m.playing && !vuBarsHaveSignal/);
  assert.match(display, /\(audioFooterMode\(\) \|\| currentFooterMode == DisplayFooterMode::Controls\) && previous.playing != m.playing/);
});

test("spectrum has no shaped VU contour or minimum-height idle bars", () => {
  const display = fs.readFileSync(path.join(root, "src/display/display.cpp"), "utf8");
  const update = display.match(/static bool updateSpectrumBars\(bool playing, AudioSpectrumSnapshot& spectrum\) \{[\s\S]*?\n\}/)[0];
  assert.doesNotMatch(update, /shapedVuHeight|classicVuHeight|VU_MIN_H|kVuShape|triWave/);
});

test("production stop branch lets spectrum decay and erases its final zero frame", () => {
  const display = fs.readFileSync(path.join(root, "src/display/display.cpp"), "utf8");
  function branch(source, condition) {
    const start = source.indexOf(condition);
    assert.ok(start >= 0);
    let nesting = 0;
    for (let i = source.indexOf("{", start); i < source.length; ++i) {
      if (source[i] === "{") ++nesting;
      if (source[i] === "}" && --nesting === 0) return source.slice(start, i + 1);
    }
    throw new Error("unclosed production branch");
  }
  const draw = display.match(/static void drawVuMeter\(const DisplayModel& m, bool forceFull = false\) \{[\s\S]*?\n\}/)[0];
  const render = display.match(/void Display::renderAudioMeterFrame\(bool force\) \{[\s\S]*?\n\}/)[0];
  // These two production branches are also valid JavaScript. Execute them with
  // a mock LCD, rather than duplicating the stop conditions in the test.
  const drawStop = branch(draw, "if (!m.playing && !spectrumRelease)");
  const renderStop = branch(render, "if (!lastModel.playing && !spectrum)");
  for (const spectrum of [false, true]) {
    const result = vm.runInNewContext(`
      let vuRendered = true, signal = true, erasures = 0;
      const lastModel = { playing: false }, force = false, spectrum = ${spectrum};
      function vuBarsHaveSignal() { return signal; }
      function clearVuBars() { signal = false; }
      function clearRenderedVuArea() { vuRendered = false; ++erasures; }
      function drawVuMeter(m, forceFull = false) {
        const layout = {}, spectrumRelease = spectrum && vuBarsHaveSignal(); ${drawStop}
      }
      function renderFrame() { ${renderStop} }
      renderFrame();
      const beforeRelease = { erasures, signal };
      // A paused spectrum may redraw its retained frame, not erase it.
      drawVuMeter(lastModel);
      const redrawErasures = erasures;
      signal = false;
      drawVuMeter(lastModel); drawVuMeter(lastModel);
      ({ erasures, signal, vuRendered, beforeRelease, redrawErasures });
    `);
    assert.equal(result.beforeRelease.signal, spectrum);
    assert.equal(result.beforeRelease.erasures, spectrum ? 0 : 1);
    assert.equal(result.redrawErasures, spectrum ? 0 : 1);
    assert.equal(result.erasures, 1);
    assert.equal(result.signal, false);
    assert.equal(result.vuRendered, false);
  }
});

test("VU preserves each channel's short peaks until the next LCD frame and drops stale peaks", () => {
  const source = fs.readFileSync(path.join(root, "src/audio/audio_meter.cpp"), "utf8");
  const update = source.match(/void AudioMeter::update\([^]*?\n\}/)[0];
  const take = source.match(/AudioMeterSnapshot AudioMeter::takeFrame\(\)[^]*?\n\}/)[0];
  const code = (update + "\n" + take)
    .replace("void AudioMeter::update(uint16_t vuLevel, bool isActive)", "function update(vuLevel,isActive)")
    .replace("AudioMeterSnapshot AudioMeter::takeFrame()", "function take()")
    .replace("AudioMeterSnapshot out;", "const out={};")
    .replaceAll("static_cast<uint8_t>", "").replace("unsigned long now", "const now")
    .replace("const bool recent", "const recent")
    .replace(/port(?:ENTER|EXIT)_CRITICAL\(&meterMux\);/g, "");
  const c = vm.createContext({t:100, millis:()=>c.t, peakStartMs:0,peakL:0,peakR:0});
  vm.runInContext(code,c);
  const levels = () => { const m=c.take(); return [m.left,m.right,m.active]; };
  c.update(101 | (3<<8),true);
  c.t+=7; c.update(4 | (96<<8),true);
  c.t+=6; c.update(2 | (1<<8),true);
  assert.deepEqual(levels(),[101,96,true]);
  assert.deepEqual(levels(),[2,1,true]);
  c.t+=6; c.update(95,true);
  c.t+=4; c.update(12,true);
  c.t+=60; assert.deepEqual(levels(),[12,0,true]);
  c.update(90,true); c.update(0,false);
  assert.deepEqual(levels(),[0,0,false]);
});

test("linked DSP self-test covers the actual window, DC removal and RMS calibration", () => {
  const analyzer = fs.readFileSync(path.join(root, "src/audio/audio_spectrum.cpp"), "utf8");
  const selfTest = analyzer.match(/bool AudioSpectrum::fftSelfTest\(\) \{[\s\S]*?\n\}/)[0];
  assert.match(selfTest, /SpectrumMath::prepareFrame/);
  assert.match(selfTest, /SpectrumMath::bandPowers/);
  assert.match(selfTest, /rmsLeft = 0.0625f, rmsRight = 0.015625f/);
  assert.match(selfTest, /std::fill_n\(frames_\[0\].samples, SpectrumMath::POINT_COUNT \* 2, 12000 << 16\)/);
  assert.match(selfTest, /powerDb\(quiet\[leftBand\], -40\)/);
  assert.match(selfTest, /powerDb\(0, -60\) == SpectrumMath::SILENCE_DB/);
  assert.match(analyzer, /result.bandDb\[band\] = db/);
  assert.doesNotMatch(analyzer, /result.bandDb\[band\].*levelFromDb/);
});

test("FFT sees post-EQ samples without truncating quiet Q31 audio or changing playback", () => {
  const meter = fs.readFileSync(path.join(root, "src/audio/audio_meter.cpp"), "utf8");
  const raw = meter.match(/void audio_process_raw_samples\([^]*?\n\}/)[0];
  assert.doesNotMatch(raw, /AudioSpectrum/);
  assert.doesNotMatch(meter, /void audio_process_i2s/);
  const output = fs.readFileSync(path.join(root, "src/audio/audio_output.cpp"), "utf8");
  assert.match(output, /spectrum.capture\(pcm\[index\], stamp.frames, stamp.firstFrame, stamp.endedMs/);
  assert.match(output, /callbacks.on_sent = onSent/);
  assert.doesNotMatch(output, /i2s_channel_write|\*continueI2S\s*=/);
  const analyzer = fs.readFileSync(path.join(root, "src/audio/audio_spectrum.cpp"), "utf8");
  const capture = analyzer.match(/void AudioSpectrum::capture\([^]*?\n\}/)[0];
  assert.match(capture, /memcpy\(frames_\[index\].samples \+ start \* 2/);
  assert.doesNotMatch(capture, />> 16|log10|sqrt|malloc|Serial/);
  assert.match(capture, /SpectrumCapture::windowHop/);
  assert.match(analyzer, /copy-max=%luus near-clip=%lu/);
  assert.match(analyzer, /bands-dB low->high/);
  const player = fs.readFileSync(path.join(root, "src/audio/audio_player.cpp"), "utf8");
  assert.match(player, /VolumeMath::gainDb\(state.volume, curve\)/);
  assert.doesNotMatch(player, /audio.setOutputSampleRate\(/); // Tap rate remains SR_ORIGIN.
});
