const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const test = require("node:test");
const root = path.resolve(__dirname, "../..");
const read = (name) => fs.readFileSync(path.join(root, name), "utf8");

test("no paid provider, key override or account form remains in the radio or web UI", () => {
  for (const file of ["src/artwork/artwork_cache.cpp", "src/artwork/artwork_http.cpp",
    "src/config/app_config.h", "src/config/app_config.cpp", "src/web/web_server.cpp", "secrets.example.ini",
    "data/index.html", "data/icons.svg", "data/ui.js", "data/app.js", "data/i18n-catalog.js",
    "data/i18n/hu.js", "data/i18n/en.js", "data/i18n/template.js", "tools/ui_preview.py"]) {
    assert.doesNotMatch(read(file), /last\.?fm|audioscrobbler|track\.getInfo/i, file);
  }
  assert.match(read(".gitignore"), /^secrets\.ini$/m);
});

test("Integrations lists the four keyless sources and keeps the MQTT editor", () => {
  for (const lang of ["hu", "en", "template"]) {
    assert.match(read("data/i18n/"+lang+".js"), /"ui.artworkProviders": "MusicBrainz \/ Cover Art Archive · iTunes · Deezer · Wikip[eé]dia"/);
  }
  assert.match(read("data/ui.js"), /serviceButton\("mqtt", tr\("ui.mqttSettings"/);
  assert.match(read("data/ui.js"), /tr\("ui.artworkProviders"/);
});
