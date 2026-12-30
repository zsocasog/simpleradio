const assert = require("node:assert/strict");
const { readFileSync } = require("node:fs");
const { join } = require("node:path");
const test = require("node:test");
const source = readFileSync(join(__dirname, "../../data/ui.js"), "utf8");
const body = source.match(/function localTabs\([^]*?\n  \}/)[0];

function setup(prefix, keys) {
  let strip, focused;
  const make = () => ({
    children: [], append(child) { this.children.push(child); },
    setAttribute(k, v) { this[k] = v; }, classList: { toggle() {} },
    addEventListener(k, action) { this[k] = action; }, focus() { focused = this; }
  });
  const links = Object.fromEntries(keys.map(key => ["shortcut-" + prefix + "Local-" + key, make()]));
  const localTabs = new Function("make", "button", "visible", "window", "id", body + "\nreturn localTabs;")(
    make, (title, icon, click) => ({ ...make(), click }), (el, yes) => { el.hidden = !yes; }, { scrollTo() {} },
    name => links[name]);
  const root = { querySelector: () => ({ after: el => { strip = el; } }) };
  const panels = Object.fromEntries(keys.map(k => [k, [k, { ...make(), id: k + "Pane" }]]));
  const api = localTabs(root, prefix, prefix, panels);
  const buttons = Object.fromEntries(keys.map((k, i) => [k, strip.children[i]]));
  function check(name) {
    for (const [k, b] of Object.entries(buttons)) {
      const panel = panels[k][1];
      assert.equal(b["aria-controls"], panel.id);
      assert.equal(panel["aria-labelledby"], b.id);
      assert.equal(links["shortcut-" + b.id].hidden, b.hidden);
      assert.equal(!panel.hidden, k === name);
      if (b.hidden) continue;
      assert.equal(b["aria-selected"], String(k === name));
      assert.equal(b.tabIndex, k === name ? 0 : -1);
    }
  }
  return { ...api, buttons, strip, check, press(from, key, to) {
    buttons[from].keydown({ key, preventDefault() {} });
    assert.equal(focused, buttons[to]); check(to);
  } };
}

test("control tabs retain the selected device across refreshes and skip absent hardware", () => {
  const controls = setup("controls", ["touch", "encoder", "remote"]);
  const devices = { touch: true, encoder: false, remote: true };
  assert.equal(controls.sync(devices), 2);
  controls.check("touch");
  controls.press("touch", "ArrowRight", "remote");
  controls.sync(devices); controls.check("remote");
  controls.press("remote", "Home", "touch");
  controls.press("touch", "ArrowLeft", "remote");
  controls.sync({ encoder: true }); controls.check("encoder");
  assert.equal(controls.sync({}), 0); assert.ok(controls.strip.hidden);
  controls.sync({ touch: true }); controls.check("touch"); assert.ok(!controls.strip.hidden);
});

test("remote settings and system navigation keep independent active panels", () => {
  const controls = setup("controls", ["touch", "encoder", "remote"]);
  const system = setup("system", ["overview", "connections", "update"]);
  controls.sync({ touch: true, encoder: true, remote: true });
  controls.buttons.remote.click();
  system.select("overview");
  system.press("overview", "End", "update");
  controls.check("remote");
  controls.press("remote", "ArrowRight", "touch");
  system.check("update");
});

test("the LED tab is independent of brightness and follows hardware availability", () => {
  const display = setup("display", ["player", "lights", "led", "standby"]);
  const all = { player: true, lights: true, led: true, standby: true };
  display.sync(all); display.buttons.lights.click();
  display.press("lights", "ArrowRight", "led");
  display.sync(all); display.check("led");
  display.sync({ ...all, led: false }); display.check("player");
  display.buttons.lights.click();
  display.press("lights", "ArrowRight", "standby");
});
