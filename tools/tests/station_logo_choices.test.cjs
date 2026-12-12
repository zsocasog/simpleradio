const assert = require("node:assert/strict");
const { readFileSync } = require("node:fs");
const { join } = require("node:path");
const test = require("node:test");
const read = file => readFileSync(join(__dirname, "../../data", file), "utf8");
const ui = read("ui.js"), app = read("app.js");

function picker() {
  function make(tag, className, textContent) {
    return {
      tag, className, textContent, dataset: {}, children: [], value: "",
      append(...nodes) { this.children.push(...nodes); },
      after(node) { this.clear = node; }, focus() {}, cloneNode() { return make(tag); },
      replaceChildren() { this.children = []; },
      setAttribute(k, v) { this[k] = v; },
      addEventListener(k, action) { this["on" + k] = action; },
      querySelector() { return this.children.find(b => b["aria-pressed"] === "true"); }
    };
  }
  const nodes = {}, id = key => nodes[key] ??= make("div");
  const source = ui.slice(ui.indexOf("  function logoThumbnail("), ui.indexOf("  function buildStations("));
  const build = new Function("make", "id", "document", "tr", "button", "visible", "U", "logoUrl",
    source + "return buildLogoPicker();");
  return { nodes, draw: build(make, id, { querySelector: id }, key => key, (title, icon, onclick) => ({ onclick }),
    (el, on) => { el.hidden = !on; }, { icon: key => key }, path => path + "?revision") };
}

test("thumbnail, manual path and removal all use the same station draft", () => {
  const { draw, nodes: { editLogoPicker: grid, editLogo: input, logoFilter } } = picker();
  input.value = "/logos/original.jpg";
  draw([{ path: input.value }, { path: "/logos/rock.png", name: "station-7-rock.png" }], "ready");
  assert.ok(logoFilter.hidden);
  const [a, b] = grid.children;
  assert.equal(a["aria-pressed"], "true");
  assert.equal(b.type, "button");
  assert.equal(b.children[0].children[0].src, "/logos/rock.png?revision");
  assert.equal(b.children[1].textContent, "rock");
  b.onclick();
  assert.equal(input.value, "/logos/rock.png");
  assert.equal(b["aria-pressed"], "true");
  input.value = "https://example.test/other.png"; input.oninput();
  assert.ok(grid.children.every(tile => tile["aria-pressed"] === "false"));
  input.clear.onclick(); assert.equal(input.value, "");
});

test("accent-insensitive filtering and failed refreshes preserve the draft", () => {
  const { draw, nodes: { editLogoPicker: grid, editLogo, logoFilter, logoChoiceStatus } } = picker();
  const logos = Array.from({ length: 10 }, (_, n) => ({ name: "Rádió " + n, path: "/logos/" + n + ".png" }));
  draw(logos, "ready"); assert.ok(!logoFilter.hidden);
  grid.children[0].onclick();
  logoFilter.value = "RADIO 8"; logoFilter.oninput();
  assert.deepEqual(grid.children.filter(tile => !tile.hidden).map(tile => tile.dataset.path), [logos[8].path]);
  let blocked = false;
  logoFilter.onkeydown({ key: "Enter", preventDefault() { blocked = true; } });
  assert.ok(blocked);
  logoFilter.value = "unknown"; logoFilter.oninput();
  assert.equal(logoChoiceStatus.textContent, "logos.noMatch");
  draw(logos, "error"); assert.equal(logoChoiceStatus.textContent, "ui.logoListError");
  draw([], "ready"); assert.equal(logoChoiceStatus.textContent, "ui.emptyLogos");
  assert.equal(editLogo.value, logos[0].path);
});

test("an older logo request cannot overwrite a newer response", async () => {
  const source = app.slice(app.indexOf("let logoListRequest"), app.indexOf("async function uploadBulkLogos"));
  const pending = [], updates = [];
  const fetch = () => new Promise(resolve => pending.push(logos => resolve({ ok: true, json: () => ({ logos }) })));
  const load = new Function("fetch", "window", "let uploadedLogos = [];\n" + source + "return loadLogoChoices;")(
    fetch, { SRUI: { logoLibrary: (logos, state = "ready") => updates.push([state, logos]) } });
  const old = load(), current = load();
  pending[1](["new"]); await current;
  pending[0](["old"]); await old;
  assert.deepEqual(updates.filter(([state]) => state === "ready"), [["ready", ["new"]]]);
});
