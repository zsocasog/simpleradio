(function (root) {
  "use strict";
  const defaults = { frontLedType: "none", frontLedCount: 1, frontLedLogoCount: 0, frontLedDataPin: -1, frontLedLogoDataPin: -1, frontLedRedPin: 40, frontLedGreenPin: 39, frontLedBluePin: 41, frontLedInverted: false, frontLedOrder: "GRB" };
  const keys = Object.keys(defaults);
  const orders = ["RGB", "RBG", "GRB", "GBR", "BRG", "BGR"];
  const normalized = value => Object.fromEntries(keys.map(key => [key, key === "frontLedInverted" ? !!value[key] : typeof defaults[key] === "number" ? Number(value[key] ?? defaults[key]) : String(value[key] ?? defaults[key])]));
  const ringCount = value => value.frontLedCount - (value.frontLedLogoCount ?? 0);
  // The API and older radios store the total. The form always shows the two actual counts.
  function fromForm(value) {
    const data = normalized(value);
    data.frontLedLogoCount = value.frontLedLogoCount === "" ? NaN : Number(value.frontLedLogoCount);
    data.frontLedCount = Number(value.frontLedRingCount) + data.frontLedLogoCount;
    if (!data.frontLedLogoCount) data.frontLedLogoDataPin = -1;
    return data;
  }
  const same = (a, b) => keys.every(key => a[key] === b[key]);
  function preview(count, start, reverse, volume = 50) {
    count = Math.max(1, Math.min(64, Math.trunc(Number(count) || 1)));
    const first = (Math.max(1, Math.trunc(Number(start) || 1)) - 1) % count;
    const filled = Math.ceil(count * Math.max(0, Math.min(100, Number(volume) || 0)) / 100);
    return Array.from({ length: count }, (_, physical) => ({
      first: physical === first,
      lit: (reverse ? (first + count - physical) % count : (physical + count - first) % count) < filled
    }));
  }
  // Match the firmware's steady frame, before the ring's temporary volume cue.
  function lightPreview(enabled, mode, color, brightness, source, blank) {
    const off = { mode: "off", color: "var(--muted)", brightness: 0 };
    if (!enabled || mode === "off") return off;
    if (mode === "sync") return source;
    if (mode === "display" && (blank || source.mode === "off")) return off;
    const rgb = mode === "display" ? source.color : mode === "custom" ? color : "var(--led-accent, var(--lcd-accent))";
    return { mode, color: rgb, brightness: Number(brightness) };
  }
  function validate(value, hardware) {
    if (!["none", "pwm", "neopixel"].includes(value.frontLedType) || !orders.includes(value.frontLedOrder)) return "invalid";
    if (!Number.isInteger(value.frontLedCount) || value.frontLedCount < 1 || value.frontLedCount > Number(hardware.maxCount || 64)) return "countError";
    if (!Number.isInteger(value.frontLedLogoCount ?? 0) || value.frontLedLogoCount < 0 || ringCount(value) < 1) return "logoError";
    const pin = key => Number.isInteger(value[key]) && (hardware.pins || []).includes(value[key]);
    if (value.frontLedType === "neopixel" && !pin("frontLedDataPin")) return "pinError";
    if (value.frontLedType === "neopixel" && (value.frontLedLogoDataPin ?? -1) !== -1) {
      if (!hardware.separateLogoPin || !value.frontLedLogoCount || !pin("frontLedLogoDataPin")) return "pinError";
      if (value.frontLedLogoDataPin === value.frontLedDataPin) return "sharedPinError";
    }
    if (value.frontLedType === "pwm") {
      const channels = ["frontLedRedPin", "frontLedGreenPin", "frontLedBluePin"];
      if (!channels.every(pin)) return "pinError";
      if (new Set(channels.map(key => value[key])).size !== 3) return "duplicatePins";
    }
    return "";
  }
  if (typeof module === "object" && module.exports) module.exports = { keys, defaults, normalized, same, validate, preview, lightPreview, ringCount, fromForm };
  if (!root.document) return;
  const $ = id => root.document.getElementById(id);
  const field = key => $(key === "frontLedCount" ? "frontLedRingCount" : key);
  const tr = (key, vars) => root.srT ? root.srT("led." + key, key, vars) : key;
  let cap = {}, saved = normalized(defaults), active = normalized(defaults), dirty = false, saving = false, initialized = false;
  let volumeConfig = {};
  function continuousVolume() {
    return cap.continuousVolume && $("frontLedVolumeEnabled").checked && $("frontLedVolumeAlways").checked;
  }
  function liveVolume() {
    const volume = root.SRUI?.lastPlayer?.volume;
    return continuousVolume() && Number.isFinite(volume) ? Math.min(100, Math.max(0, volume)) : null;
  }
  function volumePreview() {
    const strip = volumeConfig.frontLedType === "neopixel";
    const count = Math.max(1, Math.min(64, ringCount(saved) || 1));
    const panel = $("frontLedVolumeControls");
    panel.classList.toggle("hidden", !cap.volumeCue || !$("frontLedPower").checked || (cap.runtimeConfig && volumeConfig.frontLedType === "none"));
    const enabled = !!$("frontLedVolumeEnabled").checked;
    root.document.querySelectorAll("[data-led-volume-geometry]").forEach(row => row.classList.toggle("hidden", !strip || !enabled));
    $("frontLedVolumeModeRow").classList.toggle("hidden", !enabled || !cap.continuousVolume);
    const multiple = strip && count > 1;
    $("frontLedVolumeHelp").hidden = !enabled;
    $("frontLedVolumeHelp").textContent = tr(continuousVolume()
      ? (multiple ? "volumeAlwaysStrip" : "volumeAlwaysSingle")
      : (multiple ? "volumeStripHelp" : "volumeSingleHelp"));
    const start = $("frontLedStartPixel");
    if (start.options.length !== count) {
      const selected = Math.max(1, Math.min(count, Number(volumeConfig.frontLedStartPixel) || 1));
      start.replaceChildren();
      for (let i = 1; i <= count; i++) { const option = root.document.createElement("option"); option.value = String(i); option.textContent = String(i); start.append(option); }
      start.value = String(selected);
    }
    const view = $("frontLedVolumePreview"); view.classList.toggle("hidden", !strip || !enabled);
    const label = $("frontLedVolumePreviewLabel");
    label.classList.toggle("hidden", !strip || !enabled);
    if (!strip || !enabled) return;
    const volume = liveVolume();
    label.textContent = volume === null ? tr("volumePreview") : tr("volumeLive", { volume });
    if (view.childElementCount !== count) {
      view.replaceChildren();
      for (let i = 0; i < count; i++) view.append(root.document.createElement("i"));
    }
    preview(count, start.value, $("frontLedReverse").checked, volume ?? 50).forEach((item, i) => {
      view.children[i].classList.toggle("is-lit", item.lit);
      view.children[i].classList.toggle("is-first", item.first);
    });
  }
  function ringSample(sample, count) {
    if (sample.childElementCount === count) return;
    sample.replaceChildren();
    sample.style.setProperty("--dot-size", Math.min(5, 96 / count) + "px");
    for (let i = 0; i < count; i++) {
      const dot = root.document.createElement("i");
      dot.style.transform = "rotate(" + (360 * i / count) + "deg) translateY(-18px)";
      sample.append(dot);
    }
  }
  function lightControls() {
    const strip = saved.frontLedType === "neopixel";
    const logo = cap.logoLight && strip && saved.frontLedLogoCount > 0;
    $("frontLedZones").classList.toggle("hidden", cap.runtimeConfig ? saved.frontLedType === "none" : !cap.available);
    $("frontLedPanel").classList.toggle("has-logo-light", !!logo);
    $("frontLedLogoControls").classList.toggle("hidden", !logo);
    $("frontLedRingInfo").textContent = strip ? ringCount(saved) + " LED · GPIO " + saved.frontLedDataPin : "";
    if (logo) $("frontLedLogoInfo").textContent = saved.frontLedLogoCount + " LED · " +
      (saved.frontLedLogoDataPin >= 0 ? "GPIO " + saved.frontLedLogoDataPin : tr("afterRing"));

    const enabled = $("frontLedEnabled").checked && !$("frontLedEnabled").disabled;
    const blank = $("displayIdleMode").value === "blank";
    const count = strip ? Math.max(1, Math.min(64, ringCount(saved))) : 1;
    const independent = !!(cap.ringLight && volumeConfig.frontLedStandbyMode);
    function showSwitch(id, show) {
      const control = $(id);
      control.closest("label").hidden = !show;
      control.disabled = !enabled || !show;
    }
    function zone(prefix, source) {
      const mode = root.frontLedLightMode(prefix);
      const power = $(prefix + "Power"), color = $(prefix + "Color"), level = $(prefix + "Brightness");
      const canSwitch = independent || prefix.startsWith("frontLedLogo");
      power.parentElement.hidden = !canSwitch;
      power.disabled = !enabled || !canSwitch;
      if (prefix === "frontLedStandby") {
        showSwitch("frontLedStandbyDisplay", independent && power.checked);
        showSwitch("frontLedStandbySeparate", independent && power.checked && mode !== "display");
      } else if (prefix.startsWith("frontLedLogo")) {
        showSwitch(prefix + "Sync", power.checked);
      }
      const custom = mode === "custom";
      const ownColor = custom || mode === "theme";
      const adjustable = ownColor || (mode === "display" && !blank && source.mode !== "off");
      const palette = $(prefix + "Theme").closest(".led-color-source");
      palette.hidden = !ownColor;
      palette.style.setProperty("--led-custom", color.value);
      $(prefix + "Theme").disabled = $(prefix + "Custom").disabled = !enabled || !ownColor;
      color.disabled = $(prefix + "ColorText").disabled = !enabled || !custom;
      color.parentElement.hidden = !custom;
      level.disabled = !enabled || !adjustable;
      level.closest("label").hidden = !adjustable;
      const light = lightPreview(enabled, mode, color.value, level.value, source, blank);
      const sample = $(prefix + "Preview");
      if (sample.classList.contains("led-ring-sample")) ringSample(sample, count);
      sample.style.color = light.brightness ? light.color : "var(--muted)";
      // The logo and standby sync with the ambient light, never with the meter.
      let levelShown = light.brightness;
      if (prefix === "frontLed") {
        const volume = liveVolume();
        if (count === 1 && volume !== null) levelShown *= volume / 100;
        const dots = preview(count, $("frontLedStartPixel").value, $("frontLedReverse").checked, volume ?? 100);
        dots.forEach((dot, i) => sample.children[i].classList.toggle("is-unlit", !!levelShown && !dot.lit));
      }
      sample.style.opacity = levelShown ? Math.sqrt(levelShown / 255) : 0.22;
      sample.classList.toggle("is-off", !levelShown);
      return light;
    }
    const active = zone("frontLed");
    const standby = zone("frontLedStandby", active);
    if (logo) {
      zone("frontLedLogo", active);
      zone("frontLedLogoStandby", standby);
    }
    const note = $("frontLedStandbyNote");
    const mode = root.frontLedLightMode("frontLedStandby");
    if (!$("displayIdleEnabled").checked) note.textContent = tr("logoNoIdle");
    else if (mode === "display" && blank) note.textContent = tr("ringSleep");
    else if (mode === "display" || mode === "sync") {
      note.textContent = !$("frontLedPower").checked ? tr("ringBaseOff") :
        tr(mode === "sync" ? "ringSyncHelp" : "ringDim");
    } else note.textContent = "";
    note.hidden = !note.textContent;
  }
  function values() {
    const value = Object.fromEntries(keys.map(key => [field(key).id, field(key).value]));
    value.frontLedInverted = value.frontLedInverted === "1";
    if (value.frontLedType === "neopixel") return fromForm(value);
    return normalized({ ...value, frontLedCount: saved.frontLedCount, frontLedLogoCount: saved.frontLedLogoCount,
      frontLedLogoDataPin: saved.frontLedLogoDataPin, frontLedDataPin: saved.frontLedDataPin });
  }
  function write(value) {
    for (const key of keys) {
      const node = field(key);
      if (key === "frontLedCount") node.value = String(ringCount(value));
      else if (key === "frontLedInverted") node.value = value[key] ? "1" : "0";
      else if (key.endsWith("Pin") && !cap.pins?.includes(value[key])) node.value = "-1";
      else node.value = String(value[key]);
    }
  }
  function refresh(message = "", error = false) {
    if (!initialized) return;
    const value = values(), issue = validate(value, cap);
    $("frontLedSetup").classList.toggle("hidden", !cap.runtimeConfig);
    root.document.querySelectorAll("[data-led-type]").forEach(row => row.classList.toggle("hidden", row.dataset.ledType !== value.frontLedType));
    const canSplit = cap.logoLight && value.frontLedType === "neopixel";
    $("frontLedLogoWiring").classList.toggle("hidden", !canSplit);
    const logo = canSplit && value.frontLedLogoCount > 0;
    $("frontLedLogoRoute").classList.toggle("hidden", !logo || !cap.separateLogoPin);
    $("frontLedLogoWiringHelp").textContent = tr(!logo ? "logoNone" : cap.separateLogoPin ? "logoRouteHelp" : "logoChain");
    for (const option of $("frontLedLogoDataPin").options) {
      option.disabled = Number(option.value) >= 0 && Number(option.value) === value.frontLedDataPin;
    }
    for (const key of keys) field(key).disabled = saving || !cap.runtimeConfig;
    $("saveLedHardware").disabled = saving || !dirty || !!issue || !cap.runtimeConfig;
    $("cancelLedHardware").disabled = saving || !dirty;
    $("saveLedHardware").setAttribute("aria-busy", String(saving));
    const pending = !same(saved, active);
    $("rebootLedHardware").classList.toggle("hidden", !pending || dirty || saving);
    const status = $("frontLedSetupStatus");
    status.textContent = message || (dirty ? tr(issue || "unsaved") : pending ? tr("rebootRequired") : cap.ready === false ? tr("driverError", { reason: cap.error || "hardware" }) : value.frontLedType === "none" ? "" : tr("ready"));
    status.classList.toggle("needs-attention", dirty || pending || saving || !!message || cap.ready === false);
    status.classList.toggle("is-error", error || (dirty && !!issue) || cap.ready === false);
    if (cap.runtimeConfig) {
      $("frontLedPanel").classList.remove("is-hardware-unavailable");
      $("frontLedHardwareNotice").classList.add("hidden");
      const label = saved.frontLedType === "pwm" ? "RGB" : saved.frontLedType === "neopixel" ? "WS2812 · " + saved.frontLedCount : tr("none");
      $("frontLedHardwareBadge").textContent = saved.frontLedType === "neopixel" && saved.frontLedLogoCount
        ? tr("logoLayout", { ring: ringCount(saved), logo: saved.frontLedLogoCount }) : label;
      $("frontLedHardwareBadge").classList.toggle("is-unavailable", saved.frontLedType === "none");
    }
    volumePreview();
    lightControls();
  }
  async function save() {
    if (saving || !dirty || validate(values(), cap)) return;
    // Hardware is one explicit transaction. An ordinary color/brightness save
    // never includes this draft, even while a hardware form is being edited.
    if (configSaving || sliderGestures.size) { refresh(tr("wait")); return; }
    const submitted = values(); saving = true; refresh(tr("saving"));
    const action = { ...submitted, frontLedInverted: submitted.frontLedInverted ? "1" : "0" };
    if (!cap.logoLight) delete action.frontLedLogoCount;
    if (!cap.separateLogoPin) delete action.frontLedLogoDataPin;
    let ok = false;
    try { ok = await postConfig(action); } finally { saving = false; }
    if (ok) { saved = normalized(currentConfig); dirty = false; write(saved); refresh(); }
    else refresh(tr("saveError"), true);
  }
  function init() {
    if (initialized || !$("frontLedSetup")) return;
    initialized = true;
    const markDraft = () => { dirty = !same(values(), saved); refresh(); };
    for (const key of keys) field(key).addEventListener("input", markDraft);
    $("frontLedPanel").addEventListener("input", lightControls);
    for (const key of ["frontLedPower", "frontLedVolumeEnabled", "frontLedVolumeAlways", "frontLedStartPixel", "frontLedReverse"]) $(key).addEventListener("input", volumePreview);
    $("frontLedZones").addEventListener("change", event => {
      if (!event.target.matches('.led-logo-state input:is([type="checkbox"], [type="radio"])')) return;
      syncFrontLedControls();
      saveConfigNow();
    });
    $("saveLedHardware").addEventListener("click", save);
    $("cancelLedHardware").addEventListener("click", () => { dirty = false; write(saved); refresh(); });
    $("rebootLedHardware").addEventListener("click", () => requestSystemReboot());
  }
  root.SRLedSettings = {
    lightControls,
    volumeChanged() {
      if (!initialized || !continuousVolume()) return;
      volumePreview();
      lightControls();
    },
    hardware(hardware) {
      init(); cap = hardware || {};
      active = normalized({ frontLedType: cap.type, frontLedCount: cap.count, frontLedLogoCount: cap.logoCount, frontLedLogoDataPin: cap.logoDataPin, frontLedDataPin: cap.dataPin, frontLedRedPin: cap.redPin,
        frontLedGreenPin: cap.greenPin, frontLedBluePin: cap.bluePin, frontLedInverted: cap.inverted, frontLedOrder: cap.order });
      for (const key of keys.filter(key => key.endsWith("Pin"))) {
        const node = $(key); node.replaceChildren();
        const logoPin = key === "frontLedLogoDataPin";
        const empty = root.document.createElement("option"); empty.value = "-1"; empty.textContent = tr(logoPin ? "afterRing" : "choosePin"); node.append(empty);
        for (const pin of cap.pins || []) {
          // Old firmware advertised both onboard RGB pins as external outputs.
          if (!cap.separateLogoPin && (pin === 38 || pin === 48)) continue;
          const option = root.document.createElement("option"); option.value = String(pin);
          option.textContent = logoPin ? tr("separatePin", { pin }) : "GPIO " + pin;
          node.append(option);
        }
      }
      $("frontLedRingCount").max = String(cap.maxCount || 64);
      $("frontLedLogoCount").max = String((cap.maxCount || 64) - 1);
      write(saved); refresh();
    },
    configuration(config) {
      init();
      // Keep wiring out of the way once set up. A refresh must not close a draft.
      if (cap.runtimeConfig && !dirty && !saving &&
          (!volumeConfig.frontLedType || saved.frontLedType !== config.frontLedType))
        $("ledWiring").open = config.frontLedType === "none";
      saved = normalized(config); volumeConfig = config;
      if (!dirty && !saving) write(saved);
      refresh();
    }
  };
})(typeof window === "object" ? window : globalThis);
