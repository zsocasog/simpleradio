const assert = require("node:assert/strict");
const { readFileSync } = require("node:fs");
const { join } = require("node:path");
const test = require("node:test");
const src = readFileSync(join(__dirname, "../../src/display/display.cpp"), "utf8");

test("the 4-inch ST7796 follows stock initialization with only the MSP4031 gamma commands", () => {
  const panel = src.match(/class Msp4031Panel [^]*?\n};/)[0];
  assert.match(src, /#elif DISPLAY_DRIVER == DISPLAY_ST7796\s+Msp4031Panel panel;/);
  assert.match(panel, /listno == 0\) return lgfx::Panel_ST7796::getInitCommands\(0\)/);
  assert.match(panel, /listno != 1\) return nullptr/);
  assert.match(panel, /static constexpr auto gamma = Msp4031Gamma::commands\(Msp4031Gamma::Default\);\s*return gamma\.data\(\);/);
});

test("only ST7796 routes LCD pixel output through the MSP4031 correction", () => {
  assert.match(src, /#if DISPLAY_DRIVER == DISPLAY_ST7796\s+Msp4031Color::ColorBus bus;\s+#else\s+lgfx::Bus_SPI bus;\s+#endif/);
  assert.match(src, /panel\.setBus\(&bus\)/);
});

test("art and caption planes are calibrated once before scaling and sent as complete DMA packets", () => {
  const panel = src.slice(src.indexOf("struct PlayerSlide {"), src.indexOf("static PlayerSlide playerSlide;"));
  const capture = panel.slice(panel.indexOf("  bool captureArt("),panel.indexOf("  void buildRows("));
  assert.match(capture, /drawArtContents\([^]*?prepareSlidePixels\(pictures\[0\], pitchAt\(0\) \* pitchAt\(0\)\);[^]*?readyRows\[0\] = pitchAt\(0\)/);
  assert.match(panel, /prepareSlidePixels\(caption\.pixels, caption\.pitch \* \(caption\.band\.height \+ 2 \* PadY\)\);/);
  const paint = panel.slice(panel.indexOf("  void paint("), panel.indexOf("  void beginTiming("));
  assert.doesNotMatch(paint, /prepareSlidePixels|correctWire|\.correct\(/);
  assert.match(paint, /sendPrepared\(picture, pictures\[step\]\);[^]*buildDuringTransfer[^]*sendPrepared\(padded, text\);/);
  assert.match(src, /bus\.writePrepared\(\[&\] \{ writePixelsDMA\(pixels, count\); \}\);/);
  assert.match(panel, /sendPrepared\(\{FOOTER_REGION_X[^]*?\}, scratch\);/);
  assert.match(panel, /std::fill_n\(row, FOOTER_REGION_W, preparedSlidePixel\(color\)\)/);
  // Dynamic scratch images use the ordinary SPI color path.
  assert.match(src, /PlayerSlide::send\(region, playerSlide\.scratch \+ offset\)/);
  assert.match(src, /PlayerSlide::send\(\{left, top, pitch, height\}, playerSlide\.scratch\)/);
});

// Exercise the LCD palette with RGB565 packing, providing a parsed custom
// color in place of the Arduino String and the caller's three output refs.
function palette(driver, inverted, theme, custom) {
  const accent = src.match(/static ThemeAccentRgb themeAccentRgb\([^]*?\n}/)[0]
    .replace("static ThemeAccentRgb themeAccentRgb(const String& theme)", "function themeAccentRgb(theme)")
    .replace(/return \{([^}]+)\};/g, "return [$1];")
    .replace(/uint8_t ([rgb]);/g, "let $1;")
    .replace("parseHexRgb(AppConfig::instance().themeCustomColor, r, g, b)", "custom && ([r,g,b] = custom)");
  const apply = src.match(/static void applyPalette\([^]*?\n}/)[0]
    .replace("static void applyPalette(bool inverted, const String& theme)", "function applyPalette(inverted, theme)")
    .replace("ThemeAccentRgb accent", "const accent")
    .replaceAll("accent.r, accent.g, accent.b", "...accent");
  const flag = src.match(/static constexpr bool USE_MSP4031_COLORS = ([^;]+);/)[1];
  const run = new Function("DISPLAY_DRIVER", "DISPLAY_ST7796", "lcd", "inverted", "theme", "custom",
    "const USE_MSP4031_COLORS = " + flag + "; const TFT_WHITE=65535, TFT_BLACK=0;" +
    "let cBg,cPanel,cPanelAlt,cText,cMuted,cAccent,cOnAccent,cLine;" + accent + apply +
    "applyPalette(inverted,theme);return [cBg,cText,cAccent];");
  return run(driver, 7796, { color565: (r,g,b) => (r>>3)<<11 | (g>>2)<<5 | (b>>3) }, inverted, theme, custom);
}

test("white and red use the full RGB565 range only on ST7796", () => {
  for (const name of ["red", "ruby"]) {
    assert.deepEqual(palette(7796, false, name), [0, 0xffff, 0xf800]);
    assert.deepEqual(palette(7796, true, name), [0xffff, 0x0861, 0xf800]);
    for (const driver of [9488, 9341]) {
      assert.deepEqual(palette(driver, false, name), [0, 0xefbc, 0xf000]);
      assert.deepEqual(palette(driver, true, name), [0xef9d, 0x0861, 0xf000]);
    }
  }
  for (const name of ["green", "amber", "cyan", "blue"])
    assert.equal(palette(7796, false, name)[2], palette(9488, false, name)[2]);
  assert.equal(palette(7796, false, "custom", [242, 2, 2])[2], 0xf000);
  assert.equal(palette(7796, true, "custom", [232, 246, 226])[2], 0xefbc);
});
