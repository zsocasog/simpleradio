#include "display.h"
#include <LittleFS.h>
#include "../storage/ota_access.h"
#include "../storage/ota_progress.h"
#include <LovyanGFX.hpp>
#include "../audio/audio_meter.h"
#include "../audio/audio_spectrum.h"
#include "../audio/spectrum_dynamics.h"
#include "../artwork/artwork_cache.h"
#include "../artwork/album_art_store.h"
#include "../artwork/lcd_thumbnail_ram.h"
#include "../artwork/picker_logo_loader.h"
#include "../artwork/picker_logo_math.h"
#include "../config/app_config.h"
#include "solar_brightness.h"
#include "vu_dynamics.h"
#include "../config/hardware_config.h"
#if TFT_BL >= 0
#include <driver/gpio.h>
#endif
#include "../config/logging.h"
#include "../i18n/i18n.h"
#include "../input/input_controller.h"
#include "../input/touch_panel.h"
#include "touch_icon_data.h"
#include "footer_volume_motion.h"
#include "ota_motion.h"
#include "../input/touch_controls.h"
#if HAS_TOUCH
#include "../input/touch_gesture.h"
#include "../input/touch_settings.h"
#include "../input/touch_eq.h"
#include "../state/equalizer_json.h"
#include "../artwork/artwork_json.h"
#endif
#include "../led/status_led.h"
#include "../state/player_state.h"
#include "../stations/station_manager.h"
#include "../web/web_server.h"
#include "lcd_font_data.h"
#include "lcd_clock_font_data.h"
#include "station_picker_policy.h"
#include "player_caption.h"
#include "player_layout_motion.h"
#include <algorithm>
#include <atomic>
#include <utility>
#include <math.h>
#include <string.h>
#include <time.h>
#include <esp_heap_caps.h>

static constexpr bool PANEL_REQUIRES_INVERT = DISPLAY_INVERT_PANEL;
static constexpr bool USE_MSP4031_COLORS = DISPLAY_DRIVER == DISPLAY_ST7796;

#if DISPLAY_DRIVER == DISPLAY_ST7796
#include "msp4031_gamma.h"
#include "msp4031_color_bus.h"

class Msp4031Panel final : public lgfx::Panel_ST7796 {
public:
  void invalidateWindow() {
    // LovyanGFX normally omits CASET and RASET when the bounds repeat.
    // A write-only display cannot confirm that it still has those bounds.
    _xsxe = _ysye = ~0u;
  }

protected:
  const uint8_t* getInitCommands(uint8_t listno) const override {
    // Preserve the driver's reset, timing, pixel format and orientation.
    if (listno == 0) return lgfx::Panel_ST7796::getInitCommands(0);
    if (listno != 1) return nullptr;
    static constexpr auto gamma = Msp4031Gamma::commands(Msp4031Gamma::Default);
    return gamma.data();
  }
};
#endif

class LGFX : public lgfx::LGFX_Device {
#if DISPLAY_DRIVER == DISPLAY_ILI9341
  lgfx::Panel_ILI9341 panel;
#elif DISPLAY_DRIVER == DISPLAY_ST7796
  Msp4031Panel panel;
#else
  lgfx::Panel_ILI9488 panel;
#endif
#if DISPLAY_DRIVER == DISPLAY_ST7796
  Msp4031Color::ColorBus bus;
#else
  lgfx::Bus_SPI bus;
#endif

public:
#if DISPLAY_DRIVER == DISPLAY_ST7796
  void setSpectrumWindow(int top, int height) {
    panel.invalidateWindow();
    setAddrWindow(0, top, width(), height);
  }

  void writePreparedDMA(const lgfx::swap565_t* pixels, int count) {
    bus.writePrepared([&] { writePixelsDMA(pixels, count); });
  }
#endif
  LGFX() {
    auto b = bus.config();
    b.spi_host = DISPLAY_SPI_HOST;
    b.spi_mode = DISPLAY_SPI_MODE;
    b.freq_write = DISPLAY_SPI_WRITE_HZ;
    b.pin_sclk = TFT_SCLK;
    b.pin_mosi = TFT_MOSI;
    b.pin_miso = -1;
    b.pin_dc = TFT_DC;
    bus.config(b);
    panel.setBus(&bus);

    auto p = panel.config();
    p.pin_cs = TFT_CS;
    p.pin_rst = TFT_RST;
    p.panel_width = DISPLAY_PANEL_WIDTH;
    p.panel_height = DISPLAY_PANEL_HEIGHT;
    p.offset_x = DISPLAY_OFFSET_X;
    p.offset_y = DISPLAY_OFFSET_Y;
    p.invert = PANEL_REQUIRES_INVERT;
    p.rgb_order = DISPLAY_RGB_ORDER;
    panel.config(p);

    setPanel(&panel);
  }
};

static LGFX lcd;
static std::atomic<bool> touchReady{false};
bool Display::touchAvailable() { return touchReady.load(); }
static std::atomic<bool> touchGuideRequested{false};
bool Display::requestTouchGuide() {
  if (!touchAvailable()) return false;
  touchGuideRequested.store(true);
  return true;
}
static FooterVolume::Feedback footerVolume;
static FooterVolume::Glint volumeGlint;
static std::atomic<bool> volumeFeedbackVisible{false};
static int paintedVolumeMix = -1, paintedVolumeLevel = -1;
static int paintedLightMix = -1, paintedLightLevel = -1;
static uint8_t volumeRestoreLevel = 30;
static void clearPlayerFeedback();
#if HAS_TOUCH
using TouchControls::Action;
using TouchControls::View;
static TouchControls::Gesture gesture;
static View touchPage = View::Player;
namespace Eq = TouchControls::Eq;
static Eq::Editor eqEdit;
static ArtworkJson::Allocator eqAllocator;
static JsonDocument eqPresets(&eqAllocator);
static void cancelTouchEq();
static int footerGroup = 0;
static int brightnessPreview = -1;
static bool temporaryToolbar = false;
static bool touchGuideVisible = false;
static int touchGuidePage = 0;
static void finishTouchGuide() {
  if (!touchGuideVisible) return;
  touchGuideVisible = false;
  TouchSettings::acknowledgeGuide();
}
static uint8_t toolbarBaseKey = 0;
static View submittedPage = View::Player;
static uint32_t touchActivityMs = 0, settingsRevision = 0;
static bool settingsSaveError = false;
static struct PlayerLight {
  FooterVolume::Motion motion;
  TouchSettings::Field field = TouchSettings::Field::Brightness;
  int initial = 0, level = 0;
  uint32_t revision = 0;
  bool held = false, saving = false;
} playerLight;
#endif
static constexpr uint32_t TOUCH_TIMEOUT_MS = 8500;
static bool playerVolumeDragging() {
#if HAS_TOUCH
  return gesture.down && !gesture.consumed && !gesture.pair.active &&
         (gesture.playerVolume || (gesture.start.action == Action::VolumeDrag && gesture.travelled));
#else
  return false;
#endif
}
static bool levelFeedbackActive() {
#if HAS_TOUCH
  return footerVolume.active || playerLight.motion.active;
#else
  return footerVolume.active;
#endif
}

static void clearPlayerFeedback() {
#if HAS_TOUCH
  playerLight = {};
#endif
  footerVolume = {};
  volumeGlint = {};
  paintedVolumeMix = paintedLightMix = -1;
  volumeFeedbackVisible.store(false);
}

static void showVolumeFeedback(uint32_t now, int previous, bool fromTouch, bool toolbar = false) {
#if HAS_TOUCH
  if (playerLight.motion.active) {
    playerLight = {};
    paintedLightMix = -1;
  }
#endif
  if (!footerVolume.active) volumeGlint = {};
  footerVolume.show(now, previous, fromTouch, toolbar);
  volumeFeedbackVisible.store(true);
}

static bool touchSettingsOpen() {
#if HAS_TOUCH
  return touchPage != View::Player;
#else
  return false;
#endif
}
static void closeTouchSettings() {
#if HAS_TOUCH
  if (touchPage == View::Equalizer || touchPage == View::EqPresets) {
    cancelTouchEq();
    eqPresets.clear();
  }
  touchPage = View::Player;
  brightnessPreview = -1;
  settingsSaveError = false;
  touchActivityMs = millis();
#endif
}

static constexpr int BASE_SCREEN_W = 480;
static constexpr int BASE_SCREEN_H = 320;
static constexpr int SCREEN_W = DISPLAY_WIDTH;
static constexpr int SCREEN_H = DISPLAY_HEIGHT;
static constexpr int sx(int value) {
  return (value * SCREEN_W + BASE_SCREEN_W / 2) / BASE_SCREEN_W;
}
static constexpr int sy(int value) {
  return (value * SCREEN_H + BASE_SCREEN_H / 2) / BASE_SCREEN_H;
}
static constexpr int ss(int value) {
  int scaledX = sx(value);
  int scaledY = sy(value);
  return scaledX < scaledY ? scaledX : scaledY;
}
static constexpr bool COMPACT_LCD = SCREEN_W < 400 || SCREEN_H < 280;
static constexpr uint8_t FONT_SMALL = 1;
static constexpr uint8_t FONT_MEDIUM = COMPACT_LCD ? 1 : 2;
static constexpr uint8_t FONT_LARGE = COMPACT_LCD ? 2 : 3;
static constexpr int PLAYER_X = 0;
static constexpr int PLAYER_Y = 0;
static constexpr int PLAYER_W = SCREEN_W;
static constexpr int PLAYER_H = SCREEN_H;
static constexpr int ART_X = sx(22);
static constexpr int ART_Y = sy(52);
static constexpr int ART_SIZE = ss(176);
static constexpr int EXPANDED_ART_SIZE = ss(204);
static constexpr int ART_GROWTH = EXPANDED_ART_SIZE - ART_SIZE;
static constexpr int ART_FRAME = ss(3);
static constexpr int ART_CORNER_RADIUS = ss(5);
static constexpr int INFO_X = sx(214);
static constexpr int INFO_W = SCREEN_W - INFO_X - sx(22);
static constexpr int ART_REGION_X = ART_X - ss(6);
static constexpr int ART_REGION_Y = ART_Y - ss(6);
static constexpr int ART_REGION_W = ART_SIZE + ss(12);
static constexpr int ART_REGION_H = ART_SIZE + ss(12);
static constexpr int INFO_REGION_X = INFO_X - sx(8);
static constexpr int INFO_REGION_Y = sy(36);
static constexpr int INFO_REGION_W = SCREEN_W - INFO_REGION_X - sx(14);
static constexpr int INFO_REGION_H = sy(198);
static PlayerLayout::Motion playerLayout(ART_GROWTH);

static constexpr int infoShiftY(int growth) {
  constexpr int shift = ART_Y + EXPANDED_ART_SIZE / 2 - (INFO_REGION_Y + INFO_REGION_H / 2);
  return (growth * shift + ART_GROWTH / 2) / ART_GROWTH;
}
// Use the room below BOTH protected content regions, with breathing room
// above the tallest bar and an 8-pixel (scaled) margin at the bottom.
static constexpr int PLAYER_CONTENT_BOTTOM =
    ART_REGION_Y + ART_REGION_H > INFO_REGION_Y + INFO_REGION_H
        ? ART_REGION_Y + ART_REGION_H : INFO_REGION_Y + INFO_REGION_H;
static constexpr int PLAYER_METER_TOP = PLAYER_CONTENT_BOTTOM + sy(12);
static constexpr int PLAYER_METER_BOTTOM = SCREEN_H - sy(8) - 1;
static constexpr int FOOTER_REGION_X = 0;
static constexpr int FOOTER_REGION_Y = PLAYER_METER_TOP - sy(4);
static constexpr int FOOTER_REGION_W = SCREEN_W;
static constexpr int FOOTER_REGION_H = SCREEN_H - FOOTER_REGION_Y;
static constexpr int FOOTER_TEXT_CENTER_Y = SCREEN_H - sy(34);
static constexpr unsigned long BOOT_METER_RENDER_MS = 42;
static constexpr unsigned long SPECTRUM_RENDER_MS = 33;
static constexpr int VU_BAR_COUNT = 24;
static_assert(SpectrumMath::BAND_COUNT <= VU_BAR_COUNT, "Spectrum exceeds the shared meter buffers");
static constexpr int VU_HALF_COUNT = VU_BAR_COUNT / 2;
static constexpr int VU_BAR_W = ss(9);
static constexpr int VU_BAR_GAP = ss(7);
static constexpr int VU_BASELINE_Y = PLAYER_METER_BOTTOM;
static constexpr int VU_MAX_H = VU_BASELINE_Y - PLAYER_METER_TOP;
static constexpr int VU_SYMMETRIC_CENTER_Y = (PLAYER_METER_TOP + PLAYER_METER_BOTTOM) / 2;
static constexpr int VU_SYMMETRIC_MAX_H = (PLAYER_METER_BOTTOM - PLAYER_METER_TOP) / 2;
static_assert(FOOTER_REGION_Y >= PLAYER_CONTENT_BOTTOM, "Player meter must not erase artwork or text");
static_assert(VU_SYMMETRIC_MAX_H > 0 && VU_MAX_H < 256, "Player meter height must fit its buffers");
static constexpr int VU_MIN_H = sy(2) > 1 ? sy(2) : 1;
static constexpr int VOLUME_METER_AXIS_Y = SCREEN_H / 2 + sy(4);
// Full-screen volume, boot and clock graphics keep their existing geometry.
static constexpr int VOLUME_METER_MAX_H = sy(25);
static constexpr unsigned long IDLE_LCD_GUARD_MS = 10UL * 60UL * 1000UL;
static constexpr unsigned long IDLE_LCD_GUARD_BLACK_MS = 450;
static constexpr StationPickerPolicy::Layout pickerLayout{SCREEN_H};
static constexpr int PICKER_VISIBLE_ROWS = StationPickerPolicy::ROWS;
static constexpr int PICKER_LOGO_CACHE_SIZE = PICKER_VISIBLE_ROWS * 2;
// The canvas is shared by the header, the three rows and partial repaints.
static constexpr int PICKER_VIEWPORT_H = pickerLayout.bandHeight(StationPickerPolicy::FOCUS);
static constexpr int PICKER_LOGO_SIZE = ss(76);
static constexpr int PICKER_SMALL_LOGO = ss(44);
static_assert(PICKER_LOGO_SIZE <= PICKER_VIEWPORT_H && PICKER_SMALL_LOGO <= pickerLayout.bandHeight(0));

struct PickerLabel {
  String text;
  int index = -1;
  int stationId = -1;
  int width = 0;
  uint16_t color = 0;
  uint16_t background = 0;
  int overflow = 0;
  int offset = 0;
  uint32_t started = 0;
};
static PickerLabel pickerLabels[PICKER_VISIBLE_ROWS];
static std::atomic<uint32_t> pickerRequestSerial{0};
static std::atomic<uint32_t> pickerPresentedSerial{0};
static std::atomic<uint32_t> pickerPresentedAt{0};
static uint32_t pickerActiveSerial = 0;
static std::atomic<uint32_t> pickerLastInputMs{0};

static uint32_t nextPickerRequest() {
  uint32_t serial = ++pickerRequestSerial;
  if (!serial) serial = ++pickerRequestSerial;
  return serial;
}

static bool pickerSelectionPending() {
  return pickerRequestSerial.load(std::memory_order_acquire) != pickerActiveSerial;
}
static constexpr float CLOCK_PI = 3.14159265358979323846f;
static constexpr uint32_t DISPLAY_TASK_STACK = 12288;

static uint16_t cBg;
static uint16_t cPanel;
static uint16_t cPanelAlt;
static uint16_t cText;
static uint16_t cMuted;
static uint16_t cAccent;
static uint16_t cOnAccent;
static uint16_t cLine;
static const LcdFont* currentUiFont = &kLcdFontSmall;
static uint8_t vuBars[VU_BAR_COUNT] = {0};
static uint8_t renderedVuBars[VU_BAR_COUNT] = {0};
static std::array<float, SpectrumMath::BAND_COUNT> spectrumEnvelope{};
static std::array<SpectrumDynamics::RhythmBand, SpectrumMath::BAND_COUNT> spectrumRhythm{};
static uint32_t lastSpectrumSampleMs = 0;
static uint32_t lastSpectrumGeneration = 0;
static bool hasSpectrumMeasurement = false;
static unsigned long lastSpectrumEnvelopeMs = 0;
static bool spectrumDisplayVisible = false;
static bool vuRendered = false;
static uint8_t vuRenderedStyleKey = 255;
static int vuRenderedClearY = 0;
static int vuRenderedClearH = 0;
static uint32_t nextVuFrameMs = 0;
static uint16_t vuRefLevel = 80;
static VuDynamics::Channel vuChannelL, vuChannelR;
static uint8_t vuAutoIdleFrames = 0;
static unsigned long lastVuRefReleaseMs = 0;
static uint8_t lastVuLevelL = 0;
static uint8_t lastVuLevelR = 0;
static uint8_t vuMotionL = 0;
static uint8_t vuMotionR = 0;
static unsigned long lastVuEnvelopeMs = 0;
static int32_t dateTimeFooterMinuteStamp = -1;
static unsigned long dateTimeFooterLastCheckMs = 0;
static bool dateTimeFooterRendered = false;
static bool analogClockHandsValid = false;
static float analogClockLastHourAngle = 0.0f;
static float analogClockLastMinuteAngle = 0.0f;
static float analogClockLastSecondAngle = 0.0f;
static int clockWaveLastFilled = -1;
struct ClockTile {
  uint16_t* pixels;
  int x, y, width, height;
};
static ClockTile* clockTile = nullptr;
static const uint8_t kVuShape[VU_BAR_COUNT] = {
  92, 142, 204, 126, 232, 166,
  108, 190, 248, 154, 212, 116,
  132, 226, 172, 104, 198, 244,
  150, 214, 122, 184, 236, 138
};
static const uint8_t kVuSeed[VU_BAR_COUNT] = {
  11, 79, 147, 41, 203, 97,
  169, 23, 219, 131, 57, 187,
  31, 211, 103, 173, 13, 239,
  89, 151, 45, 197, 121, 7
};

struct GlyphInfo {
  uint16_t code = 0;
  uint32_t offset = 0;
  uint8_t width = 0;
  uint8_t height = 0;
  int8_t xOffset = 0;
  int8_t yOffset = 0;
  uint8_t xAdvance = 0;
};

static const LcdFont* uiFontForSize(uint8_t size) {
  if (size >= 3) return COMPACT_LCD ? &kLcdFontMedium : &kLcdFontLarge;
  if (size == 2) return COMPACT_LCD ? &kLcdFontSmall : &kLcdFontMedium;
  return &kLcdFontSmall;
}

static const LcdFont& titleFont() {
  return COMPACT_LCD ? kLcdFontArtist : kLcdFontTitle;
}

static const LcdFont& artistFont() {
  return COMPACT_LCD ? kLcdFontMedium : kLcdFontArtist;
}

static uint16_t blend565(uint16_t fg, uint16_t bg, uint8_t alpha) {
  if (alpha == 255) return fg;
  if (alpha == 0) return bg;

  uint8_t fr = ((fg >> 11) & 0x1F) * 255 / 31;
  uint8_t fg2 = ((fg >> 5) & 0x3F) * 255 / 63;
  uint8_t fb = (fg & 0x1F) * 255 / 31;
  uint8_t br = ((bg >> 11) & 0x1F) * 255 / 31;
  uint8_t bg2 = ((bg >> 5) & 0x3F) * 255 / 63;
  uint8_t bb = (bg & 0x1F) * 255 / 31;

  uint8_t r = (fr * alpha + br * (255 - alpha)) / 255;
  uint8_t g = (fg2 * alpha + bg2 * (255 - alpha)) / 255;
  uint8_t b = (fb * alpha + bb * (255 - alpha)) / 255;
  return lcd.color565(r, g, b);
}

static uint8_t fontLineHeight(const LcdFont& font) {
  return pgm_read_byte(&font.lineHeight);
}

static const LcdGlyph* fontGlyphs(const LcdFont& font) {
  return reinterpret_cast<const LcdGlyph*>(pgm_read_ptr(&font.glyphs));
}

static const uint8_t* fontBitmap(const LcdFont& font) {
  return reinterpret_cast<const uint8_t*>(pgm_read_ptr(&font.bitmap));
}

static uint16_t fontGlyphCount(const LcdFont& font) {
  return pgm_read_word(&font.glyphCount);
}

static uint32_t nextUtf8Codepoint(const char*& cursor) {
  uint8_t c = static_cast<uint8_t>(*cursor++);
  if (c < 0x80) return c;
  if ((c & 0xE0) == 0xC0) {
    uint8_t c2 = static_cast<uint8_t>(*cursor++);
    return ((c & 0x1F) << 6) | (c2 & 0x3F);
  }
  if ((c & 0xF0) == 0xE0) {
    uint8_t c2 = static_cast<uint8_t>(*cursor++);
    uint8_t c3 = static_cast<uint8_t>(*cursor++);
    return ((c & 0x0F) << 12) | ((c2 & 0x3F) << 6) | (c3 & 0x3F);
  }
  if ((c & 0xF8) == 0xF0) {
    cursor += 3;
  }
  return '?';
}

static bool readGlyphAt(const LcdFont& font, uint16_t index, GlyphInfo& out) {
  if (index >= fontGlyphCount(font)) return false;
  const LcdGlyph* glyph = &fontGlyphs(font)[index];
  out.code = pgm_read_word(&glyph->code);
  out.offset = pgm_read_dword(&glyph->offset);
  out.width = pgm_read_byte(&glyph->width);
  out.height = pgm_read_byte(&glyph->height);
  out.xOffset = static_cast<int8_t>(pgm_read_byte(&glyph->xOffset));
  out.yOffset = static_cast<int8_t>(pgm_read_byte(&glyph->yOffset));
  out.xAdvance = pgm_read_byte(&glyph->xAdvance);
  return true;
}

static bool findGlyph(const LcdFont& font, uint32_t code, GlyphInfo& out) {
  uint16_t lo = 0;
  uint16_t hi = fontGlyphCount(font);
  while (lo < hi) {
    uint16_t mid = lo + (hi - lo) / 2;
    GlyphInfo glyph;
    readGlyphAt(font, mid, glyph);
    if (glyph.code == code) {
      out = glyph;
      return true;
    }
    if (glyph.code < code) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return code != '?' && findGlyph(font, '?', out);
}

static int32_t uiTextSpanWidth(std::string_view text, const LcdFont& font) {
  if (text.empty()) return 0;
  int32_t width = 0;
  const char* cursor = text.data();
  const char* end = cursor + text.size();
  while (cursor < end) {
    uint32_t code = nextUtf8Codepoint(cursor);
    GlyphInfo glyph;
    if (findGlyph(font, code, glyph)) width += glyph.xAdvance;
  }
  return width;
}

static int32_t uiTextWidth(const String& text, const LcdFont& font) {
  return uiTextSpanWidth({text.c_str(), text.length()}, font);
}

static int32_t uiTextWidth(const String& text) {
  return uiTextWidth(text, *currentUiFont);
}

static int32_t drawUiText(const String& text, int32_t x, int32_t y, const LcdFont& font, uint16_t color, uint16_t bg,
                       textdatum_t datum = top_left, lgfx::LovyanGFX& surface = lcd) {
  int32_t width = uiTextWidth(text, font);
  int32_t height = fontLineHeight(font);

  switch (datum) {
    case top_center:
      x -= width / 2;
      break;
    case top_right:
      x -= width;
      break;
    case middle_center:
      x -= width / 2;
      y -= height / 2;
      break;
    case middle_left:
      y -= height / 2;
      break;
    case middle_right:
      x -= width;
      y -= height / 2;
      break;
    case bottom_center:
      x -= width / 2;
      y -= height;
      break;
    case bottom_left:
      y -= height;
      break;
    case bottom_right:
      x -= width;
      y -= height;
      break;
    default:
      break;
  }

  int32_t penX = x;
  const char* cursor = text.c_str();
  const uint8_t* bitmap = fontBitmap(font);

  surface.startWrite();
  while (*cursor) {
    uint32_t code = nextUtf8Codepoint(cursor);
    GlyphInfo glyph;
    if (!findGlyph(font, code, glyph)) continue;

    for (uint8_t row = 0; row < glyph.height; ++row) {
      for (uint8_t col = 0; col < glyph.width; ++col) {
        uint32_t pixelIndex = static_cast<uint32_t>(row) * glyph.width + col;
        uint8_t packed = pgm_read_byte(&bitmap[glyph.offset + pixelIndex / 2]);
        uint8_t alpha4 = (pixelIndex & 1) ? (packed & 0x0F) : (packed >> 4);
        if (!alpha4) continue;
        uint16_t blended = blend565(color, bg, alpha4 * 17);
        surface.writePixel(penX + glyph.xOffset + col, y + glyph.yOffset + row, blended);
      }
    }
    penX += glyph.xAdvance;
  }
  surface.endWrite();
  return width;
}

static void drawUiTextClipped(const String& text,
                              int32_t x,
                              int32_t y,
                              const LcdFont& font,
                              uint16_t color,
                              uint16_t bg,
                              int32_t clipX,
                              int32_t clipY,
                              int32_t clipW,
                              int32_t clipH,
                              lgfx::LovyanGFX& out = lcd,
                              int fadeLeft = 0, int fadeRight = 0) {
  int32_t penX = x;
  const char* cursor = text.c_str();
  const uint8_t* bitmap = fontBitmap(font);
  const int32_t clipRight = clipX + clipW;
  const int32_t clipBottom = clipY + clipH;

  uint16_t palette[16];
  for (int i = 0; i < 16; ++i) palette[i] = blend565(color, bg, i * 17);
  out.startWrite();
  while (*cursor) {
    uint32_t code = nextUtf8Codepoint(cursor);
    GlyphInfo glyph;
    if (!findGlyph(font, code, glyph)) continue;

    int32_t glyphLeft = penX + glyph.xOffset;
    int32_t glyphRight = glyphLeft + glyph.width;
    if (glyphRight > clipX && glyphLeft < clipRight) {
      for (uint8_t row = 0; row < glyph.height; ++row) {
        int32_t py = y + glyph.yOffset + row;
        if (py < clipY || py >= clipBottom) continue;

        for (uint8_t col = 0; col < glyph.width; ++col) {
          int32_t px = glyphLeft + col;
          if (px < clipX || px >= clipRight) continue;

          uint32_t pixelIndex = static_cast<uint32_t>(row) * glyph.width + col;
          uint8_t packed = pgm_read_byte(&bitmap[glyph.offset + pixelIndex / 2]);
          uint8_t alpha4 = (pixelIndex & 1) ? (packed & 0x0F) : (packed >> 4);
          if (!alpha4) continue;
          if (px - clipX < fadeLeft) alpha4 = alpha4 * (px - clipX) / fadeLeft;
          if (clipRight - 1 - px < fadeRight) alpha4 = alpha4 * (clipRight - 1 - px) / fadeRight;
          out.writePixel(px, py, palette[alpha4]);
        }
      }
    }
    penX += glyph.xAdvance;
  }
  out.endWrite();
}

static void drawUiTextOnSprite(lgfx::LGFX_Sprite& sprite,
                               const String& text,
                               int32_t x,
                               int32_t y,
                               const LcdFont& font,
                               uint16_t color,
                               uint16_t bg,
                               int32_t clipW,
                               int32_t clipH) {
  drawUiTextClipped(text, x, y, font, color, bg, 0, 0, clipW, clipH, sprite);
}

static void setBaseFont(uint8_t size = 1) {
  lcd.setFont(&fonts::Font0);
  lcd.setTextSize(size);
}

static void setUiFont(uint8_t size) {
  currentUiFont = uiFontForSize(size);
}

static void removeLastUtf8Char(String& text) {
  int index = text.length() - 1;
  while (index > 0 && (static_cast<uint8_t>(text[index]) & 0xC0) == 0x80) {
    --index;
  }
  text.remove(index);
}

static String lcdSafeText(String text) {
  text.replace("\r", " ");
  text.replace("\n", " ");
  return text;
}

struct ImageSize {
  uint16_t width = 0;
  uint16_t height = 0;
};

Display& Display::instance() {
  static Display d;
  return d;
}

static constexpr BaseType_t DISPLAY_TASK_CORE = 1;

static void displayTaskEntry(void*) {
  for (;;) {
    // The update frame uses only firmware fonts, RAM and the panel. Keep it
    // alive while the filesystem barrier suspends the regular display loop.
    if (Display::instance().serviceUpdate()) {
      vTaskDelay(pdMS_TO_TICKS(OtaProgress::current() < 0 ? 10 : 2));
      continue;
    }
#if HAS_TOUCH
    const TickType_t started = xTaskGetTickCount();
#endif
    {
      OtaAccess::Session storage;
      if (storage) Display::instance().taskLoop();
      else { vTaskDelay(pdMS_TO_TICKS(10)); continue; }
    }
#if HAS_TOUCH
    if (footerVolume.active && !playerLayout.active()) {
      // Include drawing time in the interval. Always yield to the other tasks.
      const TickType_t budget = pdMS_TO_TICKS(playerVolumeDragging() ? 4 : 8);
      const TickType_t elapsed = xTaskGetTickCount() - started;
      vTaskDelay(elapsed < budget ? budget - elapsed : 1);
      continue;
    }
    if (gesture.down && !playerLayout.active()) {
      vTaskDelay(pdMS_TO_TICKS(4));
      continue;
    }
#endif
    // Sleep only until the next live VU frame if it falls inside the
    // ordinary display task sleep. Always yield to audio and other tasks.
    const int32_t untilVu = static_cast<int32_t>(nextVuFrameMs - millis());
    const uint32_t waitMs = nextVuFrameMs && untilVu > 0 && untilVu < 8 ? untilVu : 8;
    vTaskDelay(playerLayout.active() ? 1 : max<TickType_t>(1, pdMS_TO_TICKS(waitMs)));
  }
}

struct ThemeAccentRgb {
  uint8_t r;
  uint8_t g;
  uint8_t b;
};

static uint8_t hexNibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return 0;
}

static bool parseHexRgb(const String& value, uint8_t& r, uint8_t& g, uint8_t& b) {
  String color = value;
  color.trim();
  if (color.length() != 7 || color[0] != '#') return false;
  r = (hexNibble(color[1]) << 4) | hexNibble(color[2]);
  g = (hexNibble(color[3]) << 4) | hexNibble(color[4]);
  b = (hexNibble(color[5]) << 4) | hexNibble(color[6]);
  return true;
}

static ThemeAccentRgb themeAccentRgb(const String& theme) {
  // Use the saturated WebUI accent-strong palette on the LCD. Previously the
  // normal palette was pastel and inverted mode selected a much darker color,
  // so the same named theme appeared as two different shades.
  if (theme == "amber") return {220, 168, 79};
  if (theme == "blue") return {93, 141, 240};
  if (theme == "cyan") return {66, 200, 216};
  if (theme == "red" || theme == "ruby") {
    if (USE_MSP4031_COLORS) return {255, 0, 0};
    return {242, 2, 2};
  }
  if (theme == "custom") {
    uint8_t r;
    uint8_t g;
    uint8_t b;
    if (parseHexRgb(AppConfig::instance().themeCustomColor, r, g, b)) {
      return {r, g, b};
    }
  }
  return {105, 229, 141};
}

static void applyPalette(bool inverted, const String& theme) {
  ThemeAccentRgb accent = themeAccentRgb(theme);
  if (inverted) {
    cBg = USE_MSP4031_COLORS ? TFT_WHITE : lcd.color565(236, 241, 234);
    cPanel = lcd.color565(222, 229, 220);
    cPanelAlt = lcd.color565(246, 248, 242);
    cText = lcd.color565(9, 12, 11);
    cMuted = lcd.color565(79, 91, 84);
    cAccent = lcd.color565(accent.r, accent.g, accent.b);
    cOnAccent = TFT_BLACK;
    cLine = lcd.color565(160, 174, 164);
  } else {
    cBg = TFT_BLACK;
    cPanel = lcd.color565(4, 6, 6);
    cPanelAlt = lcd.color565(10, 13, 12);
    cText = USE_MSP4031_COLORS ? TFT_WHITE : lcd.color565(232, 246, 226);
    cMuted = lcd.color565(105, 122, 112);
    cAccent = lcd.color565(accent.r, accent.g, accent.b);
    cOnAccent = TFT_BLACK;
    cLine = lcd.color565(26, 34, 30);
  }
}

static String fitText(String text, int32_t maxWidth) {
  text = lcdSafeText(text);
  if (uiTextWidth(text) <= maxWidth) return text;

  while (text.length() > 3) {
    removeLastUtf8Char(text);
    String candidate = text + "...";
    if (uiTextWidth(candidate) <= maxWidth) return candidate;
  }
  return "...";
}

static String fitTextForFont(String text, int32_t maxWidth, const LcdFont& font) {
  text = lcdSafeText(text);
  if (uiTextWidth(text, font) <= maxWidth) return text;

  while (text.length() > 3) {
    removeLastUtf8Char(text);
    String candidate = text + "...";
    if (uiTextWidth(candidate, font) <= maxWidth) return candidate;
  }
  return "...";
}

static String fittingTextPrefix(const String& text, int32_t maxWidth, int& consumedBytes) {
  consumedBytes = 0;
  const char* start = text.c_str();
  const char* cursor = start;

  while (*cursor) {
    const char* next = cursor;
    nextUtf8Codepoint(next);
    int bytes = static_cast<int>(next - start);
    if (uiTextWidth(text.substring(0, bytes)) > maxWidth) break;
    consumedBytes = bytes;
    cursor = next;
  }

  // Always make progress, even if a single glyph is wider than the available area.
  if (consumedBytes == 0 && text.length()) {
    const char* next = start;
    nextUtf8Codepoint(next);
    consumedBytes = static_cast<int>(next - start);
  }

  return text.substring(0, consumedBytes);
}

static void drawTextLine(const String& text, int32_t x, int32_t y, int32_t maxWidth, uint8_t size, uint16_t color) {
  setUiFont(size);
  drawUiText(fitText(text, maxWidth), x, y, *currentUiFont, color, cBg);
}

static void drawWrappedText(String text, int32_t x, int32_t y, int32_t maxWidth, uint8_t size, uint16_t color, uint8_t maxLines, uint16_t bg) {
  text = lcdSafeText(text);
  setUiFont(size);

  int32_t lineHeight = fontLineHeight(*currentUiFont) + 4;
  uint8_t line = 0;

  text.trim();
  while (text.length() && line < maxLines) {
    String candidate;
    String rest = text;

    while (rest.length()) {
      int space = rest.indexOf(' ');
      String word = space >= 0 ? rest.substring(0, space) : rest;
      String next = candidate.length() ? candidate + " " + word : word;

      if (uiTextWidth(next) > maxWidth) break;

      candidate = next;
      if (space < 0) {
        rest = "";
      } else {
        rest = rest.substring(space + 1);
      }
    }

    if (!candidate.length()) {
      candidate = fitText(text, maxWidth);
      rest = "";
    }

    if (line == maxLines - 1 && rest.length()) {
      candidate = fitText(candidate + " " + rest, maxWidth);
      rest = "";
    }

    drawUiText(candidate, x, y + line * lineHeight, *currentUiFont, color, bg);
    text = rest;
    text.trim();
    line++;
  }
}

static void drawWrappedText(String text, int32_t x, int32_t y, int32_t maxWidth, uint8_t size, uint16_t color, uint8_t maxLines) {
  drawWrappedText(text, x, y, maxWidth, size, color, maxLines, cBg);
}

static void drawCenteredWrappedText(String text, int32_t centerX, int32_t centerY, int32_t maxWidth, uint8_t size,
                                    uint16_t color, uint8_t maxLines, uint16_t bg, lgfx::LovyanGFX& surface) {
  text = lcdSafeText(text);
  setUiFont(size);

  String lines[4];
  uint8_t lineCount = 0;
  int32_t lineHeight = fontLineHeight(*currentUiFont) + 5;

  text.trim();
  while (text.length() && lineCount < maxLines && lineCount < 4) {
    String candidate;
    String rest = text;

    while (rest.length()) {
      int space = rest.indexOf(' ');
      String word = space >= 0 ? rest.substring(0, space) : rest;
      String next = candidate.length() ? candidate + " " + word : word;

      if (uiTextWidth(next) > maxWidth) break;

      candidate = next;
      rest = space < 0 ? "" : rest.substring(space + 1);
    }

    if (!candidate.length()) {
      int consumedBytes = 0;
      candidate = fittingTextPrefix(text, maxWidth, consumedBytes);
      rest = text.substring(consumedBytes);
    }

    if (lineCount == maxLines - 1 && rest.length()) {
      candidate = fitText(candidate + " " + rest, maxWidth);
      rest = "";
    }

    lines[lineCount++] = candidate;
    text = rest;
    text.trim();
  }

  int32_t startY = centerY - (static_cast<int32_t>(lineCount) * lineHeight - 5) / 2;
  for (uint8_t i = 0; i < lineCount; ++i) {
    drawUiText(lines[i], centerX, startY + i * lineHeight, *currentUiFont, color, bg, top_center, surface);
  }
}

static void drawCenteredWrappedTextWithFont(String text, int32_t centerX, int32_t centerY, int32_t maxWidth, const LcdFont& font, uint16_t color, uint8_t maxLines, uint16_t bg) {
  text = lcdSafeText(text);

  String lines[4];
  uint8_t lineCount = 0;
  int32_t lineHeight = fontLineHeight(font) + 5;

  text.trim();
  while (text.length() && lineCount < maxLines && lineCount < 4) {
    String candidate;
    String rest = text;

    while (rest.length()) {
      int space = rest.indexOf(' ');
      String word = space >= 0 ? rest.substring(0, space) : rest;
      String next = candidate.length() ? candidate + " " + word : word;

      if (uiTextWidth(next, font) > maxWidth) break;

      candidate = next;
      rest = space < 0 ? "" : rest.substring(space + 1);
    }

    if (!candidate.length()) {
      candidate = fitTextForFont(text, maxWidth, font);
      rest = "";
    }

    if (lineCount == maxLines - 1 && rest.length()) {
      candidate = fitTextForFont(candidate + " " + rest, maxWidth, font);
      rest = "";
    }

    lines[lineCount++] = candidate;
    text = rest;
    text.trim();
  }

  int32_t startY = centerY - (static_cast<int32_t>(lineCount) * lineHeight - 5) / 2;
  for (uint8_t i = 0; i < lineCount; ++i) {
    drawUiText(lines[i], centerX, startY + i * lineHeight, font, color, bg, top_center);
  }
}

static uint16_t readBe16(File& file) {
  uint8_t b[2];
  if (file.read(b, 2) != 2) return 0;
  return (static_cast<uint16_t>(b[0]) << 8) | b[1];
}

static uint32_t readLe32From(const uint8_t* b) {
  return static_cast<uint32_t>(b[0]) |
         (static_cast<uint32_t>(b[1]) << 8) |
         (static_cast<uint32_t>(b[2]) << 16) |
         (static_cast<uint32_t>(b[3]) << 24);
}

static bool readPngSize(const String& path, ImageSize& size) {
  File file = LittleFS.open(path, "r");
  if (!file) return false;

  uint8_t signature[24];
  bool ok = file.read(signature, sizeof(signature)) == sizeof(signature) &&
            signature[0] == 0x89 &&
            signature[1] == 'P' &&
            signature[2] == 'N' &&
            signature[3] == 'G';

  if (ok) {
    uint32_t width = (static_cast<uint32_t>(signature[16]) << 24) |
                     (static_cast<uint32_t>(signature[17]) << 16) |
                     (static_cast<uint32_t>(signature[18]) << 8) |
                     signature[19];
    uint32_t height = (static_cast<uint32_t>(signature[20]) << 24) |
                      (static_cast<uint32_t>(signature[21]) << 16) |
                      (static_cast<uint32_t>(signature[22]) << 8) |
                      signature[23];

    if (width <= UINT16_MAX && height <= UINT16_MAX) {
      size.width = static_cast<uint16_t>(width);
      size.height = static_cast<uint16_t>(height);
    }
  }

  file.close();
  return ok && size.width && size.height;
}

static bool readJpgSize(const String& path, ImageSize& size) {
  File file = LittleFS.open(path, "r");
  if (!file) return false;

  if (readBe16(file) != 0xFFD8) {
    file.close();
    return false;
  }

  while (file.available()) {
    uint8_t markerPrefix = file.read();
    if (markerPrefix != 0xFF) continue;

    uint8_t marker = file.read();
    while (marker == 0xFF) marker = file.read();

    if (marker == 0xD9 || marker == 0xDA) break;

    uint16_t segmentLength = readBe16(file);
    if (segmentLength < 2) break;

    bool sof = (marker >= 0xC0 && marker <= 0xC3) ||
               (marker >= 0xC5 && marker <= 0xC7) ||
               (marker >= 0xC9 && marker <= 0xCB) ||
               (marker >= 0xCD && marker <= 0xCF);

    if (sof) {
      file.read();
      size.height = readBe16(file);
      size.width = readBe16(file);
      file.close();
      return size.width && size.height;
    }

    file.seek(file.position() + segmentLength - 2);
  }

  file.close();
  return false;
}

static bool readBmpSize(const String& path, ImageSize& size) {
  File file = LittleFS.open(path, "r");
  if (!file) return false;

  uint8_t header[26] = {0};
  bool ok = file.read(header, sizeof(header)) == sizeof(header) &&
            header[0] == 'B' &&
            header[1] == 'M';
  file.close();
  if (!ok) return false;

  int32_t width = static_cast<int32_t>(readLe32From(header + 18));
  int32_t height = static_cast<int32_t>(readLe32From(header + 22));
  if (height < 0) height = -height;

  if (width <= 0 || height <= 0 || width > UINT16_MAX || height > UINT16_MAX) return false;
  size.width = static_cast<uint16_t>(width);
  size.height = static_cast<uint16_t>(height);
  return true;
}

static bool readImageSize(const String& path, ImageSize& size) {
  String lower = path;
  lower.toLowerCase();

  if (lower.endsWith(".png")) return readPngSize(path, size);
  if (lower.endsWith(".jpg") || lower.endsWith(".jpeg")) return readJpgSize(path, size);
  if (lower.endsWith(".bmp")) return readBmpSize(path, size);
  return false;
}

static uint16_t playerSurfaceColorAtY(int32_t y) {
  if (y < sy(78)) {
    uint8_t alpha = 54 - y / max<int32_t>(1, sy(2));
    return blend565(cPanelAlt, cBg, alpha);
  }
  if (y >= SCREEN_H - sy(96)) {
    uint8_t alpha = 14 + (y - (SCREEN_H - sy(96))) / max<int32_t>(1, sy(3));
    return blend565(cPanel, cBg, alpha);
  }
  return cBg;
}

static void drawPlayerSurfaceRegion(int32_t x, int32_t y, int32_t w, int32_t h) {
  if (w <= 0 || h <= 0) return;

  int32_t x0 = max<int32_t>(0, x);
  int32_t y0 = max<int32_t>(0, y);
  int32_t x1 = min<int32_t>(SCREEN_W, x + w);
  int32_t y1 = min<int32_t>(SCREEN_H, y + h);
  if (x1 <= x0 || y1 <= y0) return;

  lcd.startWrite();
  for (int32_t yy = y0; yy < y1;) {
    const uint16_t color = playerSurfaceColorAtY(yy);
    int32_t end = yy + 1;
    while (end < y1 && playerSurfaceColorAtY(end) == color) ++end;
    lcd.fillRect(x0, yy, x1 - x0, end - yy, color);
    yy = end;
  }

  lcd.endWrite();
}

static void drawPlayerSurface() {
  paintedVolumeMix = paintedLightMix = -1;
  drawPlayerSurfaceRegion(0, 0, SCREEN_W, SCREEN_H);
}

static uint16_t logoMatLine() {
  return blend565(cAccent, cLine, 88);
}

struct ArtSurface {
  lgfx::LovyanGFX& out;
  int x, y, side;
};

static void drawArtFrame(const ArtSurface& box, uint16_t fill, uint16_t line) {
  box.out.fillRoundRect(box.x - ART_FRAME, box.y - ART_FRAME, box.side + 2 * ART_FRAME,
                        box.side + 2 * ART_FRAME, ART_CORNER_RADIUS + ART_FRAME, fill);
  for (int pad = ART_FRAME; pad > 0; --pad) {
    box.out.drawRoundRect(box.x - pad, box.y - pad, box.side + 2 * pad, box.side + 2 * pad,
                          ART_CORNER_RADIUS + pad, line);
  }
}

static int artRowInset(int y, int side) {
  const int edge = min(y, side - 1 - y);
  if (edge >= ART_CORNER_RADIUS || ART_CORNER_RADIUS <= 0) return 0;
  const float dy = ART_CORNER_RADIUS - edge - 0.5f;
  return max(0, static_cast<int>(ceilf(ART_CORNER_RADIUS -
             sqrtf(ART_CORNER_RADIUS * ART_CORNER_RADIUS - dy * dy) - 0.5f)));
}

// The raw RGB565 fast path must obey the same rounded aperture as decoded
// images. Only the corner rows need clipping; the center stays a block write.
static void writeArtRows(const ArtSurface& box, const uint16_t* pixels, int y, int rowCount) {
  if (box.side == ART_SIZE && y >= ART_CORNER_RADIUS && y + rowCount <= ART_SIZE - ART_CORNER_RADIUS) {
    box.out.setAddrWindow(box.x, box.y + y, ART_SIZE, rowCount);
    box.out.writePixels(pixels, ART_SIZE * rowCount, false);
    return;
  }

  // Thumbnail rows keep their original stride, even at the larger display size.
  uint16_t scaled[EXPANDED_ART_SIZE];
  const int begin = (y * box.side + ART_SIZE - 1) / ART_SIZE;
  const int end = ((y + rowCount) * box.side + ART_SIZE - 1) / ART_SIZE;
  for (int destY = begin; destY < end; ++destY) {
    const int inset = artRowInset(destY, box.side);
    const int width = box.side - 2 * inset;
    const uint16_t* row = pixels + (destY * ART_SIZE / box.side - y) * ART_SIZE;
    if (box.side != ART_SIZE) {
      for (int x = inset; x < box.side - inset; ++x) scaled[x] = row[x * ART_SIZE / box.side];
      row = scaled;
    }
    box.out.setAddrWindow(box.x + inset, box.y + destY, width, 1);
    box.out.writePixels(row + inset, width, false);
  }
}

static void maskArtCorners(const ArtSurface& box) {
  box.out.startWrite();
  for (int y = 0; y < box.side; ++y) {
    const int inset = artRowInset(y, box.side);
    if (!inset) continue;
    box.out.drawFastHLine(box.x, box.y + y, inset, cBg);
    box.out.drawFastHLine(box.x + box.side - inset, box.y + y, inset, cBg);
  }
  box.out.endWrite();
}

static bool drawLcdThumbnail(const ArtSurface& box, const String& path) {
  LcdThumbnailRam::File file(LittleFS.mountpoint(), path.c_str());
  if (!file) return false;

  uint8_t header[8] = {0};
  bool headerOk = file.read(header, sizeof(header)) == sizeof(header) &&
                  header[0] == 'S' &&
                  header[1] == 'R' &&
                  header[2] == '5' &&
                  header[3] == '6';
  uint16_t width = static_cast<uint16_t>(header[4]) | (static_cast<uint16_t>(header[5]) << 8);
  uint16_t height = static_cast<uint16_t>(header[6]) | (static_cast<uint16_t>(header[7]) << 8);
  if (!headerOk || width != ART_SIZE || height != ART_SIZE) {
    file.close();
    return false;
  }

  static constexpr int THUMB_ROWS_PER_CHUNK = 4;
  static uint16_t rows[ART_SIZE * THUMB_ROWS_PER_CHUNK];
  bool ok = true;
  box.out.startWrite();
  for (int y = 0; y < ART_SIZE; y += THUMB_ROWS_PER_CHUNK) {
    int rowCount = min(THUMB_ROWS_PER_CHUNK, ART_SIZE - y);
    size_t bytes = static_cast<size_t>(ART_SIZE) * rowCount * sizeof(uint16_t);
    if (file.read(reinterpret_cast<uint8_t*>(rows), bytes) != static_cast<int>(bytes)) {
      ok = false;
      break;
    }
    writeArtRows(box, rows, y, rowCount);
  }
  box.out.endWrite();
  file.close();

  if (!ok) return false;
  return true;
}

static void drawArtPlaceholder(const ArtSurface& box, const DisplayModel& m) {
  uint16_t placeholderBg = blend565(cAccent, cBg, 28);
  uint16_t placeholderLine = blend565(cAccent, cLine, 96);
  drawArtFrame(box, placeholderBg, placeholderLine);

  String label = m.station.length() ? m.station : I18n::current().SIMPLE_RADIO;
  label = lcdSafeText(label);
  label.trim();
  const int32_t textWidth = box.side - sx(24);
  uint8_t fontSize = 3;
  String remaining = label;

  // Keep the large placeholder font whenever complete words fit. For a long
  // station name such as "Poptarisznya", step down only as far as necessary
  // so the word can remain intact instead of being split in the middle.
  while (fontSize > 1) {
    const LcdFont& font = *uiFontForSize(fontSize);
    bool wordsFit = true;
    remaining = label;
    remaining.trim();
    while (remaining.length()) {
      int space = remaining.indexOf(' ');
      String word = space >= 0 ? remaining.substring(0, space) : remaining;
      if (uiTextWidth(word, font) > textWidth) {
        wordsFit = false;
        break;
      }
      remaining = space < 0 ? "" : remaining.substring(space + 1);
      remaining.trim();
    }
    if (wordsFit) break;
    --fontSize;
  }

  drawCenteredWrappedText(label, box.x + box.side / 2, box.y + box.side / 2, textWidth, fontSize, cAccent, 3, placeholderBg, box.out);
}

static void drawArtContents(const DisplayModel& m, const ArtSurface& box) {

  if (AlbumArtStore::isPath(m.logoPath)) {
    const auto frame = AlbumArtStore::instance().acquire(m.logoPath);
    if (!frame || frame->side != ART_SIZE) {
      drawArtPlaceholder(box, m);
      return;
    }
    drawArtFrame(box, cBg, logoMatLine());
    box.out.startWrite();
    // Match the file-backed renderer's short transfers and rounded aperture,
    // without its per-chunk filesystem reads or any image decoding on the UI.
    for (int y = 0; y < ART_SIZE; y += 4) {
      writeArtRows(box, frame->pixels + static_cast<size_t>(y) * ART_SIZE, y, min(4, ART_SIZE - y));
    }
    box.out.endWrite();
    return;
  }

  if (!m.logoPath.length() || !ArtworkCache::instance().artworkExists(m.logoPath)) {
    if (m.logoPath.length()) {
      Serial.printf("[display] logo missing: %s\n", m.logoPath.c_str());
    }
    drawArtPlaceholder(box, m);
    return;
  }

  String path = m.logoPath;
  path.toLowerCase();

  uint16_t matLine = logoMatLine();
  drawArtFrame(box, cBg, matLine);

  String thumbPath = ArtworkCache::instance().lcdThumbnailPath(m.logoPath, m.isAlbumArtwork);
  if (thumbPath.length()) {
    if (drawLcdThumbnail(box, thumbPath)) {
      return;
    }
    if (m.playing) {
      drawArtPlaceholder(box, m);
      return;
    }
    ArtworkCache::instance().ensureLcdThumbnail(m.logoPath, m.isAlbumArtwork);
    if (drawLcdThumbnail(box, thumbPath)) {
      return;
    }
  }

  ImageSize size;
  if (!readImageSize(m.logoPath, size)) {
    Serial.printf("[display] unsupported logo file: %s\n", m.logoPath.c_str());
    drawArtPlaceholder(box, m);
    return;
  }

  float scale = m.isAlbumArtwork
                  ? max(static_cast<float>(ART_SIZE) / size.width, static_cast<float>(ART_SIZE) / size.height)
                  : min(static_cast<float>(ART_SIZE) / size.width, static_cast<float>(ART_SIZE) / size.height);

  bool drawn = false;
  lgfx::LGFX_Sprite art(&lcd);
  art.setPsram(true);
  art.setColorDepth(16);
  void* buffer = art.createSprite(ART_SIZE, ART_SIZE);
  if (buffer) {
    art.fillSprite(cBg);
    if (path.endsWith(".jpg") || path.endsWith(".jpeg")) {
      drawn = art.drawJpgFile(LittleFS, m.logoPath.c_str(), 0, 0, ART_SIZE, ART_SIZE, 0, 0, scale, scale, middle_center);
    } else if (path.endsWith(".png")) {
      drawn = art.drawPngFile(LittleFS, m.logoPath.c_str(), 0, 0, ART_SIZE, ART_SIZE, 0, 0, scale, scale, middle_center);
      art.releasePngMemory();
    } else if (path.endsWith(".bmp")) {
      drawn = art.drawBmpFile(LittleFS, m.logoPath.c_str(), 0, 0, ART_SIZE, ART_SIZE, 0, 0, scale, scale, middle_center);
    }
    if (drawn) {
      box.out.startWrite();
      writeArtRows(box, static_cast<const uint16_t*>(art.getBuffer()), 0, ART_SIZE);
      box.out.endWrite();
    }
    art.deleteSprite();
  }
  const float destScale = scale * box.side / ART_SIZE;

  if (path.endsWith(".jpg") || path.endsWith(".jpeg")) {
    if (!drawn) {
      drawn = box.out.drawJpgFile(LittleFS, m.logoPath.c_str(), box.x, box.y, box.side, box.side, 0, 0, destScale, destScale, middle_center);
    }
  } else if (path.endsWith(".png")) {
    if (!drawn) {
      drawn = box.out.drawPngFile(LittleFS, m.logoPath.c_str(), box.x, box.y, box.side, box.side, 0, 0, destScale, destScale, middle_center);
      box.out.releasePngMemory();
    }
  } else if (path.endsWith(".bmp")) {
    if (!drawn) {
      drawn = box.out.drawBmpFile(LittleFS, m.logoPath.c_str(), box.x, box.y, box.side, box.side, 0, 0, destScale, destScale, middle_center);
    }
  }

  if (drawn) {
    maskArtCorners(box);
    Serial.printf("[display] logo drawn: %s %ux%u scale=%.2f\n", m.logoPath.c_str(), size.width, size.height, scale);
  } else {
    Serial.printf("[display] logo draw failed: %s %ux%u scale=%.2f\n", m.logoPath.c_str(), size.width, size.height, scale);
    drawArtPlaceholder(box, m);
  }
}

String Display::artRenderKeyFor(const DisplayModel& m) const {
  if (AlbumArtStore::isPath(m.logoPath)) {
    return AlbumArtStore::instance().acquire(m.logoPath)
        ? String("memory:") + m.logoPath : String("placeholder:") + m.station;
  }
  String thumbPath = ArtworkCache::instance().lcdThumbnailPath(m.logoPath, m.isAlbumArtwork);
  const auto ram = LcdThumbnailRam::acquire(thumbPath.c_str());
  if (ram) return String("ram-thumb:") + thumbPath + ":" + String(static_cast<long>(ram.modified()));
  if (!m.logoPath.length() || !LittleFS.exists(m.logoPath)) {
    return String("placeholder:") + m.station;
  }

  if (thumbPath.length() && LittleFS.exists(thumbPath)) {
    return String("thumb:") + thumbPath;
  }

  if (m.playing) {
    return String("placeholder:") + m.station + ":" + m.logoPath;
  }

  return String("source:") + m.logoPath;
}

static bool readyArtKey(const String& key) {
  return key.startsWith("memory:") || key.startsWith("ram-thumb:") || key.startsWith("thumb:") || key.startsWith("source:");
}

static void drawVolumeFooter(const DisplayModel& m);

static DisplayFooterMode footerMode() {
  const auto saved = AppConfig::instance().lcdFooterMode();
#if HAS_TOUCH
  if (temporaryToolbar || touchGuideVisible) return DisplayFooterMode::Controls;
#endif
  return saved == DisplayFooterMode::Controls && !touchReady ? DisplayFooterMode::Spectrum : saved;
}

static bool audioFooterMode() {
  return footerMode() == DisplayFooterMode::Vu || footerMode() == DisplayFooterMode::Spectrum;
}

static bool vuSymmetricStyle() {
  return AppConfig::instance().displayVuStyleId == DisplayVuStyle::Symmetric;
}

static bool vuClassicStyle() {
  return AppConfig::instance().displayVuStyleId == DisplayVuStyle::Classic;
}

static uint8_t footerKeyFor(DisplayFooterMode mode) {
  uint8_t key = static_cast<uint8_t>(mode);
  if (mode == DisplayFooterMode::Vu) {
    key |= static_cast<uint8_t>(AppConfig::instance().displayVuStyleId) << 4;
  }
  return key;
}
static uint8_t footerRenderKey() {
#if HAS_TOUCH
  if (touchGuideVisible) return 0xf0 + touchGuidePage; // Repaint only the strip on page changes.
#endif
  return footerKeyFor(footerMode());
}

static uint8_t triWave8(uint16_t x) {
  x &= 0xFF;
  return x < 128 ? static_cast<uint8_t>(x * 2) : static_cast<uint8_t>((255 - x) * 2);
}

static bool vuBarsHaveSignal() {
  for (int i = 0; i < VU_BAR_COUNT; ++i) {
    if (vuBars[i] > 0) return true;
  }
  return false;
}

static void resetRenderedVuMeter() {
  for (int i = 0; i < VU_BAR_COUNT; ++i) {
    renderedVuBars[i] = 0;
  }
  vuRendered = false;
  vuRenderedStyleKey = 255;
  vuRenderedClearY = 0;
  vuRenderedClearH = 0;
}

static void clearVuBars() {
  for (int i = 0; i < VU_BAR_COUNT; ++i) {
    vuBars[i] = 0;
  }
  spectrumEnvelope.fill(0);
  spectrumRhythm.fill({});
  hasSpectrumMeasurement = false;
  lastSpectrumSampleMs = 0;
  lastSpectrumGeneration = 0;
  lastSpectrumEnvelopeMs = 0;
}

static void setSpectrumDisplayVisibility(bool visible) {
  if (spectrumDisplayVisible != visible) {
    spectrumDisplayVisible = visible;
    clearVuBars();
  }
  AudioSpectrum::instance().setDisplayVisible(visible);
}

static void resetVuAutoScale() {
  vuRefLevel = 80;
  vuChannelL = {};
  vuChannelR = {};
  vuAutoIdleFrames = 0;
  lastVuLevelL = 0;
  lastVuLevelR = 0;
  vuMotionL = 0;
  vuMotionR = 0;
  lastVuEnvelopeMs = 0;
  lastVuRefReleaseMs = millis();
}

static void updateVuAutoScale(uint8_t& left, uint8_t& right, uint32_t now) {
  const uint32_t elapsed = lastVuEnvelopeMs ? now - lastVuEnvelopeMs : VuDynamics::FrameMs;
  lastVuEnvelopeMs = now;
  const uint8_t peak = max(left, right);
  if (peak > 2) {
    vuAutoIdleFrames = 0;
    vuRefLevel = max<uint16_t>(vuRefLevel, peak);
    if (now - lastVuRefReleaseMs >= 2000) {
      lastVuRefReleaseMs = now;
      if (vuRefLevel > 60) vuRefLevel = max<uint16_t>(peak, vuRefLevel - 10);
    }
  } else if (vuAutoIdleFrames < 20) {
    ++vuAutoIdleFrames;
    if (vuAutoIdleFrames == 20) vuRefLevel = 80;
  }
  left = vuChannelL.update(left, vuRefLevel, elapsed);
  right = vuChannelR.update(right, vuRefLevel, elapsed);
}

static void updateVuMotion(uint8_t left, uint8_t right, bool hasSignal) {
  if (!hasSignal) {
    vuMotionL = vuMotionL > 8 ? vuMotionL - 8 : 0;
    vuMotionR = vuMotionR > 8 ? vuMotionR - 8 : 0;
    lastVuLevelL = 0;
    lastVuLevelR = 0;
    return;
  }

  uint8_t deltaL = left > lastVuLevelL ? left - lastVuLevelL : lastVuLevelL - left;
  uint8_t deltaR = right > lastVuLevelR ? right - lastVuLevelR : lastVuLevelR - right;
  vuMotionL = max<int>(vuMotionL * 2 / 3, min<int>(64, deltaL * 3));
  vuMotionR = max<int>(vuMotionR * 2 / 3, min<int>(64, deltaR * 3));
  lastVuLevelL = left;
  lastVuLevelR = right;
}

static uint8_t shapedVuHeight(uint8_t level, int index, uint8_t maxHeight, uint8_t motion) {
  if (level <= 2) return 0;
  uint8_t seed = kVuSeed[index % VU_BAR_COUNT];
  uint8_t contour = kVuShape[index % VU_BAR_COUNT];
  // Modulate the existing contour with the actual change in signal,
  // independent of a slowly advancing animation phase.
  int16_t shape = static_cast<int16_t>(contour) + ((int(seed) - 128) * min<uint8_t>(motion, 48)) / 160;
  shape = constrain(shape, 76, 246);
  uint32_t shaped = static_cast<uint32_t>(level) * static_cast<uint16_t>(shape) * maxHeight;
  uint8_t target = static_cast<uint8_t>(min<uint32_t>(maxHeight, shaped / (127UL * 255UL)));
  return target > 0 ? max<uint8_t>(VU_MIN_H, target) : 0;
}

static uint8_t classicVuHeightForIndex(int index, uint8_t maxHeight) {
  uint8_t shape = kVuShape[index % VU_BAR_COUNT];
  uint8_t minHeight = max<uint8_t>(VU_MIN_H + 2, maxHeight / 4);
  uint32_t scaled = static_cast<uint32_t>(shape) * (maxHeight - minHeight);
  return min<uint8_t>(maxHeight, minHeight + scaled / 255);
}

static uint8_t classicVuActiveBars(uint8_t level) {
  static constexpr uint8_t kNoiseFloor = 5;
  const int half = VU_HALF_COUNT;
  if (level <= kNoiseFloor) return 0;

  float normalized = static_cast<float>(level - kNoiseFloor) / static_cast<float>(127 - kNoiseFloor);
  uint8_t bars = static_cast<uint8_t>(roundf((normalized + sqrtf(normalized)) * (half / 2.0f)));
  return min<uint8_t>(half, bars);
}

static bool updateVuBars(bool playing) {
  const AudioMeterSnapshot meter = AudioMeter::instance().takeFrame();
  const uint32_t now = millis();
  const bool fresh = meter.active && playing && now - meter.updatedMs < 150;
  uint8_t left = fresh ? meter.left : 0;
  uint8_t right = fresh ? meter.right : 0;
  updateVuAutoScale(left, right, now);
  const bool signal = max(left, right) > 2;
  updateVuMotion(left, right, signal);
  const bool classic = vuClassicStyle();
  const uint8_t maxHeight = (vuSymmetricStyle() || classic) ? VU_SYMMETRIC_MAX_H : VU_MAX_H;
  const uint8_t leftBars = classic ? classicVuActiveBars(left) : VU_HALF_COUNT;
  const uint8_t rightBars = classic ? classicVuActiveBars(right) : VU_HALF_COUNT;

  bool changed = false;
  for (int i = 0; i < VU_BAR_COUNT; ++i) {
    const bool isLeft = i < VU_HALF_COUNT;
    const int distance = isLeft ? (classic ? i : VU_HALF_COUNT - 1 - i) : i - VU_HALF_COUNT;
    const auto& channel = isLeft ? vuChannelL : vuChannelR;
    const uint8_t level = channel.level(distance, VU_HALF_COUNT);
    const uint8_t motion = isLeft ? vuMotionL : vuMotionR;
    // The channel is already smoothed in elapsed time, exactly once.
    const uint8_t next = signal && distance < (isLeft ? leftBars : rightBars)
        ? shapedVuHeight(level, i, maxHeight, motion) : 0;
    if (next != vuBars[i]) {
      vuBars[i] = next;
      changed = true;
    }
  }
  return changed || (signal && !vuRendered);
}

static bool updateSpectrumBars(bool playing, AudioSpectrumSnapshot& spectrum) {
  spectrum = AudioSpectrum::instance().snapshot();
  const unsigned long now = millis();
  const bool fresh = playing && SpectrumMath::usableFrame(spectrum.active, now, spectrum.updatedMs);
  const bool initializeEnvelope = !lastSpectrumEnvelopeMs;
  uint32_t elapsedMs = lastSpectrumEnvelopeMs ? now - lastSpectrumEnvelopeMs : SPECTRUM_RENDER_MS;
  const bool rhythmHistoryExpired = elapsedMs > SpectrumMath::FRAME_HOLD_MS;
  const float accentDecay = SpectrumDynamics::accentDecayFactor(elapsedMs);
  const float smallMotionDecay = SpectrumDynamics::smallMotionDecayFactor(elapsedMs);
  // A delayed LCD frame is not a visibility change. Preserve the envelope
  // through a drawing stall instead of clearing every bar at once.
  elapsedMs = min<uint32_t>(elapsedMs, 100);
  lastSpectrumEnvelopeMs = now;
  const bool initializeRhythm = fresh && (rhythmHistoryExpired || !hasSpectrumMeasurement || spectrum.generation != lastSpectrumGeneration);
  const bool newMeasurement = fresh && (initializeRhythm || spectrum.updatedMs != lastSpectrumSampleMs);
  bool changed = false;
  for (size_t i = 0; i < SpectrumMath::BAND_COUNT; ++i) {
    // Detect before sensitivity and pixel rounding; never alter measured dB.
    const float inputLevel = fresh ? SpectrumDynamics::bandDisplayLevel(spectrum.bandDb[i], i) : 0;
    spectrumRhythm[i].update(inputLevel, newMeasurement, initializeRhythm, accentDecay, smallMotionDecay);
    // The same conditioned level drives BOTH the steady envelope and onset
    // detector, uniformly across all bands. Stop still releases towards zero.
    const float level = SpectrumDynamics::steadyLevel(fresh ? spectrumRhythm[i].previousLevel : 0) + spectrumRhythm[i].accent;
    // Reuse the existing fractional envelope for the full visible height.
    // Accents now receive the same short smoothing as the steady component;
    // there is no second, independent steady-envelope release in this path.
    spectrumEnvelope[i] = initializeEnvelope ? level : SpectrumDynamics::smoothRhythmLevel(spectrumEnvelope[i], level, elapsedMs);
    const float displayed = SpectrumDynamics::rhythmicDisplayLevel(spectrumEnvelope[i], 0);
    const uint8_t next = static_cast<uint8_t>(lroundf(displayed * VU_SYMMETRIC_MAX_H / 255.0f));
    const uint8_t current = vuBars[i];
    vuBars[i] = next;
    changed = changed || next != current;
  }
  hasSpectrumMeasurement = fresh;
  if (fresh) {
    lastSpectrumSampleMs = spectrum.updatedMs;
    lastSpectrumGeneration = spectrum.generation;
  }
  for (size_t i = SpectrumMath::BAND_COUNT; i < VU_BAR_COUNT; ++i) vuBars[i] = 0;
  return changed || fresh;
}

struct VuLayout {
  static constexpr uint8_t SpectrumKey = 128;
  bool symmetric = false;
  bool classic = false;
  uint8_t styleKey = 0;
  int meterW = 0;
  int meterX = 0;
  int centerX = 0;
  int axisY = 0;
  int maxH = 0;
  int clearY = 0;
  int clearH = 0;
  int barCount = VU_BAR_COUNT;
  int barWidth = VU_BAR_W;
  int barGap = VU_BAR_GAP;
};

static VuLayout currentVuLayout() {
  const bool spectrum = footerMode() == DisplayFooterMode::Spectrum;
  DisplayVuStyle style = spectrum ? DisplayVuStyle::Symmetric : AppConfig::instance().displayVuStyleId;
  bool symmetric = style == DisplayVuStyle::Symmetric;
  bool classic = style == DisplayVuStyle::Classic;
  VuLayout layout;
  layout.symmetric = symmetric;
  layout.classic = classic;
  layout.styleKey = spectrum ? VuLayout::SpectrumKey : static_cast<uint8_t>(style);
  if (spectrum) {
    // Same complete 24-column grid, thin bars and gaps as the symmetric VU.
    layout.barCount = SpectrumMath::BAND_COUNT;
  }
  layout.meterW = layout.barCount * layout.barWidth + (layout.barCount - 1) * layout.barGap;
  layout.meterX = (SCREEN_W - layout.meterW) / 2;
  layout.centerX = layout.meterX + layout.meterW / 2;
  layout.axisY = (symmetric || classic) ? VU_SYMMETRIC_CENTER_Y : VU_BASELINE_Y;
  layout.maxH = (symmetric || classic) ? VU_SYMMETRIC_MAX_H : VU_MAX_H;
  layout.clearY = FOOTER_REGION_Y;
  layout.clearH = FOOTER_REGION_H;
  return layout;
}

static int vuBarXInLayout(const VuLayout& layout, int index) {
  if (!layout.classic) {
    return layout.meterX + index * (layout.barWidth + layout.barGap);
  }
  const int half = VU_BAR_COUNT / 2;
  const int centerGapLeft = VU_BAR_GAP / 2;
  if (index < half) {
    return layout.centerX - centerGapLeft - (index + 1) * VU_BAR_W - index * VU_BAR_GAP;
  }
  const int rightIndex = index - half;
  return layout.centerX + (VU_BAR_GAP - centerGapLeft) + rightIndex * (VU_BAR_W + VU_BAR_GAP);
}

static uint16_t vuBarColor() {
  // Bar height already represents the signal level. Keep every active bar on
  // the exact theme accent instead of mixing it with the background/text;
  // those mixes made red pastel in dark mode and grey-black in light mode.
  return cAccent;
}

static void drawVuBarInLayout(const VuLayout& layout, int index, int height) {
  if (height <= 0) return;
  height = min<int>(height, layout.maxH);

  int x = vuBarXInLayout(layout, index);
  int y = layout.axisY - height;
  int barH = (layout.symmetric || layout.classic) ? height * 2 + 1 : height;
  // A fixed three-pixel radius can paint below the axis on a short upright bar.
  const int radius = layout.symmetric || layout.classic ? 3 : min(3, barH >> 1);
  lcd.fillRoundRect(x, y, layout.barWidth, barH, radius, vuBarColor());
}

static void drawVuBaselineInLayout(const VuLayout& layout, int x, int w) {
  const uint16_t base = blend565(cLine, cBg, 150);
  lcd.drawFastHLine(x, layout.axisY, w, base);
}

static void drawMeterBarBuffered(const VuLayout& layout, int index, int height, int oldHeight) {
  // Compose ONE column off-screen. Erasing a shrinking cap directly on the
  // LCD briefly blanked pixels that the new rounded cap immediately restored.
  // A fixed stack buffer avoids heap/PSRAM allocation and full-screen sprites.
  const bool centered = layout.symmetric || layout.classic;
  // Cover both rounded ends, including the old cap on a falling edge.
  const int extent = min(layout.maxH, max(oldHeight, height) + 3);
  const int bufferH = (centered ? extent * 2 : extent) + 1;
  uint16_t pixels[VU_BAR_W * (VU_MAX_H + 1) + 1];
  lgfx::LGFX_Sprite bar(&lcd);
  bar.setBuffer(pixels, VU_BAR_W, bufferH, 16);
  const int top = layout.axisY - extent;
  for (int row = 0; row < bufferH; ++row) {
    const uint16_t color = playerSurfaceColorAtY(top + row);
    const uint16_t wire = (color << 8) | (color >> 8);
    // This buffer already belongs to us. Fill it directly rather than call
    // the graphics engine 65 times per column (1560 calls per full frame).
    // Keep its wire byte order: the rounded cap and LCD transfer use it too.
    for (int x = 0; x < VU_BAR_W; ++x) pixels[row * VU_BAR_W + x] = wire;
  }
  if (!layout.classic) bar.drawFastHLine(0, extent, VU_BAR_W, blend565(cLine, cBg, 150));
  height = constrain(height, 0, layout.maxH);
  if (height > 0) {
    const int radius = centered ? 3 : min(3, height >> 1);
    bar.fillRoundRect(0, extent - height, VU_BAR_W, centered ? height * 2 + 1 : height, radius, vuBarColor());
  }
  // Sprite pixels are already in wire RGB565 order. A synchronous transfer
  // sends the final background + baseline + cap, with no intermediate erase.
  lcd.setAddrWindow(vuBarXInLayout(layout, index), top, VU_BAR_W, bufferH);
  lcd.writePixels(pixels, VU_BAR_W * bufferH, false);
}

#if DISPLAY_DRIVER == DISPLAY_ST7796
// One contiguous RGB565 window per spectrum frame. A column-only update
// never touches the gaps or the pixels above a quiet band. Compose each
// scanline completely before sending it, including the original gradient.
static void drawSpectrumFrame(const VuLayout& layout, bool full) {
  const int top = full ? layout.clearY : layout.axisY - layout.maxH;
  const int bottom = full ? layout.clearY + layout.clearH : layout.axisY + layout.maxH + 1;
  const uint16_t ink = Msp4031Color::correct(vuBarColor());
  const uint16_t base = Msp4031Color::correct(blend565(cLine, cBg, 150));
  alignas(4) lgfx::swap565_t pixels[2][SCREEN_W + 2];
  lgfx::LGFX_Sprite rows[2];
  for (int i = 0; i < 2; ++i) rows[i].setBuffer(pixels[i], SCREEN_W, 1, 16);

  lcd.startWrite();
  lcd.waitDMA();
  lcd.setSpectrumWindow(top, bottom - top);
  for (int y = top; y < bottom; ++y) {
    const int slot = (y - top) & 1;
    auto& row = rows[slot];
    row.fillScreen(Msp4031Color::correct(playerSurfaceColorAtY(y)));
    if (y == layout.axisY) row.drawFastHLine(layout.meterX, 0, layout.meterW, base);
    const int distance = abs(y - layout.axisY);
    for (int i = 0; i < layout.barCount; ++i) {
      const int height = min<int>(vuBars[i], layout.maxH);
      // The shortest rounded bar extends one pixel past either end.
      if (!height || distance > height + 1) continue;
      const int x = vuBarXInLayout(layout, i);
      if (distance + 3 <= height) row.drawFastHLine(x, 0, layout.barWidth, ink);
      else row.fillRoundRect(x, layout.axisY - height - y, layout.barWidth, 2 * height + 1, 3, ink);
    }
    // While this row was composed DMA could read the other row. Finish
    // that transfer before submitting this one and reusing its predecessor.
    lcd.waitDMA();
    lcd.writePreparedDMA(pixels[slot], SCREEN_W);
  }
  lcd.waitDMA();
  lcd.endWrite();
}
#endif

static void clearRenderedVuArea(const VuLayout& layout) {
  lcd.startWrite();
  if (vuRendered && vuRenderedClearH > 0) {
    int y = min(layout.clearY, vuRenderedClearY);
    int bottom = max(layout.clearY + layout.clearH, vuRenderedClearY + vuRenderedClearH);
    drawPlayerSurfaceRegion(0, y, SCREEN_W, bottom - y);
  } else {
    drawPlayerSurfaceRegion(0, layout.clearY, SCREEN_W, layout.clearH);
  }
  lcd.endWrite();
  resetRenderedVuMeter();
}

static void rememberVuLayout(const VuLayout& layout) {
  vuRendered = true;
  vuRenderedStyleKey = layout.styleKey;
  vuRenderedClearY = layout.clearY;
  vuRenderedClearH = layout.clearH;
}

// Count completed frames with changed pixels, excluding static idle passes.
static std::atomic<uint32_t> vuFrames{0}, spectrumFrames{0};
uint32_t Display::meterFrames(bool spectrum) {
  return (spectrum ? spectrumFrames : vuFrames).load(std::memory_order_relaxed);
}

static void drawVuMeter(const DisplayModel& m, bool forceFull = false) {
  if (footerVolume.active) return;
  VuLayout layout = currentVuLayout();
  if (vuRendered && vuRenderedStyleKey != layout.styleKey) clearVuBars();
  const bool spectrum = layout.styleKey == VuLayout::SpectrumKey;
  const bool spectrumRelease = spectrum && vuBarsHaveSignal();
  if (!m.playing && !spectrumRelease) {
    clearVuBars();
    if (vuRendered || forceFull) {
      clearRenderedVuArea(layout);
    }
    return;
  }

  forceFull = forceFull ||
              !vuRendered ||
              vuRenderedStyleKey != layout.styleKey ||
              vuRenderedClearY != layout.clearY ||
              vuRenderedClearH != layout.clearH;

#if DISPLAY_DRIVER == DISPLAY_ST7796
  if (spectrum) {
    if (!forceFull && std::equal(vuBars, vuBars + layout.barCount, renderedVuBars)) return;
    drawSpectrumFrame(layout, forceFull);
    std::copy_n(vuBars, layout.barCount, renderedVuBars);
    rememberVuLayout(layout);
    if (!forceFull) spectrumFrames.fetch_add(1, std::memory_order_relaxed);
    return;
  }
#endif

  if (forceFull) {
    clearRenderedVuArea(layout);
    lcd.startWrite();
    if (!layout.classic) {
      drawVuBaselineInLayout(layout, layout.meterX, layout.meterW);
    }
    for (int i = 0; i < layout.barCount; ++i) {
      drawVuBarInLayout(layout, i, vuBars[i]);
      renderedVuBars[i] = vuBars[i];
    }
    lcd.endWrite();
    rememberVuLayout(layout);
    return;
  }

  bool painted = false;
  lcd.startWrite();
  for (int i = 0; i < layout.barCount; ++i) {
    if (renderedVuBars[i] == vuBars[i]) continue;
    drawMeterBarBuffered(layout, i, vuBars[i], renderedVuBars[i]);
    painted = true;
    renderedVuBars[i] = vuBars[i];
  }
  lcd.endWrite();
  if (painted)
    (spectrum ? spectrumFrames : vuFrames).fetch_add(1, std::memory_order_relaxed);
}

static String separatePlayerCredit(String& text) {
  const auto parts = PlayerCaption::credit(text.c_str());
  if (!parts.explicitCredit) return {};
  String credit = "feat. ";
  credit.concat(parts.guest.data(), parts.guest.size());
  String main(parts.main.data(), parts.main.size());
  if (!parts.version.empty()) {
    main += (parts.version.front() == '(' || parts.version.front() == '[') ? " " : " - ";
    main.concat(parts.version.data(), parts.version.size());
  }
  if (!parts.tail.empty()) {
    main += ' ';
    main.concat(parts.tail.data(), parts.tail.size());
  }
  text = std::move(main);
  return credit;
}

static void displayTitleArtist(const DisplayModel& m, String& title, String& artist, String& guest) {
  if (m.streamConnectionState == StreamConnectionState::Failed) {
    title = m.station.length() ? m.station : I18n::current().SIMPLE_RADIO;
    artist = I18n::current().STREAM_FAILED;
    return;
  }
  if (m.playing) {
    if (!m.networkConnected || m.streamConnectionState == StreamConnectionState::WaitingForNetwork) {
      title = m.station.length() ? m.station : I18n::current().SIMPLE_RADIO;
      artist = I18n::current().WIFI_CONNECTION_LOST;
    } else if (m.streamConnectionState == StreamConnectionState::Connecting) {
      title = m.station.length() ? m.station : I18n::current().SIMPLE_RADIO;
      artist = I18n::current().STREAM_CONNECTING;
    } else if (m.streamConnectionState == StreamConnectionState::RetryWaiting) {
      title = m.station.length() ? m.station : I18n::current().SIMPLE_RADIO;
      artist = I18n::current().STREAM_RETRYING;
      if (m.streamConnectFailures > 0) {
        artist += " (" + String(m.streamConnectFailures) + "/5)";
      }
    } else if (m.title.length() || m.artist.length()) {
      title = m.title.length() ? m.title : (m.station.length() ? m.station : I18n::current().SIMPLE_RADIO);
      artist = m.artist;
      if (m.title.length()) guest = separatePlayerCredit(title);
      if (!guest.length() && artist.length()) guest = separatePlayerCredit(artist);
    } else {
      title = m.station.length() ? m.station : I18n::current().SIMPLE_RADIO;
      artist = "";
    }
  } else {
    title = m.station.length() ? m.station : I18n::current().SIMPLE_RADIO;
    artist = I18n::current().PLAYBACK_PAUSED;
  }
}

struct TextBand { int top, height, width; };
using LayoutRect = PlayerLayout::Rect;
static constexpr int CAPTION_PAD = sx(4);
static LayoutRect paintedCaption{};

static LayoutRect captionRect(int growth, const TextBand& band, int availableWidth) {
  return {INFO_X + growth - CAPTION_PAD, INFO_REGION_Y + infoShiftY(growth) + band.top,
          min(availableWidth, band.width) + 2 * CAPTION_PAD, band.height};
}

// The normal and expanded artwork each have a separate, pre-rendered
// caption. Preparing the hidden one must never move the visible text.
struct CaptionScroll {
  struct Strip {
    String text;
    const LcdFont* font;
    int y, travel, offset;
    uint16_t color;
  } strips[3]; // At most the last line of each field can overflow.
  int count = 0;
  uint32_t started = 0;

  void restart(uint32_t now) {
    started = now;
    for (int i = 0; i < count; ++i) strips[i].offset = 0;
  }
};
static CaptionScroll captionScroll[2];

static const LcdFont& captionFont(PlayerCaption::Face face) {
  switch (face) {
    case PlayerCaption::Face::Heading: return kLcdFontTitle;
    case PlayerCaption::Face::Artist: return kLcdFontArtist;
    case PlayerCaption::Face::Medium: return kLcdFontMedium;
    default: return kLcdFontSmall;
  }
}

static TextBand drawInfoContents(const DisplayModel& m, lgfx::LovyanGFX& surface, int x, int top, int width,
                                 uint8_t opacity = 255, CaptionScroll* scroll = nullptr) {
  using namespace PlayerCaption;
  String title, artist, guest;
  displayTitleArtist(m, title, artist, guest);
  title = lcdSafeText(std::move(title));
  artist = lcdSafeText(std::move(artist));
  guest = lcdSafeText(std::move(guest));
  const auto plan = layout(title.c_str(), artist.c_str(), guest.c_str(), width, INFO_REGION_H - sy(8), COMPACT_LCD,
      [](std::string_view text, Face face) { return uiTextSpanWidth(text, captionFont(face)); },
      [](Face face) { return fontLineHeight(captionFont(face)); });
  const int firstLine = max(0, (INFO_REGION_H - plan.height) / 2);
  if (scroll) scroll->count = 0;
  int widest = 0;
  for (int i = 0; i < plan.count; ++i) {
    const auto& row = plan.rows[i];
    const auto& font = captionFont(row.face);
    const int y = firstLine + row.y;
    const uint16_t ink = row.field == Field::Title ? cText :
                         row.field == Field::Artist ? cAccent : blend565(cText, cMuted, 100);
    const uint16_t color = blend565(ink, cBg, opacity);
    String text(row.text.data(), row.text.size());
    if (row.width <= width) {
      drawUiText(text, x, top + y, font, color, cBg, top_left, surface);
    } else {
      drawUiTextClipped(text, x, top + y, font, color, cBg, x, top + y, width, fontLineHeight(font), surface);
      if (scroll) scroll->strips[scroll->count++] = {std::move(text), &font, y, row.width - width, 0, ink};
    }
    widest = max(widest, min(width, row.width));
  }
  if (scroll) scroll->restart(millis());
  const int bandTop = max(0, firstLine - sy(4));
  return {bandTop, min(INFO_REGION_H, firstLine + plan.height + sy(4)) - bandTop, widest};
}

static void invalidateSlideCaptions();

static void drawInfoRegion(const DisplayModel& m) {
  invalidateSlideCaptions();
  // Keep new metadata for the return transition without overwriting the level.
  if (levelFeedbackActive()) return;
  const int growth = playerLayout.position;
  const int top = INFO_REGION_Y + infoShiftY(growth);
  drawPlayerSurfaceRegion(INFO_REGION_X + growth, top, INFO_REGION_W - growth, INFO_REGION_H);
  const auto band = drawInfoContents(m, lcd, INFO_X + growth, top, INFO_W - growth, 255,
                                     &captionScroll[growth != 0]);
  paintedCaption = captionRect(growth, band, INFO_W - growth);
}

// ILI9488 SPI always transfers three bytes per pixel, even with a 16-bit
// application palette. Use the panel's exact wire format on both paths.
#if DISPLAY_DRIVER == DISPLAY_ILI9488
using SlidePixel = lgfx::bgr888_t;
#else
using SlidePixel = lgfx::swap565_t;
#endif
static_assert(sizeof(SlidePixel) * 8 == SlidePixel::bits);

static SlidePixel slidePixel(uint16_t color) {
  SlidePixel pixel;
  pixel = lgfx::rgb565_t(color);
  return pixel;
}

// Cached planes are sent directly by DMA. Calibrate their source just once,
// before scaling. Ordinary sprites sharing the scratch buffer stay unmodified.
static void prepareSlidePixels(SlidePixel* pixels, int count) {
#if DISPLAY_DRIVER == DISPLAY_ST7796
  for (int i = 0; i < count; ++i)
    pixels[i].raw = Msp4031Color::correctWire(pixels[i].raw);
#else
  (void)pixels;
  (void)count;
#endif
}

static SlidePixel preparedSlidePixel(uint16_t color) {
#if DISPLAY_DRIVER == DISPLAY_ST7796
  color = Msp4031Color::correct(color);
#endif
  return slidePixel(color);
}

static Display::LayoutTiming completedLayout;
static portMUX_TYPE layoutTimingMux = portMUX_INITIALIZER_UNLOCKED;

Display::LayoutTiming Display::lastLayoutTiming() {
  portENTER_CRITICAL(&layoutTimingMux);
  const LayoutTiming result = completedLayout;
  portEXIT_CRITICAL(&layoutTimingMux);
  return result;
}

// Only the current artwork is kept. Build the small set of wire-ready sizes a
// few rows at a time between ordinary display updates. The audio task retains
// priority. The direct renderer remains available on boards with less PSRAM.
struct PlayerSlide {
  static constexpr int Steps = PlayerLayout::Steps;
  static constexpr int ArtStride = ART_SIZE + 2 * ART_FRAME;
  static constexpr int PictureSide = EXPANDED_ART_SIZE + 2 * ART_FRAME;
  static constexpr PlayerLayout::ScaleTable<ART_SIZE, ART_GROWTH, ART_FRAME> scale{};
  static constexpr int PadX = PlayerLayout::growthAt(Steps / 2, ART_GROWTH)
                            - PlayerLayout::growthAt(Steps / 2 - 1, ART_GROWTH);
  static constexpr int PadY = (PadX * infoShiftY(ART_GROWTH) + ART_GROWTH - 1) / ART_GROWTH;
  static constexpr int TextStride = INFO_W + 2 * (CAPTION_PAD + PadX);
  static constexpr int TextHeight = INFO_REGION_H + 2 * PadY;
  static constexpr int TextPixels = TextStride * TextHeight;
  static constexpr int FooterPixels = FOOTER_REGION_W * FOOTER_REGION_H;
  static constexpr uint32_t BufferCaps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;

  struct Caption {
    SlidePixel* pixels = nullptr;
    TextBand band{};
    int pitch = 0;
    bool ready = false;
  };
  uint8_t* storage = nullptr;
  SlidePixel* pictures[Steps + 1]{};
  int readyRows[Steps + 1]{};
  Caption captions[2]{};
  SlidePixel* scratch = nullptr;
  const Caption* scratchCaption = nullptr;
  int scratchPitch = 0;
  uint16_t rowColors[TextHeight]{};
  bool scratchIsFooter = false;
  bool running = false;
  Display::LayoutTiming timing{};
  uint32_t lastPaintMs = 0;

  static constexpr int sideAt(int step) {
    return ArtStride + PlayerLayout::growthAt(step, ART_GROWTH);
  }

  static constexpr int pitchAt(int step) {
    // A single native transfer also erases the edge exposed by shrinking.
    return sideAt(step < Steps ? step + 1 : Steps);
  }

  static constexpr size_t planeBytes(int pixels) {
    // DMA cache lines must not overlap a neighbouring plane, even at its tail.
    return (static_cast<size_t>(pixels) * sizeof(SlidePixel) + 4 + 63) & ~size_t(63);
  }

  bool allocate() {
    if (storage) return true;
    const size_t textBytes = planeBytes(TextPixels);
    size_t bytes = 2 * textBytes + planeBytes(TextPixels > FooterPixels ? TextPixels : FooterPixels);
    for (int s = 0; s <= Steps; ++s) bytes += planeBytes(pitchAt(s) * pitchAt(s));
    if (heap_caps_get_free_size(BufferCaps) < bytes + 2 * AlbumArtPolicy::PSRAM_HEADROOM) return false;
    storage = static_cast<uint8_t*>(heap_caps_aligned_alloc(64, bytes, BufferCaps));
    if (!storage) return false;
    uint8_t* next = storage;
    for (int s = 0; s <= Steps; ++s) {
      pictures[s] = reinterpret_cast<SlidePixel*>(next);
      next += planeBytes(pitchAt(s) * pitchAt(s));
    }
    for (auto& caption : captions) {
      caption.pixels = reinterpret_cast<SlidePixel*>(next);
      next += textBytes;
    }
    scratch = reinterpret_cast<SlidePixel*>(next);
    return true;
  }

  void discard() {
    heap_caps_free(storage);
    storage = nullptr;
    running = scratchIsFooter = false;
    invalidateCaptions();
  }

  void invalidateCaptions() {
    for (auto& caption : captions) caption.ready = false;
    for (auto& scroll : captionScroll) scroll.count = 0;
    scratchCaption = nullptr;
  }

  bool captureArt(const DisplayModel& m) {
    if (!allocate()) return false;
    lgfx::LGFX_Sprite canvas;
    canvas.setColorDepth(SlidePixel::depth);
    canvas.setBuffer(pictures[0], pitchAt(0), pitchAt(0));
    for (int y = 0; y < pitchAt(0); ++y)
      std::fill_n(pictures[0] + y * pitchAt(0), pitchAt(0), slidePixel(playerSurfaceColorAtY(ART_Y - ART_FRAME + y)));
    drawArtContents(m, {canvas, ART_FRAME, ART_FRAME, ART_SIZE});
    prepareSlidePixels(pictures[0], pitchAt(0) * pitchAt(0));
    memset(readyRows, 0, sizeof(readyRows));
    readyRows[0] = pitchAt(0);
    scratchIsFooter = false;
    return true;
  }

  void buildRows(int step, int count) {
    const int side = sideAt(step);
    const int pitch = pitchAt(step);
    const int first = readyRows[step], end = min(pitch, first + count);
    if (first == end) return;
    const auto& map = scale.steps[step];
    alignas(4) SlidePixel input[ArtStride], output[PictureSide];
    int previousSource = -1;
    for (int y = first; y < end; ++y) {
      int content = 0;
      if (y < side) {
        if (previousSource != map.source[y]) {
          previousSource = map.source[y];
          memcpy(input, pictures[0] + previousSource * pitchAt(0), sizeof(input));
          for (int i = 0; i < map.spanCount; ++i) {
            const auto& run = map.spans[i];
            memcpy(output + run.dest, input + run.source, run.length * sizeof(SlidePixel));
          }
        }
        content = side;
      }
      std::fill_n(output + content, pitch - content, preparedSlidePixel(playerSurfaceColorAtY(ART_Y - ART_FRAME + y)));
      memcpy(pictures[step] + y * pitch, output, pitch * sizeof(SlidePixel));
    }
    readyRows[step] = end;
  }

  void buildDuringTransfer(int shown, int direction) {
    // DMA reads the packet already submitted. Only write to subsequent planes
    // and recheck the bus after a short batch so the next packet can start.
    for (int step = shown + direction; step >= 0 && step <= Steps; step += direction) {
      while (readyRows[step] < pitchAt(step)) {
        if (!lcd.dmaBusy()) return;
        buildRows(step, 8);
      }
    }
  }

  void captureText(const DisplayModel& m, int target) {
    Caption& caption = captions[target != 0];
    if (scratchCaption == &caption) scratchCaption = nullptr;
    lgfx::LGFX_Sprite canvas;
    canvas.setColorDepth(SlidePixel::depth);
    canvas.setBuffer(caption.pixels, TextStride, TextHeight);
    canvas.fillSprite(cBg);
    caption.band = drawInfoContents(m, canvas, CAPTION_PAD + PadX, PadY, INFO_W - target, 255,
                                    &captionScroll[target != 0]);
    caption.pitch = captionRect(target, caption.band, INFO_W - target).w + 2 * PadX;
    // Pack the ink band once so ordinary captions can go straight to SPI.
    for (int y = 0; y < caption.band.height + 2 * PadY; ++y) {
      memmove(caption.pixels + y * caption.pitch, caption.pixels + (caption.band.top + y) * TextStride,
              caption.pitch * sizeof(SlidePixel));
    }
    prepareSlidePixels(caption.pixels, caption.pitch * (caption.band.height + 2 * PadY));
    caption.ready = true;
  }

  void buildBlankFooter() {
    if (scratchIsFooter) return;
    scratchCaption = nullptr;
    alignas(4) SlidePixel row[FOOTER_REGION_W];
    uint16_t last = 0;
    for (int y = 0; y < FOOTER_REGION_H; ++y) {
      const uint16_t color = playerSurfaceColorAtY(FOOTER_REGION_Y + y);
      if (!y || last != color) {
        std::fill_n(row, FOOTER_REGION_W, preparedSlidePixel(color));
        last = color;
      }
      memcpy(scratch + y * FOOTER_REGION_W, row, sizeof(row));
    }
    scratchIsFooter = true;
  }

  void warm(const DisplayModel& m) {
    if (!storage) return;
    if (levelFeedbackActive()) return;
    const bool expanded = playerLayout.position != 0;
    const int target = expanded ? 0 : ART_GROWTH;
    if (!captions[target != 0].ready) { captureText(m, target); return; }
    if (!expanded && !scratchIsFooter) { buildBlankFooter(); return; }
    for (int i = 1; i <= Steps; ++i) {
      const int s = expanded ? Steps - i : i;
      if (readyRows[s] < pitchAt(s)) { buildRows(s, 20); return; }
    }
  }

  bool prepare(const DisplayModel& m, int target) {
    if (!storage) return false;
    if (!captions[target != 0].ready) captureText(m, target);
    running = true;
    return true;
  }

  static LayoutRect artRect(int growth) {
    return {ART_X - ART_FRAME, ART_Y - ART_FRAME, ArtStride + growth, ArtStride + growth};
  }

  static LayoutRect picturePacketRect(int step) {
    return {ART_X - ART_FRAME, ART_Y - ART_FRAME, pitchAt(step), pitchAt(step)};
  }

  static void send(LayoutRect rect, const SlidePixel* pixels) {
    lcd.waitDMA();
    lcd.setAddrWindow(rect.x, rect.y, rect.w, rect.h);
    lcd.writePixelsDMA(pixels, rect.w * rect.h);
  }

  static void sendPrepared(LayoutRect rect, const SlidePixel* pixels) {
#if DISPLAY_DRIVER == DISPLAY_ST7796
    lcd.waitDMA();
    lcd.setAddrWindow(rect.x, rect.y, rect.w, rect.h);
    lcd.writePreparedDMA(pixels, rect.w * rect.h);
#else
    send(rect, pixels);
#endif
  }

  void clearFooter() {
    buildBlankFooter();
    lcd.startWrite();
    sendPrepared({FOOTER_REGION_X, FOOTER_REGION_Y, FOOTER_REGION_W, FOOTER_REGION_H}, scratch);
    buildDuringTransfer(0, 1);
    lcd.waitDMA();
    lcd.endWrite();
  }

  const SlidePixel* captionPacket(const Caption& caption, LayoutRect rect) {
    bool flat = rect.w == caption.pitch;
    for (int y = 0; flat && y < rect.h; ++y) flat = playerSurfaceColorAtY(rect.y + y) == cBg;
    if (flat) return caption.pixels;
    scratchIsFooter = false;
    const bool samePixels = scratchCaption == &caption && scratchPitch == rect.w;
    const int count = rect.w == caption.pitch ? rect.w : rect.w - PadX;
    const uint32_t inkBackground = static_cast<uint32_t>(preparedSlidePixel(cBg));
    for (int y = 0; y < rect.h; ++y) {
      const uint16_t color = playerSurfaceColorAtY(rect.y + y);
      if (samePixels && rowColors[y] == color) continue;
      rowColors[y] = color;
      const SlidePixel* src = caption.pixels + y * caption.pitch;
      SlidePixel* dest = scratch + y * rect.w;
      const SlidePixel bg = preparedSlidePixel(color);
      if (color == cBg) {
        memcpy(dest, src, count * sizeof(SlidePixel));
      } else {
        for (int x = 0; x < count; ++x)
          dest[x] = static_cast<uint32_t>(src[x]) == inkBackground ? bg : src[x];
      }
      std::fill_n(dest + count, rect.w - count, bg);
    }
    scratchCaption = &caption;
    scratchPitch = rect.w;
    return scratch;
  }

  void paint(int previous) {
    const uint32_t drawStart = millis();
    const int growth = playerLayout.position;
    const int step = playerLayout.step;
    const Caption& ink = captions[playerLayout.target != 0];
    const LayoutRect picture = picturePacketRect(step);
    const LayoutRect caption = captionRect(growth, ink.band, INFO_W - max(growth, playerLayout.target));
    const LayoutRect padded{caption.x - PadX, caption.y - PadY, caption.w + 2 * PadX, caption.h + 2 * PadY};
    if (readyRows[step] < pitchAt(step)) ++timing.coldFrames;
    buildRows(step, PictureSide); // also handles a toggle immediately after a new cover
    lcd.startWrite();
    PlayerLayout::clearUncovered(artRect(previous), picture, drawPlayerSurfaceRegion);
    PlayerLayout::clearUncovered(paintedCaption, padded, drawPlayerSurfaceRegion);
    sendPrepared(picture, pictures[step]);
    const SlidePixel* text = captionPacket(ink, padded);
    const int direction = playerLayout.target ? 1 : -1;
    buildDuringTransfer(step, direction);
    sendPrepared(padded, text);
    buildDuringTransfer(step, direction);
    lcd.waitDMA();
    lcd.endWrite();
    paintedCaption = caption;

    const uint32_t now = millis();
    if (!timing.frames) timing.firstMs = timing.prepareMs + now - lastPaintMs;
    else timing.maxGapMs = max(timing.maxGapMs, now - lastPaintMs);
    ++timing.frames;
    timing.maxDrawMs = max(timing.maxDrawMs, now - drawStart);
    lastPaintMs = now;
    if (!playerLayout.active()) {
      captionScroll[growth != 0].restart(now);
      timing.motionMs = now - playerLayout.started;
      portENTER_CRITICAL(&layoutTimingMux);
      timing.sequence = completedLayout.sequence + 1;
      completedLayout = timing;
      portEXIT_CRITICAL(&layoutTimingMux);
    }
  }

  void beginTiming(uint32_t requestMs) {
    timing = {};
    lastPaintMs = playerLayout.started;
    timing.prepareMs = lastPaintMs - requestMs;
  }
};

static PlayerSlide playerSlide;

static void invalidateSlideCaptions() { playerSlide.invalidateCaptions(); }

static void drawArt(const DisplayModel& m) {
  const int growth = playerLayout.position;
  if (!playerSlide.captureArt(m)) {
    drawPlayerSurfaceRegion(ART_REGION_X, ART_REGION_Y, ART_REGION_W + growth, ART_REGION_H + growth);
    drawArtContents(m, {lcd, ART_X, ART_Y, ART_SIZE + growth});
    return;
  }
  const int step = playerLayout.step;
  playerSlide.buildRows(step, PlayerSlide::PictureSide);
  lcd.startWrite();
  PlayerSlide::sendPrepared(PlayerSlide::picturePacketRect(step), playerSlide.pictures[step]);
  playerSlide.buildDuringTransfer(step, step == 0 ? 1 : -1);
  lcd.waitDMA();
  lcd.endWrite();
}

static int growthForFooter(uint8_t key) {
  if (footerVolume.active) return 0;
#if HAS_TOUCH
  if (playerLight.motion.active && !playerLayout.active()) return playerLayout.position;
#endif
  return key == static_cast<uint8_t>(DisplayFooterMode::Off) ? ART_GROWTH : 0;
}

void Display::drawArtIfNeeded(const DisplayModel& m, bool force) {
  // Keep the source immutable through a zoom. Publish the latest cover once
  // at the endpoint, even when the player model does not change again.
  if (playerSlide.running && !force) {
    deferredArtworkRefresh = true;
    return;
  }
  deferredArtworkRefresh = false;
  String beforeKey = artRenderKeyFor(m);
  if (!force && beforeKey == lastRenderedArtKey) return;

  drawArt(m);
  lastRenderedArtKey = artRenderKeyFor(m);
}

static void paintPlayerStrip(const String& text, int offset, const LcdFont& font, uint16_t color,
                             int left, int top, int width) {
  const int pitch = (width + 3) & ~3;
  const int height = fontLineHeight(font);
  if (!playerSlide.storage) {
    drawPlayerSurfaceRegion(left, top, width, height);
    drawUiTextClipped(text, left - offset, top, font, color, cBg, left, top, width, height);
    return;
  }
  // Reuse the idle transition plane. Composite only the text strip so the
  // background never flashes between the erase and the next position.
  playerSlide.scratchCaption = nullptr;
  playerSlide.scratchIsFooter = false;
  lgfx::LGFX_Sprite line;
  line.setColorDepth(SlidePixel::depth);
  line.setBuffer(playerSlide.scratch, pitch, height);
  for (int row = 0; row < height; ++row)
    std::fill_n(playerSlide.scratch + row * pitch, pitch, slidePixel(playerSurfaceColorAtY(top + row)));
  drawUiTextOnSprite(line, text, -offset, 0, font, color, cBg, width, height);
  lcd.startWrite();
  PlayerSlide::send({left, top, pitch, height}, playerSlide.scratch);
  lcd.waitDMA();
  lcd.endWrite();
}

static void tickPlayerCaption(uint32_t now) {
  const int growth = playerLayout.position;
  auto& scroll = captionScroll[growth != 0];
  for (int i = 0; i < scroll.count; ++i) {
    auto& strip = scroll.strips[i];
    const int offset = StationPickerPolicy::textOffset(now - scroll.started, strip.travel, COMPACT_LCD);
    if (offset == strip.offset) continue;
    strip.offset = offset;
    paintPlayerStrip(strip.text, offset, *strip.font, strip.color, INFO_X + growth,
                     INFO_REGION_Y + infoShiftY(growth) + strip.y, INFO_W - growth);
  }
}

namespace StationFooter {
constexpr int width = SCREEN_W - sx(44);
constexpr int left = (SCREEN_W - width) / 2;
constexpr uint32_t holdMs = 1400;
constexpr uint32_t stepMs = COMPACT_LCD ? 54 : 36;
String text;
int travel = 0, offset = 0, direction = 1;
uint32_t due = 0;

static void paint() {
  const LcdFont& font = *uiFontForSize(3);
  paintPlayerStrip(text, offset, font, cAccent, left, FOOTER_TEXT_CENTER_Y - fontLineHeight(font) / 2, width);
}

static void tick(uint32_t now) {
  if (!travel || static_cast<int32_t>(now - due) < 0) return;
  offset += direction;
  const bool atEnd = offset == travel || offset == 0;
  if (atEnd) direction = -direction;
  due = now + (atEnd ? holdMs : stepMs);
  paint();
}
}

static void drawStationFooter(const DisplayModel& m) {
  drawPlayerSurfaceRegion(FOOTER_REGION_X, FOOTER_REGION_Y, FOOTER_REGION_W, FOOTER_REGION_H);
  resetRenderedVuMeter();

  setUiFont(3);
  StationFooter::text = lcdSafeText(m.station.length() ? m.station : I18n::current().NO_STATION);
  StationFooter::offset = 0;
  StationFooter::direction = 1;
  StationFooter::travel = max<int>(0, uiTextWidth(StationFooter::text) - StationFooter::width);
  StationFooter::due = millis() + StationFooter::holdMs;
  if (StationFooter::travel) StationFooter::paint();
  else drawUiText(StationFooter::text, SCREEN_W / 2, FOOTER_TEXT_CENTER_Y,
                  *currentUiFont, cAccent, cBg, middle_center);
}

static void resetDateTimeFooter() {
  dateTimeFooterMinuteStamp = -1;
  dateTimeFooterLastCheckMs = 0;
  dateTimeFooterRendered = false;
}

static int32_t footerDateTimeMinuteStamp(const struct tm& timeinfo, bool haveTime) {
  if (!haveTime) return -1;
  return (timeinfo.tm_year * 366L + timeinfo.tm_yday) * 1440L + timeinfo.tm_hour * 60L + timeinfo.tm_min;
}

static String footerDateTimeText(const struct tm& timeinfo, bool haveTime) {
  if (!haveTime) return I18n::current().TIME_SYNC;

  int year = constrain(timeinfo.tm_year + 1900, 0, 9999);
  int month = constrain(timeinfo.tm_mon + 1, 1, 12);
  int day = constrain(timeinfo.tm_mday, 1, 31);
  int hour = constrain(timeinfo.tm_hour, 0, 23);
  int minute = constrain(timeinfo.tm_min, 0, 59);
  char out[28];

  if (strcmp(I18n::current().LANGUAGE_CODE, "hu") == 0) {
    snprintf(out, sizeof(out), "%04d.%02d.%02d.  %02d:%02d", year, month, day, hour, minute);
  } else {
    snprintf(out, sizeof(out), "%04d-%02d-%02d  %02d:%02d", year, month, day, hour, minute);
  }

  return String(out);
}

static void drawDateTimeFooterLine(const String& line, bool sameDate);

static void drawDateTimeFooter(bool force = false) {
  unsigned long now = millis();
  if (!force && dateTimeFooterRendered && now - dateTimeFooterLastCheckMs < 1000) return;
  dateTimeFooterLastCheckMs = now;

  struct tm timeinfo;
  bool haveTime = getLocalTime(&timeinfo, 5);
  int32_t stamp = footerDateTimeMinuteStamp(timeinfo, haveTime);
  if (!force && dateTimeFooterRendered && stamp == dateTimeFooterMinuteStamp) return;

  if (force || !dateTimeFooterRendered) {
    drawPlayerSurfaceRegion(FOOTER_REGION_X, FOOTER_REGION_Y, FOOTER_REGION_W, FOOTER_REGION_H);
    resetRenderedVuMeter();
  }

  String line = lcdSafeText(footerDateTimeText(timeinfo, haveTime));
  setUiFont(3);
  const bool sameDate = !force && dateTimeFooterRendered && stamp >= 0 && dateTimeFooterMinuteStamp >= 0 &&
                        stamp / 1440 == dateTimeFooterMinuteStamp / 1440;
  drawDateTimeFooterLine(fitText(line, SCREEN_W - sx(44)), sameDate);

  dateTimeFooterMinuteStamp = stamp;
  dateTimeFooterRendered = true;
}

#if HAS_TOUCH
static void drawToolbar(bool playing);
static void drawTouchGuide();
#endif
static int luma(uint16_t c) {
  return (((c >> 11) * 54 * 255 / 31) + (((c >> 5) & 63) * 183 * 255 / 63) +
          ((c & 31) * 19 * 255 / 31)) / 256;
}
static uint16_t touchAccentInk(uint16_t paper, int minContrast = 75) {
  // Keep selection marks readable with a near-black/white custom theme.
  return abs(luma(cAccent) - luma(paper)) < minContrast ? cText : cAccent;
}
static void drawTouchIcon(lgfx::LGFXBase& out, TouchIcons::Icon icon, int cx, int cy,
                          uint16_t ink, uint16_t paper, bool mirror = false, bool vertical = false) {
  constexpr int size = ss(TouchIcons::Size);
  // pushImage consumes these pixels before returning. Use the existing LCD
  // task stack so the icon does not reserve internal RAM throughout playback.
  lgfx::rgb565_t pixels[size * size];
  if (ink == cAccent) ink = touchAccentInk(paper, 45);
  uint16_t palette[16];
  for (int i = 0; i < 16; ++i) palette[i] = blend565(ink, paper, i * 17);
  for (int y = 0; y < size; ++y) {
    const int row = (2 * y + 1) * TouchIcons::Size / (2 * size);
    for (int x = 0; x < size; ++x) {
      const int col = (2 * x + 1) * TouchIcons::Size / (2 * size);
      const int u = vertical ? row : col;
      const int index = (vertical ? col : row) * TouchIcons::Size + (mirror ? TouchIcons::Size - 1 - u : u);
      const uint8_t pair = TouchIcons::masks[icon][index / 2];
      pixels[y * size + x] = palette[index & 1 ? pair & 15 : pair >> 4];
    }
  }
  out.pushImage(cx - size / 2, cy - size / 2, size, size, pixels);
}
static void drawFooterRegion(const DisplayModel& m) {
  DisplayFooterMode mode = footerMode();
  if (footerVolume.active) {
    paintedVolumeMix = -1;
    resetDateTimeFooter();
    return;
  }
#if HAS_TOUCH
  if (mode == DisplayFooterMode::Controls) {
    resetDateTimeFooter();
    resetRenderedVuMeter();
    if (touchGuideVisible) drawTouchGuide();
    else drawToolbar(m.playing);
    return;
  }
#endif
  if (mode == DisplayFooterMode::Volume) {
    resetDateTimeFooter();
    drawPlayerSurfaceRegion(FOOTER_REGION_X, FOOTER_REGION_Y, FOOTER_REGION_W, FOOTER_REGION_H);
    resetRenderedVuMeter();
    drawVolumeFooter(m);
  } else if (mode == DisplayFooterMode::Vu || mode == DisplayFooterMode::Spectrum) {
    resetDateTimeFooter();
    drawVuMeter(m, true);
  } else if (mode == DisplayFooterMode::Station) {
    resetDateTimeFooter();
    drawStationFooter(m);
  } else if (mode == DisplayFooterMode::DateTime) {
    drawDateTimeFooter(true);
  } else {
    resetDateTimeFooter();
    resetRenderedVuMeter();
  }
}

static void drawApMode(const DisplayModel& m) {
  lcd.fillScreen(cBg);
  setUiFont(3);
  drawUiText(fitText(I18n::current().WIFI_SETUP_TITLE, SCREEN_W - sx(32)), SCREEN_W / 2, sy(96), *currentUiFont, cText, cBg, middle_center);
  setUiFont(2);
  drawUiText(fitText(m.setupNetwork, SCREEN_W - sx(32)), SCREEN_W / 2, sy(150), *currentUiFont, cAccent, cBg, middle_center);
  drawCenteredWrappedText(I18n::current().WIFI_SETUP_HINT, SCREEN_W / 2, sy(196), SCREEN_W - sx(32), 1, cMuted, 2, cBg, lcd);
  setUiFont(2);
  drawUiText("http://" + m.ip, SCREEN_W / 2, sy(248), *currentUiFont, cText, cBg, middle_center);
}

static int pickerPlayingId = -1;
static int pickerFocusIndex = -1;
static int pickerStationCount = 0;
static unsigned pickerLogoCursor = 0;

struct PickerLogo {
  uint16_t* pixels = nullptr;
  String path;
  String source;
  int station = -1;
  time_t modified = 0;
  bool ready = false;
  bool probed = false;
  unsigned long checkedMs = 0;
};
static PickerLogo pickerLogos[PICKER_LOGO_CACHE_SIZE];
static uint32_t pickerRenderedRevision = 0;

struct PickerLogoJob {
  String source;
  int row = -1;
  int station = -1;
  uint32_t ticket = 0;
};
static PickerLogoJob pickerLogoJob;

static void cancelPickerLogoJob() {
  PickerLogoLoader::cancel();
  pickerLogoJob.row = -1;
  pickerLogoJob.ticket = 0;
}

static void swapPickerLogos(int a, int b) {
  if (a == b) return;
  std::swap(pickerLogos[a], pickerLogos[b]);
  // The request follows its station when visible rows move; the worker owns
  // separate unpublished pixels, never a live cache entry or its row number.
  if (pickerLogoJob.row == a) pickerLogoJob.row = b;
  else if (pickerLogoJob.row == b) pickerLogoJob.row = a;
}

static int reservePickerLogo(const Station& station) {
  for (int i = 0; i < PICKER_LOGO_CACHE_SIZE; ++i) {
    if (pickerLogos[i].station == station.id && pickerLogos[i].source == station.logo) return i;
  }
  static unsigned nextSpare = 0;
  int slot = -1;
  for (int i = PICKER_VISIBLE_ROWS; i < PICKER_LOGO_CACHE_SIZE; ++i) {
    if (pickerLogos[i].station < 0) { slot = i; break; }
  }
  if (slot < 0) slot = PICKER_VISIBLE_ROWS + nextSpare++ % PICKER_VISIBLE_ROWS;
  // Retain the requested station while it moves through the visible/spare rows.
  if (pickerLogoJob.row == slot)
    slot = PICKER_VISIBLE_ROWS + (slot - PICKER_VISIBLE_ROWS + 1) % PICKER_VISIBLE_ROWS;
  PickerLogo& entry = pickerLogos[slot];
  entry.station = station.id;
  entry.source = station.logo;
  entry.ready = false;
  entry.probed = false;
  entry.path = "";
  return slot;
}

// Hot drawing path: no file opens, cache probes, or thumbnail preparation.
static bool pickerLogoReady(int row, const Station& station) {
  if (pickerLogos[row].station != station.id || pickerLogos[row].source != station.logo)
    swapPickerLogos(row, reservePickerLogo(station));
  PickerLogo& entry = pickerLogos[row];
  return entry.ready && entry.pixels;
}

// Queue metadata only. All cache probes, file reads and averaging run on the
// existing artwork worker; an unchanged ready tile stays visible meanwhile.
static bool beginPickerLogo(int row, const Station& station, unsigned long now) {
  pickerLogoReady(row, station);
  PickerLogo& entry = pickerLogos[row];
  const unsigned long retryMs = entry.ready ? StationPickerPolicy::READY_LOGO_RECHECK_MS
                                           : StationPickerPolicy::MISSING_LOGO_RECHECK_MS;
  if (entry.probed && !StationPickerPolicy::elapsedAtLeast(now, entry.checkedMs, retryMs)) return false;
  if (!station.logo.length()) return false;
  const uint32_t ticket = PickerLogoLoader::request(station.logo, entry.path, entry.modified,
      entry.ready && entry.pixels, ART_SIZE, PICKER_LOGO_SIZE);
  if (!ticket) return false;
  entry.probed = true;
  entry.checkedMs = now;
  pickerLogoJob.source = station.logo;
  pickerLogoJob.station = station.id;
  pickerLogoJob.ticket = ticket;
  pickerLogoJob.row = row;
  return true;
}

static int advancePickerLogo() {
  if (pickerLogoJob.row < 0 || pickerSelectionPending()) return -1;
  PickerLogo& entry = pickerLogos[pickerLogoJob.row];
  if (entry.station != pickerLogoJob.station || entry.source != pickerLogoJob.source) {
    cancelPickerLogoJob(); return -1;
  }
  PickerLogoLoader::Result result;
  if (!PickerLogoLoader::take(pickerLogoJob.ticket, result)) return -1;
  int readyRow = -1;
  if (result.pixels) {
    // Ownership crosses only after the whole image is ready. The worker never
    // mutates pixels that the LCD or the viewport cache can still be drawing.
    free(entry.pixels);
    entry.pixels = result.releasePixels();
    entry.path = std::move(result.path);
    entry.modified = result.modified;
    entry.ready = true;
    readyRow = pickerLogoJob.row;
  }
  entry.checkedMs = millis();
  cancelPickerLogoJob();
  return readyRow;
}

static lgfx::LGFX_Sprite* pickerCanvas() {
  static lgfx::LGFX_Sprite frame(&lcd);
  static bool ready = false;
  static bool attempted = false;
  static unsigned long lastAttempt = 0;
  if (!ready && (!attempted || millis() - lastAttempt >= 5000)) {
    attempted = true;
    lastAttempt = millis();
    const size_t bytes = SCREEN_W * PICKER_VIEWPORT_H * sizeof(uint16_t);
    // LovyanGFX createSprite can fall back to internal/DMA RAM. Keep this
    // optional larger cache strictly in PSRAM, leaving audio/TLS headroom.
    const uint32_t caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    if (heap_caps_get_free_size(caps) >= bytes + 512 * 1024 &&
        heap_caps_get_largest_free_block(caps) >= bytes) {
      void* buffer = heap_caps_malloc(bytes, caps);
      if (buffer) {
        frame.setBuffer(buffer, SCREEN_W, PICKER_VIEWPORT_H, 16);
        ready = frame.getBuffer() == buffer;
        if (!ready) heap_caps_free(buffer);
      }
    }
  }
  return ready ? &frame : nullptr;
}

static void presentPickerRect(lgfx::LGFX_Sprite& frame, int x, int sourceY,
                              int width, int height, int screenY) {
  if (width <= 0 || height <= 0) return;
  // Sprite storage is wire-order RGB565. Cropped rows keep their full stride.
  const uint16_t* pixels = static_cast<const uint16_t*>(frame.getBuffer());
  lcd.startWrite();
  lcd.setAddrWindow(x, screenY, width, height);
  if (x == 0 && width == SCREEN_W) {
    lcd.writePixels(pixels + sourceY * SCREEN_W, width * height, false);
  } else {
    for (int line = 0; line < height; ++line)
      lcd.writePixels(pixels + (sourceY + line) * SCREEN_W + x, width, false);
  }
  lcd.endWrite();
}

static void pickerText(lgfx::LGFX_Sprite* frame, const String& text, int x, int y,
                       const LcdFont& font, uint16_t color, uint16_t bg,
                       textdatum_t datum = top_left) {
  if (!frame) { drawUiText(text, x, y, font, color, bg, datum); return; }
  if (datum == top_center || datum == middle_center) x -= uiTextWidth(text, font) / 2;
  if (datum == top_right || datum == middle_right) x -= uiTextWidth(text, font);
  if (datum == middle_center || datum == middle_right || datum == middle_left) y -= fontLineHeight(font) / 2;
  drawUiTextOnSprite(*frame, text, x, y, font, color, bg, SCREEN_W, PICKER_VIEWPORT_H);
}

// The same PSRAM buffer can hold any one band. A missing buffer falls back to
// direct LCD writes, with exactly the same geometry and hit targets.
struct PickerBand {
  const int top;
  lgfx::LGFX_Sprite* frame;
  lgfx::LovyanGFX& out;

  explicit PickerBand(int screenTop) : top(screenTop), frame(pickerCanvas()),
      out(frame ? static_cast<lgfx::LovyanGFX&>(*frame) : static_cast<lgfx::LovyanGFX&>(lcd)) {}

  int local(int screenY) const { return screenY - (frame ? top : 0); }

  void present(int x, int screenY, int w, int h) const {
    if (frame) presentPickerRect(*frame, x, screenY - top, w, h, screenY);
  }
};

static String pickerNumber(int number) {
  return number < 10 ? String("0") + number : String(number);
}

static void drawPickerLogoTile(PickerBand& band, int row, const Station& station, bool present) {
  const PickerLabel& label = pickerLabels[row];
  if (label.stationId != station.id) return;
  const bool focus = row == StationPickerPolicy::FOCUS;
  const int x = focus ? sx(36) : sx(52);
  const int size = focus ? PICKER_LOGO_SIZE : PICKER_SMALL_LOGO;
  const int y = pickerLayout.center(row) - size / 2;
  const int localY = band.local(y);
  auto& canvas = band.out;
  canvas.startWrite();
  canvas.fillRect(x, localY, size, size, label.background);
  if (pickerLogoReady(row, station)) {
    // The background worker publishes one native RGB565 thumbnail per station.
    canvas.setAddrWindow(x, localY, size, size);
    if (focus) {
      canvas.writePixels(pickerLogos[row].pixels, PICKER_LOGO_SIZE * PICKER_LOGO_SIZE, true);
    } else {
      uint16_t line[PICKER_SMALL_LOGO];
      for (int j = 0; j < size; ++j) {
        PickerLogoMath::neighbourRow<PICKER_LOGO_SIZE, PICKER_SMALL_LOGO>(pickerLogos[row].pixels, j, line);
        canvas.writePixels(line, size, true);
      }
    }
    for (int j = 0; j < ART_CORNER_RADIUS; ++j) {
      const int inset = artRowInset(j, size);
      if (!inset) break;
      for (int yy : {localY + j, localY + size - 1 - j}) {
        canvas.drawFastHLine(x, yy, inset, label.background);
        canvas.drawFastHLine(x + size - inset, yy, inset, label.background);
      }
    }
  } else {
    const uint16_t mat = blend565(cText, cBg, 36);
    canvas.fillRoundRect(x, localY, size, size, ss(6), mat);
    const String number = pickerNumber(label.index + 1);
    const LcdFont& font = focus ? titleFont() : kLcdFontMedium;
    pickerText(band.frame, number, x + size / 2, localY + size / 2,
               uiTextWidth(number, font) <= size - 2 ? font : kLcdFontSmall, cText, mat, middle_center);
  }
  canvas.endWrite();
  if (present) band.present(x, y, size, size);
}

static void drawPickerSignal(lgfx::LovyanGFX& out, int cx, int cy, uint16_t ink) {
  constexpr int heights[] = {10, 20, 14, 26, 18, 8};
  for (int j = 0; j < 6; ++j) {
    const int h = sy(heights[j]);
    out.fillRoundRect(cx - sx(17) + sx(j * 6), cy - h / 2, sx(4), h, ss(2), ink);
  }
}

// Measure once, keeping the complete name. Split only at a space where both
// lines fit. A long word or longer name uses the full-size scrolling line.
static int pickerLineBreak(const String& name, const LcdFont& font, int width) {
  const int total = uiTextWidth(name, font);
  if (total > width * 2 + uiTextWidth(" ", font)) return -1;
  int best = -1, spread = total, left = 0;
  const char* cursor = name.c_str();
  while (*cursor && left <= width) {
    const int pos = cursor - name.c_str();
    const uint32_t code = nextUtf8Codepoint(cursor);
    GlyphInfo glyph;
    if (!findGlyph(font, code, glyph)) continue;
    if (code == ' ' && left > 0) {
      const int right = total - left - glyph.xAdvance;
      if (right > 0 && right <= width && abs(left - right) < spread) {
        best = pos;
        spread = abs(left - right);
      }
    }
    left += glyph.xAdvance;
  }
  return best;
}

static const LcdFont& pickerNameFont(int row) {
  return row == StationPickerPolicy::FOCUS ? (COMPACT_LCD ? kLcdFontTitle : kLcdFontLarge) : artistFont();
}

static void drawPickerName(PickerBand& band, int row, const String& name, int offset, bool refresh) {
  const PickerLabel& label = pickerLabels[row];
  const auto& font = pickerNameFont(row);
  const int height = fontLineHeight(font);
  const bool focus = row == StationPickerPolicy::FOCUS;
  const int x = focus ? sx(134) : sx(116);
  const int screenY = (focus ? sy(166) : pickerLayout.center(row)) - height / 2;
  const int y = band.local(screenY);
  if (refresh) band.out.fillRect(x, y, label.width, height, label.background);
  // Fade a clipped edge only while there are more letters beyond it.
  const int left = min(sx(14), offset);
  const int right = min(sx(14), label.overflow - offset);
  drawUiTextClipped(name, x - offset, y, font, label.color, label.background,
                    x, y, label.width, height, band.out, left, right);
  if (refresh) band.present(x, screenY, label.width, height);
}

static void drawPickerRow(int row, int index, const Station* station, bool full) {
  const bool focus = row == StationPickerPolicy::FOCUS;
  const int top = pickerLayout.top(row);
  const int h = pickerLayout.bandHeight(row);
  PickerBand band(top);
  auto& label = pickerLabels[row];
  const bool wasVisible = label.stationId >= 0;
  label = PickerLabel{};
  if (!station && !wasVisible && !full) return;
  band.out.fillRect(0, band.local(top), SCREEN_W, h, cBg);
  if (!station) {
    band.present(0, top, SCREEN_W, h);
    return;
  }
  const bool live = station->id == pickerPlayingId;
  const int cy = band.local(pickerLayout.center(row));
  label.index = index;
  label.stationId = station->id;
  label.background = focus ? blend565(cAccent, cBg, 32) : cBg;
  label.color = focus ? cText : blend565(cText, cMuted, 188);
  label.width = sx(focus ? 310 : (live ? 250 : 290));
  const uint16_t ink = touchAccentInk(label.background);
  if (focus) {
    band.out.fillRoundRect(sx(16), band.local(top), SCREEN_W - sx(32), h, ss(10), label.background);
  } else {
    drawTouchIcon(band.out, TouchIcons::Chevron, sx(435), cy, blend565(cText, cMuted, 110), cBg, row == 0, true);
    if (live) drawPickerSignal(band.out, sx(390), cy, ink);
  }
  drawPickerLogoTile(band, row, *station, false);

  String name = lcdSafeText(station->name);
  name.trim();
  const auto& font = pickerNameFont(row);
  const int overflow = uiTextWidth(name, font) - label.width;
  const int split = focus && overflow > 0 ? pickerLineBreak(name, titleFont(), label.width) : -1;
  if (split > 0) {
    pickerText(band.frame, name.substring(0, split), sx(134), band.local(sy(145)), titleFont(),
               cText, label.background, middle_left);
    pickerText(band.frame, name.substring(split + 1), sx(134), band.local(sy(180)), titleFont(),
               cText, label.background, middle_left);
  } else {
    label.overflow = max(0, overflow);
    drawPickerName(band, row, name, 0, false);
    if (overflow > 0) {
      label.text = std::move(name);
      label.started = millis();
    }
  }
  if (focus) {
    const int actionY = band.local(sy(split > 0 ? 218 : 207));
    if (live) drawPickerSignal(band.out, sx(151), actionY, ink);
    else drawTouchIcon(band.out, TouchIcons::Play, sx(145), actionY, ink, label.background);
    const int x = sx(live ? 181 : 170);
    const auto& lang = I18n::current();
    const auto& actionFont = kLcdFontMedium;
    const String action = fitTextForFont(live ? lang.TOUCH_PICKER_PLAYING : lang.TOUCH_PICKER_PLAY,
                                         sx(444) - x, actionFont);
    pickerText(band.frame, action, x, actionY, actionFont, ink, label.background, middle_left);
  }
  if (full || !wasVisible) {
    band.present(0, top, SCREEN_W, h);
  } else if (focus) {
    // The rounded frame stays put. Cover both the one- and two-line layouts.
    band.present(sx(32), top + sy(4), sx(418), h - sy(8));
  } else {
    // Neighbour arrows never move. Transfer just the logo, label and signal.
    const int half = max(PICKER_SMALL_LOGO, static_cast<int>(fontLineHeight(font))) / 2 + 1;
    band.present(sx(48), pickerLayout.center(row) - half, sx(364), 2 * half);
  }
}

static void drawPickerHeader(int index, int count, bool full) {
  PickerBand band(0);
  const int h = pickerLayout.top(0);
  const auto& font = artistFont();
  const int cy = sy(28);
  const String tail = " / " + pickerNumber(count);
  const String number = pickerNumber(index + 1);
  const int end = SCREEN_W - sx(24);
  const int split = end - uiTextWidth(tail, font);
  const int width = uiTextWidth(number, font);
  // Only the current number changes while turning. A digit-count change
  // also needs a fresh title, since it shares the available header width.
  if (!full && band.frame && width == uiTextWidth(pickerNumber(pickerFocusIndex + 1), font)) {
    const int height = fontLineHeight(font);
    band.out.fillRect(split - width, cy - height / 2, width, height, cBg);
    pickerText(band.frame, number, split, cy, font, touchAccentInk(cBg), cBg, middle_right);
    band.present(split - width, cy - height / 2, width, height);
    return;
  }
  const int x = touchReady ? sx(66) : sx(24);
  band.out.fillRect(0, 0, SCREEN_W, h, cBg);
  if (touchReady) drawTouchIcon(band.out, TouchIcons::Chevron, sx(34), cy, cAccent, cBg, true);
  pickerText(band.frame, fitTextForFont(I18n::current().STATIONS_TITLE,
             split - width - x - sx(12), font), x, cy, font, cText, cBg, middle_left);
  pickerText(band.frame, number, split, cy, font, touchAccentInk(cBg), cBg, middle_right);
  pickerText(band.frame, tail, end, cy, font, blend565(cText, cMuted, 110), cBg, middle_right);
  band.present(0, 0, SCREEN_W, h);
}

void Display::drawStationPicker(bool full) {
  auto& manager = StationManager::instance();
  const uint32_t revision = manager.revision();
  const int count = static_cast<int>(manager.count());
  const int focus = manager.indexOfStation(stationPickerSelectedId);
  if (!revision || focus < 0 || focus >= count) return;
  const int playing = lastModel.playing ? lastModel.stationId : -1;
  full = full || pickerRenderedRevision != revision || stationPickerRenderedSelectedId < 0;
  const bool moved = stationPickerRenderedSelectedId != stationPickerSelectedId;
  const int previousPlaying = pickerPlayingId;
  pickerPlayingId = playing;
  if (full || moved) {
    pickerLogoCursor = 0;
    drawPickerHeader(focus, count, full);
  }
  for (int row = 0; row < PICKER_VISIBLE_ROWS; ++row) {
    const int id = pickerLabels[row].stationId;
    if (!full && !moved && (previousPlaying == playing || (id != previousPlaying && id != playing))) continue;
    const int index = StationPickerPolicy::rowIndex(focus, count, row);
    Station station;
    if (index >= 0 && !manager.stationAtIndex(index, station)) {
      pickerRenderedRevision = 0;
      return;
    }
    drawPickerRow(row, index, index < 0 ? nullptr : &station, full);
  }
  pickerRenderedRevision = revision;
  pickerFocusIndex = focus;
  pickerStationCount = count;
  stationPickerRenderedSelectedId = stationPickerSelectedId;
}

static VuLayout volumeMeterLayout() {
  const int gapCount = VU_BAR_COUNT - 1;
  const int meterW = VU_BAR_COUNT * VU_BAR_W + max(0, gapCount) * VU_BAR_GAP;
  VuLayout layout;
  layout.symmetric = true;
  layout.classic = false;
  layout.styleKey = 0;
  layout.meterW = meterW;
  layout.meterX = (SCREEN_W - meterW) / 2;
  layout.centerX = layout.meterX + meterW / 2;
  layout.axisY = VOLUME_METER_AXIS_Y;
  layout.maxH = VOLUME_METER_MAX_H;
  layout.clearY = layout.axisY - layout.maxH - sy(7);
  layout.clearH = layout.maxH * 2 + sy(14);
  return layout;
}

static uint8_t volumeMeterGhostHeight(int index, int maxH) {
  uint8_t shape = kVuShape[index % VU_BAR_COUNT];
  return max<uint8_t>(VU_MIN_H, static_cast<uint8_t>((static_cast<uint16_t>(shape) * maxH) / (255U * 3U)));
}

static uint8_t volumeMeterTargetHeight(int index, int maxH, unsigned long now, bool animate) {
  uint8_t seed = kVuSeed[index % VU_BAR_COUNT];
  int16_t live = 0;
  if (animate) {
    // Keep the VU contour and height range, but add a faster coherent wave
    // across the bars so the volume screen feels alive without growing taller.
    uint8_t traveling = triWave8(static_cast<uint16_t>(now / 2 + index * 18 + 19));
    uint8_t organic = triWave8(static_cast<uint16_t>(now / (6 + ((seed >> 3) & 0x03)) + seed * 5));
    live = ((static_cast<int16_t>(traveling) - 128) / 4) +
           ((static_cast<int16_t>(organic) - 128) / 8);
  }
  int16_t shape = constrain(static_cast<int16_t>(kVuShape[index % VU_BAR_COUNT]) + live, 76, 246);
  return max<uint8_t>(VU_MIN_H, static_cast<uint8_t>((static_cast<uint16_t>(shape) * maxH) / 255));
}

static void drawVolumeMeterBar(lgfx::LGFX_Sprite* sprite,
                               const VuLayout& layout,
                               int index,
                               int originX,
                               uint8_t height,
                               uint16_t color) {
  if (!height) return;
  height = min<uint8_t>(height, layout.maxH);
  int x = vuBarXInLayout(layout, index) - originX;
  int y = layout.axisY - height;
  int localY = y - layout.clearY;
  int radius = min<int>(3, max<int>(1, VU_BAR_W / 2));
  if (sprite) {
    sprite->fillRoundRect(x, localY, VU_BAR_W, height * 2 + 1, radius, color);
  } else {
    lcd.fillRoundRect(x + originX, y, VU_BAR_W, height * 2 + 1, radius, color);
  }
}

static uint32_t volumeMeterFillUnits(uint8_t volume, int count = VU_BAR_COUNT) {
  return (static_cast<uint32_t>(constrain(volume, 0, 100)) * count * 256U + 50U) / 100U;
}

static int volumeFooterHeight(int column, int maxH, uint32_t units) {
  const int remaining = static_cast<int>(units) - column * 256;
  if (remaining <= 0) return 0;
  const int fullHeight = volumeMeterTargetHeight(column, maxH, 0, false);
  return max(VU_MIN_H, fullHeight * min(256, remaining) / 256);
}

static void drawVolumeFooter(const DisplayModel& m) {
  VuLayout layout = volumeMeterLayout();
  layout.axisY = VU_SYMMETRIC_CENTER_Y;
  layout.maxH = VU_SYMMETRIC_MAX_H;
  layout.clearY = FOOTER_REGION_Y;
  layout.clearH = FOOTER_REGION_H;
  const uint32_t fillUnits = volumeMeterFillUnits(m.volume);
  const uint16_t ghost = blend565(cLine, cBg, 118);

  // Same geometry and fill as the volume screen, redrawn only on volume/layout
  // changes. It indicates volume rather than sampling or simulating audio.
  lcd.startWrite();
  for (int i = 0; i < VU_BAR_COUNT; ++i) {
    drawVolumeMeterBar(nullptr, layout, i, 0, volumeMeterGhostHeight(i, layout.maxH), ghost);
    drawVolumeMeterBar(nullptr, layout, i, 0, volumeFooterHeight(i, layout.maxH, fillUnits), cAccent);
  }
  lcd.endWrite();
}

static VuLayout bootMeterLayout() {
  VuLayout layout = volumeMeterLayout();
  layout.axisY = sy(198);
  layout.clearY = layout.axisY - layout.maxH - sy(7);
  return layout;
}

static void drawBootProgressMeter(uint8_t progress, unsigned long now,
                                  bool updating = false, uint32_t elapsedMs = 0) {
  const uint16_t bg = cBg;
  const VuLayout layout = bootMeterLayout();
  const int drawX = layout.meterX - sx(6);
  const int drawW = layout.meterW + sx(12);
  const uint32_t fillUnits = volumeMeterFillUnits(progress);
  const uint16_t ghost = blend565(cLine, bg, 118);
  const uint16_t glint = lcd.color565(255, 255, 244);
  const int32_t sweepSpan = static_cast<int32_t>(fillUnits) + 768;
  static OtaMotion::Sweep updateSweep;
  static uint32_t previous[VU_BAR_COUNT];
  if (updating && !elapsedMs) updateSweep = {};
  const int32_t sweepUnits = updating ? updateSweep.advance(fillUnits, elapsedMs)
      : fillUnits ? static_cast<int32_t>((static_cast<uint32_t>(now) * 4U) % sweepSpan) - 384 : -1024;

  static lgfx::LGFX_Sprite bootMeterSprite(&lcd);
  static int spriteW = 0;
  static int spriteH = 0;
  static bool spriteReady = false;
  bool full = !updating || !elapsedMs;
  if (!spriteReady || spriteW != drawW || spriteH != layout.clearH) {
    full = true;
    if (spriteW || spriteH) bootMeterSprite.deleteSprite();
    bootMeterSprite.setPsram(true);
    bootMeterSprite.setColorDepth(16);
    spriteReady = bootMeterSprite.createSprite(drawW, layout.clearH) != nullptr;
    spriteW = spriteReady ? drawW : 0;
    spriteH = spriteReady ? layout.clearH : 0;
  }

  lgfx::LGFX_Sprite* canvas = spriteReady ? &bootMeterSprite : nullptr;
  if (canvas) {
    if (full) canvas->fillSprite(bg);
  } else {
    lcd.startWrite();
    lcd.fillRect(drawX, layout.clearY, drawW, layout.clearH, bg);
  }

  uint32_t changed = 0;
  static_assert(VU_BAR_COUNT < 32, "OTA column mask");
  for (int i = 0; i < VU_BAR_COUNT; ++i) {
    const int32_t rawFill = static_cast<int32_t>(fillUnits) - i * 256;
    uint8_t height = 0;
    uint16_t color = vuBarColor();
    if (rawFill > 0) {
      const uint16_t barFill = static_cast<uint16_t>(min<int32_t>(256, rawFill));
      const uint8_t baseHeight = volumeMeterTargetHeight(i, layout.maxH, now, false);
      height = max<uint16_t>(VU_MIN_H, (static_cast<uint16_t>(baseHeight) * barFill) / 256U);
      const int32_t distance = abs(i * 256 + 128 - sweepUnits);
      if (distance < 384) {
        const uint8_t highlight = static_cast<uint8_t>(220 - (distance * 220) / 384);
        color = blend565(glint, color, highlight);
        height = min<uint8_t>(layout.maxH, height + 1 + highlight / 74);
      }
    }
    const uint32_t signature = (uint32_t(height) << 16) | color;
    if (!full && previous[i] == signature) continue;
    previous[i] = signature;
    changed |= 1U << i;
    if (!full) canvas->fillRect(vuBarXInLayout(layout, i) - drawX, 0, VU_BAR_W, layout.clearH, bg);
    drawVolumeMeterBar(canvas, layout, i, drawX, volumeMeterGhostHeight(i, layout.maxH), ghost);
    drawVolumeMeterBar(canvas, layout, i, drawX, height, color);
  }

  if (!canvas) {
    lcd.endWrite();
  } else if (full) {
    canvas->pushSprite(drawX, layout.clearY);
  } else if (changed) {
    // Send only contiguous runs of changed columns, including both ends
    // of a shrinking cap. The moving highlight normally touches 3–4 bars.
    for (int i = 0; i < VU_BAR_COUNT; ++i) {
      if (!(changed & (1U << i))) continue;
      const int left = vuBarXInLayout(layout, i);
      while (changed & (1U << (i + 1))) ++i;
      lcd.setClipRect(left, layout.clearY, vuBarXInLayout(layout, i) + VU_BAR_W - left, layout.clearH);
      canvas->pushSprite(drawX, layout.clearY);
    }
    lcd.clearClipRect();
  }
}

static void drawProgressTitle(const String& title) {
  lcd.fillScreen(cBg);
  setUiFont(3);
  if (uiTextWidth(title) > SCREEN_W - sx(24)) setUiFont(2);
  drawUiText(title, SCREEN_W / 2, sy(112), *currentUiFont, cText, cBg, middle_center);
}

static void drawBootScreen(uint8_t progress) {
  drawProgressTitle("SimpleRadio");
  drawBootProgressMeter(progress, millis());
}

static void drawUpdatePercent(uint8_t percent) {
  const auto& font = *uiFontForSize(2);
  const int w = sx(112), h = fontLineHeight(font) + 4;
  const int x = (SCREEN_W - w) / 2, y = sy(256) - h / 2;
  char label[6];
  snprintf(label, sizeof(label), "%u%%", static_cast<unsigned>(percent));
  // Only repaint the digits when they change. Do not clear the old number
  // on the LCD before its replacement is ready.
  static lgfx::LGFX_Sprite digits(&lcd);
  if (!digits.getBuffer()) {
    digits.setPsram(true);
    digits.setColorDepth(16);
    digits.createSprite(w, h);
  }
  if (digits.getBuffer()) {
    digits.fillSprite(cBg);
    drawUiText(label, w / 2, h / 2, font, cAccent, cBg, middle_center, digits);
    digits.pushSprite(x, y);
  } else {
    lcd.fillRect(x, y, w, h, cBg);
    drawUiText(label, SCREEN_W / 2, sy(256), font, cAccent, cBg, middle_center);
  }
}

#if HAS_TOUCH
static TouchIcons::Icon buttonIcon(Action action, bool playing, bool muted) {
  switch (action) {
    case Action::Previous: return TouchIcons::Previous;
    case Action::TogglePlay: return playing ? TouchIcons::Stop : TouchIcons::Play;
    case Action::Next: return TouchIcons::Next;
    case Action::Stations: return TouchIcons::Stations;
    case Action::Settings: return TouchIcons::Settings;
    case Action::Back: return TouchIcons::Chevron;
    case Action::Quieter: return TouchIcons::Minus;
    case Action::Louder: return TouchIcons::Plus;
    default: return muted ? TouchIcons::Muted : TouchIcons::Volume;
  }
}

static void drawToolbar(bool playing) {
  drawPlayerSurfaceRegion(FOOTER_REGION_X, FOOTER_REGION_Y, FOOTER_REGION_W, FOOTER_REGION_H);
  const uint16_t rail = cPanelAlt;
  lcd.fillRoundRect(sx(12), sy(254), sx(456), sy(56), ss(20), rail);
  lcd.drawRoundRect(sx(12), sy(254), sx(456), sy(56), ss(20), cLine);
  lcd.drawFastVLine(sx(240), sy(269), sy(26), cLine);
  for (const auto& button : TouchControls::toolbarButtons) {
    const auto& r = button.rect;
    const int cx = sx(r.x + r.w / 2), cy = sy(r.y + r.h / 2);
    const bool primary = button.action == Action::TogglePlay;
    const uint16_t paper = primary ? blend565(cAccent, rail, 40) : rail;
    if (primary) lcd.fillRoundRect(cx - sx(24), cy - sy(21), sx(48), sy(42), ss(14), paper);
    drawTouchIcon(lcd, buttonIcon(button.action, playing, false), cx, cy, primary ? cAccent : cText, paper);
  }
}

static void drawTouchGuide() {
  drawPlayerSurfaceRegion(FOOTER_REGION_X, FOOTER_REGION_Y, FOOTER_REGION_W, FOOTER_REGION_H);
  const auto& t = I18n::current();
  struct Tip { TouchIcons::Icon icon; const char* text; };
  const Tip pages[][2] = {
    {{TouchIcons::Stations, t.TOUCH_GUIDE_CONTROLS}, {TouchIcons::Play, t.TOUCH_GUIDE_PLAY}},
    {{TouchIcons::Next, t.TOUCH_GUIDE_STATION}, {TouchIcons::Meter, t.TOUCH_GUIDE_FOOTER}},
    {{TouchIcons::Volume, t.TOUCH_GUIDE_VOLUME}, {TouchIcons::Muted, t.TOUCH_GUIDE_DETAIL}},
    {{TouchIcons::Muted, t.TOUCH_GUIDE_MUTE}, {TouchIcons::Bulb, t.TOUCH_GUIDE_LIGHT}},
    {{TouchIcons::Meter, t.TOUCH_GUIDE_NEXT}, {TouchIcons::Meter, t.TOUCH_GUIDE_PREVIOUS}}
  };
  static_assert(sizeof(pages) / sizeof(pages[0]) == TouchControls::guidePages);
  const uint16_t paper = cPanelAlt, ink = touchAccentInk(paper, 45);
  lcd.fillRoundRect(sx(12), sy(249), sx(456), sy(64), ss(16), paper);
  lcd.drawRoundRect(sx(12), sy(249), sx(456), sy(64), ss(16), cLine);
  drawTouchIcon(lcd, TouchIcons::Chevron, sx(36), sy(281), ink, paper, true);
  drawTouchIcon(lcd, TouchIcons::Chevron, sx(389), sy(281), ink, paper);
  lcd.drawFastVLine(sx(414), sy(265), sy(32), cLine);
  setUiFont(FONT_SMALL);
  const auto label = touchGuidePage < 3 ? t.TOUCH_GUIDE_ONE : t.TOUCH_GUIDE_TWO;
  drawUiText(fitText(label, sx(80)), sx(96), sy(272), *currentUiFont, ink, paper, middle_center);
  for (int i = 0; i < TouchControls::guidePages; ++i) {
    const bool active = i == touchGuidePage;
    const int w = active ? sx(12) : ss(5);
    lcd.fillRoundRect(sx(68 + i * 14) - w / 2, sy(294), w, ss(5), ss(2), active ? ink : cMuted);
  }
  constexpr int textX = COMPACT_LCD ? 144 : 184;
  for (int row = 0; row < 2; ++row) {
    const auto& tip = pages[touchGuidePage][row];
    const int y = sy(row ? 296 : 266);
    if (!COMPACT_LCD) drawTouchIcon(lcd, tip.icon, sx(163), y, ink, paper);
    drawUiText(fitText(tip.text, sx(364 - textX)), sx(textX), y, *currentUiFont, cText, paper, middle_left);
  }
  const auto& close = TouchControls::guideClose;
  const int cx = sx(close.x + close.w / 2), cy = sy(close.y + close.h / 2), d = ss(6);
  lcd.drawLine(cx-d, cy-d, cx+d, cy+d, cText);
  lcd.drawLine(cx-d, cy+d, cx+d, cy-d, cText);
}

#endif

static void drawVolumeControls(lgfx::LGFXBase& out, int ox, int oy, bool muted, int alpha) {
  using namespace TouchControls;
  const auto& rail = volumeRail;
  const int cy = sy(rail.y + rail.h / 2) - oy;
  const uint16_t paper = blend565(cPanelAlt, cBg, alpha);
  const uint16_t accent = touchAccentInk(cPanelAlt, 45);
  out.fillRoundRect(sx(rail.x) - ox, sy(rail.y) - oy, sx(rail.w), sy(rail.h), sy(rail.h) / 2, paper);
  out.drawRoundRect(sx(rail.x) - ox, sy(rail.y) - oy, sx(rail.w), sy(rail.h), sy(rail.h) / 2,
                    blend565(cLine, cBg, alpha));
  for (const auto& button : volumeButtons) {
    const int cx = sx(button.rect.x + button.rect.w / 2) - ox;
    if (button.action == Action::Mute) {
      const auto fill = blend565(accent, cBg, alpha);
      const uint16_t ink = luma(accent) > 140 ? 0x0841 : 0xffff;
      out.fillCircle(cx, cy, ss(25), fill);
      drawTouchIcon(out, muted ? TouchIcons::Muted : TouchIcons::Volume, cx, cy,
                    blend565(ink, cBg, alpha), fill);
    } else {
      drawTouchIcon(out, button.action == Action::Quieter ? TouchIcons::Minus : TouchIcons::Plus,
                    cx, cy, blend565(cText, cBg, alpha), paper);
    }
  }
}

static void paintFooterVolume(const DisplayModel& m, uint8_t level, int mix) {
  using FooterVolume::interpolate;
  // Only height and colour change. Use the actual VU/spectrum geometry even
  // during silence, including the bottom-aligned and centre-out styles.
  VuLayout layout = currentVuLayout();
  const bool meter = audioFooterMode();
  const bool audio = meter && (m.playing || vuBarsHaveSignal());
  const bool volumeBase = footerMode() == DisplayFooterMode::Volume;
  if (!meter) {
    layout = volumeMeterLayout();
    layout.axisY = VU_SYMMETRIC_CENTER_Y;
    layout.maxH = VU_SYMMETRIC_MAX_H;
  }
  const int axis = layout.axisY, count = layout.barCount;
  const bool mirrored = layout.symmetric || layout.classic;
  const uint32_t now = millis();
  const int units = volumeGlint.visibleUnits(now, volumeMeterFillUnits(level, count), count);
  const bool levelOnly = mix == 255 && paintedVolumeMix == 255;
  struct Column { int x, height, ghost, dirtyRadius; uint16_t ink; };
  Column columns[VU_BAR_COUNT]{};
  // Keep the last actually transmitted height and tint. The moving highlight
  // can change a column even when the percentage stays exactly the same.
  static uint8_t lastHeight[VU_BAR_COUNT]{};
  static uint16_t lastInk[VU_BAR_COUNT]{};
  const auto warmWhite = lcd.color565(255, 255, 244);
  for (int i = 0; i < count; ++i) {
    const int index = FooterVolume::liveIndex(i, count, layout.classic);
    const int filled = volumeFooterHeight(i, layout.maxH, units);
    const int source = audio ? min<int>(vuBars[index], layout.maxH) :
        volumeBase ? volumeFooterHeight(i, layout.maxH, volumeMeterFillUnits(level, count)) : 0;
    const int ghost = volumeMeterGhostHeight(i, layout.maxH);
    const int glint = volumeGlint.highlight(now, i * 256 + 128, units);
    int target = filled;
    if (filled) {
      // A restrained version of the original meter wave, with a stable edge
      // while following a finger. Never extend beyond the live grid.
      const int wave = m.playing && !volumeGlint.tracking ?
          (int(volumeMeterTargetHeight(i, layout.maxH, now, true)) -
           int(volumeMeterTargetHeight(i, layout.maxH, 0, false))) / 2 : 0;
      target = constrain(filled + wave + glint / 85, VU_MIN_H, layout.maxH);
    }
    const int height = interpolate(source, target, mix);
    const uint16_t ink = blend565(warmWhite, vuBarColor(), glint * mix / 255);
    const int dirty = lastHeight[i] == height && lastInk[i] == ink ? 0 : max<int>(lastHeight[i], height);
    columns[i] = {vuBarXInLayout(layout, index), height,
                  volumeBase ? ghost : interpolate(0, ghost, mix), dirty, ink};
    lastHeight[i] = height;
    lastInk[i] = ink;
  }
  const uint16_t ghostColor = blend565(cLine, cBg, 118);
  const uint16_t axisColor = blend565(cLine, cBg, 150);
  constexpr int stripW = 16;
  static_assert(SCREEN_W % stripW == 0, "Footer must end on a complete strip");
  alignas(4) uint16_t pixels[stripW * FOOTER_REGION_H + 2];
  uint16_t background[FOOTER_REGION_H];
  for (int row = 0; row < FOOTER_REGION_H; ++row) {
    const uint16_t color = playerSurfaceColorAtY(FOOTER_REGION_Y + row);
    background[row] = (color << 8) | (color >> 8);
  }
  lgfx::LGFX_Sprite strip(&lcd);
  strip.setBuffer(pixels, stripW, FOOTER_REGION_H, 16);
  lcd.startWrite();
  for (int left = 0; left < SCREEN_W; left += stripW) {
    const int right = left + stripW;
    int firstRow = 0, rows = FOOTER_REGION_H;
    if (levelOnly) {
      int radius = 0;
      for (const Column& bar : columns)
        if (bar.x < right && bar.x + layout.barWidth > left) radius = max(radius, bar.dirtyRadius);
      if (!radius) continue;
      firstRow = axis - FOOTER_REGION_Y - radius;
      rows = mirrored ? radius * 2 + 1 : radius;
    }
    for (int row = firstRow; row < firstRow + rows; ++row)
      std::fill_n(pixels + row * stripW, stripW, background[row]);
    if (audio && !layout.classic)
      strip.drawFastHLine(layout.meterX - left, axis - FOOTER_REGION_Y, layout.meterW, axisColor);
    for (const Column& bar : columns) {
      if (bar.x >= right || bar.x + layout.barWidth <= left) continue;
      if (bar.ghost) strip.fillRoundRect(bar.x - left, axis - FOOTER_REGION_Y - bar.ghost,
              layout.barWidth, mirrored ? 2 * bar.ghost + 1 : bar.ghost, 3, ghostColor);
      if (bar.height) strip.fillRoundRect(bar.x - left, axis - FOOTER_REGION_Y - bar.height,
              layout.barWidth, mirrored ? 2 * bar.height + 1 : bar.height, 3, bar.ink);
    }
    // Send synchronously so the next strip never overwrites an in-flight DMA buffer.
    lcd.setAddrWindow(left, FOOTER_REGION_Y + firstRow, stripW, rows);
    lcd.writePixels(pixels + firstRow * stripW, stripW * rows, false);
  }
  lcd.endWrite();
}

static void drawTouchSun(lgfx::LGFXBase& surface, int x, int y, uint16_t color) {
  surface.fillCircle(x, y, ss(6), color);
  for (int i = -1; i <= 1; ++i) for (int j = -1; j <= 1; ++j) {
    if (!i && !j) continue;
    const int distance = ss(i && j ? 8 : 11);
    surface.fillCircle(x + distance * i, y + distance * j, ss(2), color);
  }
}

// Reuse the artwork transition's idle scratch plane. The level never covers
// the cover art, and a steady drag transfers only the value and its unit.
static void paintPlayerLevel(const DisplayModel& m, int value, int mix, bool light) {
  const int growth = playerLayout.position;
  const int top = INFO_REGION_Y + infoShiftY(growth);
  const int previousMix = light ? paintedLightMix : paintedVolumeMix;
  const int previousValue = light ? paintedLightLevel : paintedVolumeLevel;
  const bool digitsOnly = mix == 255 && previousMix == 255 && (light || (value == 0) == (previousValue == 0));
  const bool caption = mix < 128;
  const LcdFont& digits = light ? (COMPACT_LCD ? kLcdFontArtist : kLcdFontLarge)
                                : (COMPACT_LCD ? kLcdFontTitle : kLcdFontLevel);
  const LcdFont& unit = COMPACT_LCD ? kLcdFontSmall : kLcdFontMedium;
  const int mid = light ? top + INFO_REGION_H / 2 : sy(112);
  const int start = INFO_X + growth;
  const int width = INFO_W - growth;
  const int digitW = (uiTextWidth("100", digits) + 2 * ss(4) + 3) & ~3;
  const int unitW = uiTextWidth("%", unit);
  const int iconW = light ? ss(TouchIcons::Size) : 0;
  const int gap = light ? ss(10) : 0;
  const int iconLeft = start + (width - digitW - iconW - gap - unitW) / 2;
  const int digitLeft = iconLeft + iconW + gap;
  const int digitRight = digitLeft + digitW - ss(4);
  // Erase the previous percent position even when going from 100 to 99 or 10 to 9.
  const int valueBandW = light ? digitW : (digitW + unitW + 3) & ~3;
  const int bandH = light ? fontLineHeight(digits) + sy(8) : sy(50);
  LayoutRect region{start - CAPTION_PAD, top, (width + 2 * CAPTION_PAD) & ~3, INFO_REGION_H};
  if (!caption && (light || digitsOnly)) {
    region.y = mid - bandH / 2;
    region.h = bandH;
    if (digitsOnly) { region.x = digitLeft; region.w = valueBandW; }
  }
  if (!digitsOnly) PlayerLayout::clearUncovered(paintedCaption, region, drawPlayerSurfaceRegion);
  const bool buffered = playerSlide.storage && !playerSlide.running;
  lgfx::LGFX_Sprite canvas;
  if (buffered) {
    playerSlide.scratchCaption = nullptr;
    playerSlide.scratchIsFooter = false;
    canvas.setColorDepth(SlidePixel::depth);
    canvas.setBuffer(playerSlide.scratch, region.w, region.h);
    for (int row = 0; row < region.h; ++row)
      std::fill_n(playerSlide.scratch + row * region.w, region.w, slidePixel(playerSurfaceColorAtY(region.y + row)));
  } else drawPlayerSurfaceRegion(region.x, region.y, region.w, region.h);
  lgfx::LovyanGFX& out = buffered ? static_cast<lgfx::LovyanGFX&>(canvas) : static_cast<lgfx::LovyanGFX&>(lcd);
  const int ox = buffered ? region.x : 0, oy = buffered ? region.y : 0;
  if (caption) {
    const auto band = drawInfoContents(m, out, start - ox, top - oy, width, 255 - mix * 2);
    if (buffered) {
      // Only the lines with text and the preceding caption need transferring.
      // Include the old band when the song changes during the fade.
      int first = band.top, last = band.top + band.height;
      if (paintedCaption.h) {
        first = min(first, max(0, paintedCaption.y - top));
        last = max(last, min(INFO_REGION_H, paintedCaption.y + paintedCaption.h - top));
      }
      region.y += first;
      region.h = last - first;
    }
  } else {
    const int alpha = 2 * mix - 255;
    const bool muted = !light && !value;
    const auto ink = blend565(muted ? cMuted : cText, cBg, alpha);
    const auto accent = blend565(touchAccentInk(cBg), cBg, alpha);
    if (!digitsOnly) {
      if (light) drawTouchSun(out, iconLeft + iconW / 2 - ox, mid - oy, accent);
      else {
        const auto& t = I18n::current();
        drawUiText(fitTextForFont(muted ? t.VOLUME_MUTED : t.VOLUME_TITLE, width, unit),
                   start + width / 2 - ox, sy(62) - oy, unit, accent, cBg, middle_center, out);
        drawVolumeControls(out, ox, oy, muted, alpha);
      }
    }
    const String number(muted ? volumeRestoreLevel : value);
    if (!digitsOnly || !light) {
      const int percentX = light ? digitLeft + digitW :
          digitLeft + digitW / 2 + (uiTextWidth(number, digits) + 1) / 2 + ss(4);
      drawUiText("%", percentX - ox, mid + sy(4) - oy, unit, muted ? ink : accent, cBg, middle_left, out);
    }
    if (light) drawUiText(number, digitRight - ox, mid - oy, digits, ink, cBg, middle_right, out);
    else drawUiText(number, digitLeft + digitW / 2 - ox, mid - oy, digits, ink, cBg, middle_center, out);
  }
  if (buffered) {
    lcd.startWrite();
    const int offset = caption ? (region.y - top) * region.w : 0;
    PlayerSlide::send(region, playerSlide.scratch + offset);
    lcd.waitDMA();
    lcd.endWrite();
  }
  if (!digitsOnly) paintedCaption = region;
}

static void renderInlineVolume(const DisplayModel& m) {
  if (!footerVolume.active || playerLayout.active() || playerLayout.position != 0) return;
  const uint32_t now = millis();
  const int mix = footerVolume.frame(now);
  if (!footerVolume.active) {
    volumeFeedbackVisible.store(false);
    paintedVolumeMix = -1;
    drawInfoRegion(m);
    if (audioFooterMode()) {
      // Hand the last composited frame to the normal incremental renderer.
      // Its very next column update uses the live envelope with no clear.
      paintFooterVolume(m, m.volume, 0);
      if (m.playing || vuBarsHaveSignal()) {
        std::copy_n(vuBars, VU_BAR_COUNT, renderedVuBars);
        rememberVuLayout(currentVuLayout());
      } else resetRenderedVuMeter();
    } else if (footerMode() != DisplayFooterMode::Off) {
      drawFooterRegion(m);
    }
    // Off grows back through renderPlayerLayout on the following tick.
    return;
  }
  uint8_t level = m.volume;
  const int oldRestore = volumeRestoreLevel;
  if (!PlayerState::instance().tryVolume(level, &volumeRestoreLevel) && paintedVolumeMix >= 0)
    level = paintedVolumeLevel;
  const bool changed = mix != paintedVolumeMix || level != paintedVolumeLevel ||
                       (!level && oldRestore != volumeRestoreLevel);
  const bool dragging = playerVolumeDragging();
  static uint32_t lastWaveMs = 0;
  // Stop only after sending the fully dimmed frame, even after a slow display tick.
  const bool faded = !level && lastWaveMs - volumeGlint.since >= FooterVolume::Glint::FadeMs;
  if (!changed && dragging == volumeGlint.tracking &&
      (dragging || now - lastWaveMs < 40 || faded)) return;
  lastWaveMs = now;
  volumeGlint.update(now, footerVolume.initialLevel, level, dragging);
  paintFooterVolume(m, level, mix);
  if (changed) paintPlayerLevel(m, level, mix, false);
  paintedVolumeMix = mix;
  paintedVolumeLevel = level;
}

#if HAS_TOUCH
static void renderPlayerBrightness(const DisplayModel& m) {
  if (!playerLight.motion.active || playerLayout.active()) return;
  const int mix = playerLight.motion.frame(millis());
  if (!playerLight.motion.active) {
    paintedLightMix = -1;
    drawInfoRegion(m);
    return;
  }
  const int value = (playerLight.level * 100 + 127) / 255;
  if (mix == paintedLightMix && value == paintedLightLevel) return;
  paintPlayerLevel(m, value, mix, true);
  paintedLightMix = mix;
  paintedLightLevel = value;
}

static String brightnessPercent(int value) {
  return String((value * 100 + 127) / 255) + "%";
}

static void drawBrightnessRow(int row, int value, int previous = -1) {
  using namespace TouchControls;
  const auto& t = I18n::current();
  const int y = brightnessY(row), cy = sy(y);
  setUiFont(FONT_MEDIUM);
  if (previous < 0) {
    const char* label = row == 0 ? t.TOUCH_BRIGHTNESS : row == 1 ? t.TOUCH_DAY : t.TOUCH_NIGHT;
    drawUiText(label, sx(24), sy(y - 36), *currentUiFont, cText, cBg, middle_left);
  } else {
    lcd.fillRect(sx(368), sy(y - 54), sx(94), sy(36), cBg);
    lcd.fillCircle(sx(brightnessThumb(previous)), cy, ss(13), cBg);
  }
  const auto ink = touchAccentInk(cBg);
  drawUiText(brightnessPercent(value), sx(456), sy(y - 36), *currentUiFont, ink, cBg, middle_right);
  const int left = sx(brightnessLeft), thumb = sx(brightnessThumb(value));
  const int right = sx(brightnessLeft + brightnessWidth);
  if (thumb < right) lcd.fillRect(thumb, cy - sy(3), right - thumb, sy(6), cLine);
  if (thumb > left) lcd.fillRect(left, cy - sy(3), thumb - left, sy(6), ink);
  lcd.fillCircle(thumb, cy, ss(12), ink);
  lcd.fillCircle(thumb, cy, ss(5), cBg);
}

static void drawBrightnessSettings(const AppConfig& config) {
  const auto& t = I18n::current();
  setUiFont(FONT_MEDIUM);
  for (int i = 0; i < 2; ++i) {
    const auto r = TouchControls::brightnessModeRect(i);
    const bool active = i == int(config.autoBrightness);
    const auto paper = active ? blend565(cAccent, cPanelAlt, 42) : cPanelAlt;
    lcd.fillRoundRect(sx(r.x), sy(r.y), sx(r.w), sy(r.h), ss(12), paper);
    const int cy = sy(r.y + r.h / 2);
    drawUiText(i ? t.TOUCH_SCHEDULED : t.TOUCH_MANUAL, sx(r.x + r.w / 2), cy,
               *currentUiFont, active ? touchAccentInk(paper) : cText, paper, middle_center);
    if (active) drawTouchIcon(lcd, TouchIcons::Check, sx(r.x + r.w - 20), cy, cAccent, paper);
  }
  if (config.autoBrightness) {
    drawBrightnessRow(1, config.dayBrightness);
    drawBrightnessRow(2, config.nightBrightness);
  } else drawBrightnessRow(0, config.brightness);
}

static void previewTouchBrightness(const AppConfig& config, const TouchControls::Command& command) {
  if (gesture.start.action != Action::BrightnessDrag) return;
  const int row = gesture.start.item;
  const int stored = row == 0 ? config.brightness : row == 1 ? config.dayBrightness : config.nightBrightness;
  if (gesture.down && !gesture.consumed) {
    const int value = TouchControls::brightnessValue(gesture.startX + gesture.confirmedX);
    if (value != brightnessPreview) {
      drawBrightnessRow(row, value, brightnessPreview < 0 ? stored : brightnessPreview);
      brightnessPreview = value;
    }
  } else if (command.action == Action::BrightnessDrag) {
    using TouchSettings::Field;
    const auto field = row == 0 ? Field::Brightness : row == 1 ? Field::DayBrightness : Field::NightBrightness;
    if (TouchSettings::submit(field, command.value)) {
      submittedPage = touchPage;
      return;
    }
    drawBrightnessRow(row, stored, brightnessPreview);
    brightnessPreview = -1;
  } else if (brightnessPreview >= 0) {
    // Cancelled by a second contact, a vertical escape or a new configuration.
    drawBrightnessRow(row, stored, brightnessPreview);
    brightnessPreview = -1;
  }
}

static void drawFooterChoices() {
  using namespace TouchControls;
  using namespace TouchSettings;
  const auto& t = I18n::current();
  const int footer = selectedFooter();
  const char* labels[] = {t.TOUCH_PLAYER, "VU", t.TOUCH_INFO, t.TOUCH_OFF};
  for (int i = 0; i < 4; ++i) {
    const auto r = footerGroupRect(i);
    const int cy = sy(r.y + r.h / 2);
    const bool active = i == footerGroup;
    const auto paper = active ? blend565(cAccent, cPanelAlt, 44) : cPanelAlt;
    lcd.fillRoundRect(sx(r.x), sy(r.y), sx(r.w), sy(r.h), ss(10), paper);
    setUiFont(FONT_MEDIUM);
    if (uiTextWidth(labels[i], *currentUiFont) > sx(r.w - 48)) setUiFont(FONT_SMALL);
    drawUiText(fitText(labels[i], sx(r.w - 48)), sx(r.x + 14), cy, *currentUiFont,
               active ? touchAccentInk(paper) : cText, paper, middle_left);
    if (active) lcd.fillRoundRect(sx(r.x), sy(r.y + 10), sx(4), sy(r.h - 20), ss(2), touchAccentInk(paper));
    if (i < 3) drawTouchIcon(lcd, TouchIcons::Chevron, sx(r.x + r.w - 19), cy, active ? cAccent : cMuted, paper);
    else if (footer == footerOff) drawTouchIcon(lcd, TouchIcons::Check, sx(r.x + r.w - 19), cy, cAccent, paper);
  }
  for (int row = 0; row < 3; ++row) {
    const auto r = footerOptionRect(row);
    const int index = footerGroups[footerGroup][row];
    if (index < 0) {
      lcd.fillRect(sx(r.x), sy(r.y), sx(r.w), sy(r.h), cBg);
      continue;
    }
    const int cy = sy(r.y + r.h / 2);
    const bool selected = index == footer;
    const auto paper = selected ? blend565(cAccent, cPanelAlt, 32) : cPanelAlt;
    lcd.fillRoundRect(sx(r.x), sy(r.y), sx(r.w), sy(r.h), ss(10), paper);
    const char* label = t.*footers[index].label;
    const int space = sx(r.w - 52);
    setUiFont(FONT_MEDIUM);
    if (uiTextWidth(label, *currentUiFont) > space) setUiFont(FONT_SMALL);
    drawUiText(fitText(label, space), sx(r.x + 16), cy, *currentUiFont, cText, paper, middle_left);
    if (selected) drawTouchIcon(lcd, TouchIcons::Check, sx(r.x + r.w - 20), cy, cAccent, paper);
  }
}

static void sendTouchEq(Eq::Send action) {
  if (action == Eq::Send::None) return;
  JsonDocument cmd(&eqAllocator);
  if (eqEdit.ten()) GraphicEq::writeBands(cmd, eqEdit.curve.graphic.gains);
  else {
    cmd["eqLow"] = eqEdit.curve.classic[0];
    cmd["eqMid"] = eqEdit.curve.classic[1];
    cmd["eqHigh"] = eqEdit.curve.classic[2];
  }
  cmd["persist"] = action == Eq::Send::Commit;
  settingsSaveError = cmd.overflowed() || !queuePlayerCommand(cmd);
  eqEdit.pending = !settingsSaveError;
  eqEdit.sentAt = millis();
}

static void cancelTouchEq() {
  sendTouchEq(eqEdit.cancel());
}

static int eqPresetCount() { return Eq::perPage + int(eqPresets.size()); }

static const char* eqPresetName(int index) {
  const auto& t = I18n::current();
  const char* names[] = {t.TOUCH_EQ_FLAT, "Pop", "Rock", "Dance", "Jazz",
                         t.TOUCH_EQ_CLASSICAL, t.TOUCH_EQ_VOICE, t.TOUCH_EQ_BASS};
  if (index < 0) return t.TOUCH_EQ_PRESETS;
  if (index < Eq::perPage) return names[index];
  return eqPresets[index - Eq::perPage]["name"] | "";
}

static bool eqPresetBands(int index, GraphicEq::Bands& bands) {
  if (index < 0 || index >= eqPresetCount()) return false;
  if (index < Eq::perPage) { bands = Eq::factory[index]; return true; }
  return GraphicEq::readBands(eqPresets[index - Eq::perPage]["bands"], bands);
}

static int activeEqPreset() {
  GraphicEq::Bands bands;
  for (int i = 0; i < eqPresetCount(); ++i)
    if (eqPresetBands(i, bands) && eqEdit.curve.graphic.gains == bands) return i;
  return -1;
}

static void eqButton(TouchControls::Rect r, const char* label, bool active, bool arrow = false) {
  int mid = sy(r.y + r.h / 2);
  uint16_t paper = active ? cAccent : cPanelAlt;
  uint16_t ink = active ? cOnAccent : cText;
  lcd.fillRoundRect(sx(r.x), sy(r.y), sx(r.w), sy(r.h), ss(12), paper);
  setUiFont(FONT_MEDIUM);
  const int width = sx(r.w - (arrow ? 46 : 12));
  if (uiTextWidth(label) > width) setUiFont(FONT_SMALL);
  drawUiText(fitText(label, width), sx(r.x + (r.w - (arrow ? 30 : 0)) / 2), mid,
             *currentUiFont, ink, paper, middle_center);
  if (arrow) drawTouchIcon(lcd, TouchIcons::Chevron, sx(r.x + r.w - 20), mid, cAccent, paper);
}

static void drawEqPresets() {
  const auto& t = I18n::current();
  const int page = eqEdit.page;
  const int last = (eqPresetCount() - 1) / Eq::perPage;
  setUiFont(FONT_MEDIUM);
  drawUiText(fitText(page ? t.TOUCH_EQ_MINE : t.TOUCH_EQ_PRESETS, sx(202)), sx(74), sy(31),
             *currentUiFont, cText, cBg, middle_left);
  if (last) {
    setUiFont(FONT_SMALL);
    drawUiText(String(page + 1) + "/" + String(last + 1), sx(310), sy(31), *currentUiFont, cMuted, cBg, middle_center);
    drawTouchIcon(lcd, TouchIcons::Chevron, sx(373), sy(31), page ? cAccent : cLine, cBg, true);
    drawTouchIcon(lcd, TouchIcons::Chevron, sx(441), sy(31), page < last ? cAccent : cLine, cBg);
  }
  const int active = activeEqPreset();
  for (int i = 0; i < Eq::perPage; ++i) {
    const int index = page * Eq::perPage + i;
    if (index < eqPresetCount()) eqButton(Eq::preset(i), eqPresetName(index), index == active);
  }
}

static const char* eqLabel(int i, bool detail = false) {
  if (eqEdit.ten()) {
    static const char* const shortNames[] = {"31","63","125","250","500","1k","2k","4k","8k","16k"};
    static const char* const names[] = {"31 Hz","63 Hz","125 Hz","250 Hz","500 Hz","1 kHz","2 kHz","4 kHz","8 kHz","16 kHz"};
    return detail ? names[i] : shortNames[i];
  }
  const auto& t = I18n::current();
  return i == 0 ? t.TOUCH_EQ_LOW : i == 1 ? t.TOUCH_EQ_MID : t.TOUCH_EQ_HIGH;
}

static void drawEqBand(int i, bool railOnly = false) {
  const bool ten = eqEdit.ten(), selected = i == eqEdit.selected;
  const int left = sx(Eq::left(i, ten)), right = sx(Eq::left(i + 1, ten));
  const int x = (left + right) / 2, y = sy(Eq::thumb(eqEdit.curve.band(i), ten));
  const int top = sy(Eq::top), bottom = sy(Eq::bottom), zero = sy(Eq::thumb(0, ten));
  const uint16_t ink = touchAccentInk(cBg);
  const uint16_t color = selected ? ink : blend565(ink, cBg, 160);
  const int w = ss(16);
  // Only the captured rail changes during a drag. No full-screen clear.
  lcd.fillRect(x - w, sy(64), 2 * w + 1, sy(226) - sy(64), cBg);
  lcd.fillRoundRect(x - w / 2, top - w / 2, w, bottom - top + w, w / 2, cPanelAlt);
  lcd.fillRoundRect(x - w / 2, y - w / 2, w, bottom - y + w, w / 2, color);
  lcd.drawFastHLine(x - w, zero, 2 * w + 1, cMuted);
  lcd.fillCircle(x, y, ss(11), selected ? ink : cText);
  lcd.fillCircle(x, y, ss(4), cBg);
  if (railOnly) return;
  lcd.fillRect(left, sy(227), right - left, sy(258) - sy(227), cBg);
  setUiFont(ten ? FONT_SMALL : FONT_MEDIUM);
  drawUiText(fitText(eqLabel(i), right - left - 1), x, sy(242), *currentUiFont,
             selected ? ink : cText, cBg, middle_center);
}

static void drawEqValue() {
  lcd.fillRect(sx(108), sy(262), sx(264), sy(54), cBg);
  setUiFont(FONT_MEDIUM);
  const int db = eqEdit.value();
  String text = String(eqLabel(eqEdit.selected, true)) + "   " + (db > 0 ? "+" : "") + String(db) + " dB";
  if (settingsSaveError) text = I18n::current().TOUCH_SAVE_FAILED;
  if (uiTextWidth(text) > sx(256)) setUiFont(FONT_SMALL);
  drawUiText(fitText(text, sx(256)), sx(240), sy(288), *currentUiFont, touchAccentInk(cBg), cBg, middle_center);
}

static void drawEqPresetButton() {
  eqButton(Eq::presets, eqEdit.ten() ? eqPresetName(activeEqPreset()) : I18n::current().TOUCH_EQ_RESET,
           false, eqEdit.ten());
}

static void drawEqualizer() {
  const auto& t = I18n::current();
  eqButton(Eq::classic, t.TOUCH_EQ_3, !eqEdit.ten());
  eqButton(Eq::graphic, t.TOUCH_EQ_10, eqEdit.ten());
  drawEqPresetButton();
  for (int i = 0; i < Eq::count(eqEdit.ten()); ++i) drawEqBand(i);
  for (auto r : {Eq::less, Eq::more}) {
    lcd.fillRoundRect(sx(r.x), sy(r.y), sx(r.w), sy(r.h), ss(18), cPanelAlt);
    drawTouchIcon(lcd, r.x == Eq::less.x ? TouchIcons::Minus : TouchIcons::Plus,
                  sx(r.x + r.w / 2), sy(r.y + r.h / 2), cAccent, cPanelAlt);
  }
  drawEqValue();
}

static void drawTouchSettings() {
  using namespace TouchSettings;
  const auto& t = I18n::current();
  const auto& config = AppConfig::instance();
  const int footer = selectedFooter(), theme = selectedTheme();
  const bool main = touchPage == View::Settings, palette = touchPage == View::ThemeChoices;
  const char* title = main ? t.TOUCH_SETTINGS : palette ? t.TOUCH_THEME :
                      touchPage == View::Brightness ? t.TOUCH_BRIGHTNESS : t.TOUCH_FOOTER;
  lcd.fillScreen(cBg);
  drawTouchIcon(lcd, TouchIcons::Chevron, sx(36), sy(31), cAccent, cBg, true);
  settingsRevision = config.revision();
  if (touchPage == View::Equalizer) return drawEqualizer();
  if (touchPage == View::EqPresets) return drawEqPresets();
  setUiFont(FONT_MEDIUM);
  drawUiText(title, sx(76), sy(31), *currentUiFont, cText, cBg, middle_left);
  if (settingsSaveError) {
    setUiFont(FONT_SMALL);
    drawUiText(t.TOUCH_SAVE_FAILED, sx(462), sy(31), *currentUiFont, cAccent, cBg, middle_right);
  }
  if (main && !settingsSaveError) eqButton(Eq::shortcut, t.TOUCH_EQ, false, true);
  if (touchPage == View::Brightness) return drawBrightnessSettings(config);
  if (touchPage == View::FooterChoices) return drawFooterChoices();
  if (main) {
    const bool led = ledAvailable();
    const auto ink = touchAccentInk(cPanelAlt);
    const String brightness = config.autoBrightness ? String(t.TOUCH_SCHEDULED) : brightnessPercent(config.brightness);
    for (const auto& button : TouchControls::settingsRows) {
      const auto& r = button.rect;
      const int cy = sy(r.y + r.h / 2);
      const bool isFooter = button.action == Action::FooterChoices;
      const bool isLed = button.action == Action::ToggleLed;
      const bool isInvert = button.action == Action::ToggleInvert;
      const bool isBrightness = button.action == Action::Brightness;
      const bool toggle = isLed || isInvert;
      const bool enabled = isInvert ? config.displayInvert : config.frontLedEnabled;
      const char* name = isFooter ? t.TOUCH_FOOTER : isLed ? t.TOUCH_LED : isInvert ? t.TOUCH_INVERT :
                         isBrightness ? t.TOUCH_BRIGHTNESS : t.TOUCH_THEME;
      const char* value = isFooter ? (footer >= 0 ? t.*footers[footer].label : "") :
          toggle ? (isLed && !led ? t.TOUCH_LED_MISSING : enabled ? t.TOUCH_ON : t.TOUCH_OFF) :
          isBrightness ? brightness.c_str() :
          (theme >= 0 ? t.*themes[theme].label : "");
      lcd.fillRoundRect(sx(r.x), sy(r.y), sx(r.w), sy(r.h), ss(12), cPanelAlt);
      if (isFooter || isLed) drawTouchIcon(lcd, isLed ? TouchIcons::Bulb : TouchIcons::Meter, sx(50), cy,
                                            isLed && !led ? cMuted : cAccent, cPanelAlt);
      else if (isBrightness) drawTouchSun(lcd, sx(50), cy, ink);
      else {
        lcd.fillCircle(sx(50), cy, ss(10), isInvert ? ink : cAccent);
        if (isInvert) {
          lcd.fillRect(sx(50), cy - ss(10), ss(11), ss(21), cPanelAlt);
          lcd.drawCircle(sx(50), cy, ss(10), ink);
        }
      }
      setUiFont(FONT_MEDIUM);
      if (uiTextWidth(value, *currentUiFont) > sx(172)) setUiFont(FONT_SMALL);
      const String valueText = fitText(value, sx(172));
      const int valueRight = sx(toggle ? 382 : 407);
      const int labelWidth = valueRight - uiTextWidth(valueText, *currentUiFont) - sx(94);
      drawUiText(valueText, valueRight, cy, *currentUiFont,
                 blend565(cText, cMuted, 76), cPanelAlt, middle_right);
      setUiFont(FONT_MEDIUM);
      if (uiTextWidth(name, *currentUiFont) > labelWidth) setUiFont(FONT_SMALL);
      drawUiText(fitText(name, labelWidth), sx(82), cy, *currentUiFont, isLed && !led ? cMuted : cText, cPanelAlt, middle_left);
      if (!toggle) drawTouchIcon(lcd, TouchIcons::Chevron, sx(434), cy, cMuted, cPanelAlt);
      else if (isInvert || led) {
        lcd.fillRoundRect(sx(399), cy - sy(11), sx(44), sy(22), ss(11), enabled ? ink : cLine);
        lcd.fillCircle(sx(enabled ? 432 : 410), cy, ss(8), enabled ? cBg : cText);
      }
    }
    return;
  }
  const int count = std::size(themes);
  for (int i = 0; i < count; ++i) {
    const auto r = TouchControls::themeRect(i);
    const int cy = sy(r.y + r.h / 2);
    const bool selected = i == theme;
    const auto paper = selected ? blend565(cAccent, cPanelAlt, 32) : cPanelAlt;
    lcd.fillRoundRect(sx(r.x), sy(r.y), sx(r.w), sy(r.h), ss(10), paper);
    const auto rgb = themeAccentRgb(themes[i].key);
    lcd.fillCircle(sx(r.x + 24), cy, ss(10), lcd.color565(rgb.r, rgb.g, rgb.b));
    lcd.drawCircle(sx(r.x + 24), cy, ss(10), cMuted);
    const char* label = t.*themes[i].label;
    const int inset = 47;
    const int space = sx(r.w - inset - (selected ? 28 : 12));
    setUiFont(FONT_MEDIUM);
    if (uiTextWidth(label, *currentUiFont) > space) setUiFont(FONT_SMALL);
    drawUiText(fitText(label, space), sx(r.x + inset), cy, *currentUiFont, cText, paper, middle_left);
    if (selected) drawTouchIcon(lcd, TouchIcons::Check, sx(r.x + r.w - 15), cy, cAccent, paper);
  }
}
#endif

static bool displayModelsDifferForPlaybackInteraction(const DisplayModel& a, const DisplayModel& b) {
  return a.apMode != b.apMode ||
         a.playing != b.playing ||
         a.stationId != b.stationId;
}

static String digitalClockText(unsigned minuteOfDay) {
  char out[6];
  snprintf(out, sizeof(out), "%02u:%02u", minuteOfDay / 60 % 24, minuteOfDay % 60);
  return String(out);
}

static String clockDateLine(const struct tm& timeinfo) {
  int year = constrain(timeinfo.tm_year + 1900, 0, 9999);
  int month = constrain(timeinfo.tm_mon + 1, 1, 12);
  int day = constrain(timeinfo.tm_mday, 1, 31);
  char date[16];
  const bool hungarian = strcmp(I18n::current().LANGUAGE_CODE, "hu") == 0;
  snprintf(date, sizeof(date), hungarian ? "%04d.%02d.%02d." : "%04d-%02d-%02d", year, month, day);

  return String(date);
}

static void drawClockSurface() {
  lcd.fillRect(0, 0, SCREEN_W, SCREEN_H, cBg);
  clockWaveLastFilled = -1;
}

static void writeClockPixel(int x, int y, uint16_t color, uint8_t alpha) {
  if (!alpha) return;
  if (!clockTile) {
    lcd.writePixel(x, y, blend565(color, cBg, alpha));
    return;
  }
  const int localX = x - clockTile->x;
  const int localY = y - clockTile->y;
  if (localX < 0 || localY < 0 || localX >= clockTile->width || localY >= clockTile->height) return;
  uint16_t& pixel = clockTile->pixels[localY * clockTile->width + localX];
  pixel = blend565(color, pixel, alpha);
}

// Composite anti-aliased text one scanline at a time. Even the large digits
// need only SCREEN_W * 2 scratch bytes, with no PSRAM sprite or DMA-heap reserve.
// The same baseline is shared by differently colored portions of a word/time.
static void drawClockText(const String& text, int anchorX, int centerY,
                          const LcdFont& font, uint16_t color,
                          textdatum_t datum = middle_center,
                          int accentFrom = -1, int accentTo = -1,
                          const PlayerLayout::Rect* field = nullptr, bool playerFooter = false) {
  struct ClockGlyphRun { GlyphInfo glyph; int x; bool accent; };
  ClockGlyphRun runs[32];
  int count = 0;
  int advance = 0;
  int top = 255;
  int bottom = 0;
  int left = 0;
  int right = 0;
  const char* cursor = text.c_str();
  while (*cursor && count < 32) {
    GlyphInfo glyph;
    if (!findGlyph(font, nextUtf8Codepoint(cursor), glyph)) continue;
    runs[count] = {glyph, advance, count >= accentFrom && count < accentTo};
    if (glyph.width && glyph.height) {
      top = min(top, static_cast<int>(glyph.yOffset));
      bottom = max(bottom, glyph.yOffset + glyph.height);
      left = min(left, advance + glyph.xOffset);
      right = max(right, advance + glyph.xOffset + glyph.width);
    }
    advance += glyph.xAdvance;
    ++count;
  }
  if (bottom <= top && !field) return;
  right = max(right, advance);
  int x = anchorX;
  if (datum == middle_center) x -= advance / 2;
  else if (datum == middle_right) x -= advance;
  const int x0 = max(0, field ? field->x : x + left);
  const int x1 = min(SCREEN_W, field ? field->x + field->w : x + right);
  const int width = x1 - x0;
  const int y = playerFooter ? centerY - fontLineHeight(font) / 2 : centerY - (bottom - top) / 2 - top;
  const int y0 = max(0, field ? field->y : y + top);
  const int y1 = min(SCREEN_H, field ? field->y + field->h : y + bottom);
  if (width <= 0 || y1 <= y0) return;

  const uint8_t* bitmap = fontBitmap(font);
  if (clockTile) {
    for (int i = 0; i < count; ++i) {
      const GlyphInfo& glyph = runs[i].glyph;
      const int glyphX = x + runs[i].x + glyph.xOffset;
      const int glyphY = y + glyph.yOffset;
      const int col0 = max(0, clockTile->x - glyphX);
      const int col1 = min(static_cast<int>(glyph.width), clockTile->x + clockTile->width - glyphX);
      const int row0 = max(0, clockTile->y - glyphY);
      const int row1 = min(static_cast<int>(glyph.height), clockTile->y + clockTile->height - glyphY);
      for (int row = row0; row < row1; ++row) {
        for (int col = col0; col < col1; ++col) {
          const uint32_t index = static_cast<uint32_t>(row) * glyph.width + col;
          const uint8_t packed = pgm_read_byte(&bitmap[glyph.offset + index / 2]);
          const uint8_t alpha = (index & 1) ? packed & 15 : packed >> 4;
          writeClockPixel(glyphX + col, glyphY + row, runs[i].accent ? cAccent : color, alpha * 17);
        }
      }
    }
    return;
  }

  uint16_t shades[2][16];
  for (int alpha = 0; alpha < 16; ++alpha) {
    shades[0][alpha] = blend565(color, cBg, alpha * 17);
    shades[1][alpha] = blend565(cAccent, cBg, alpha * 17);
  }
  uint16_t pixels[SCREEN_W];
  lcd.startWrite();
  lcd.setAddrWindow(x0, y0, width, y1 - y0);
  for (int row = y0; row < y1; ++row) {
    const uint16_t background = playerFooter ? playerSurfaceColorAtY(row) : cBg;
    std::fill_n(pixels, width, background);
    for (int i = 0; i < count; ++i) {
      const GlyphInfo& glyph = runs[i].glyph;
      const int glyphRow = row - y - glyph.yOffset;
      if (glyphRow < 0 || glyphRow >= glyph.height) continue;
      const int glyphX = x + runs[i].x + glyph.xOffset - x0;
      for (int col = 0; col < glyph.width; ++col) {
        const int dest = glyphX + col;
        if (dest < 0 || dest >= width) continue;
        const uint32_t index = static_cast<uint32_t>(glyphRow) * glyph.width + col;
        const uint8_t packed = pgm_read_byte(&bitmap[glyph.offset + index / 2]);
        const uint8_t alpha = (index & 1) ? packed & 15 : packed >> 4;
        if (alpha) pixels[dest] = playerFooter ? blend565(color, background, alpha * 17)
                                               : shades[runs[i].accent ? 1 : 0][alpha];
      }
    }
    // Native RGB565, explicitly swapped for the panel; never inherit artwork
    // or station-picker byte-order settings.
    lcd.writePixels(pixels, width, true);
  }
  lcd.endWrite();
}

static void drawDateTimeFooterLine(const String& line, bool sameDate) {
  const int height = fontLineHeight(*currentUiFont);
  PlayerLayout::Rect field{0, FOOTER_TEXT_CENTER_Y - height / 2, SCREEN_W, height};
  // The five trailing HH:MM characters have a fixed total advance in both UI fonts.
  if (sameDate && line.length() >= 5 && line[line.length() - 3] == ':') {
    const int width = uiTextWidth(line);
    field.w = uiTextWidth(line.substring(line.length() - 5));
    field.x = SCREEN_W / 2 - width / 2 + width - field.w;
  }
  drawClockText(line, SCREEN_W / 2, FOOTER_TEXT_CENTER_Y, *currentUiFont, cAccent,
                middle_center, -1, -1, &field, true);
}

static void drawClockLabel(const String& text, int x, int y, int maxWidth,
                           textdatum_t datum = middle_center) {
  const LcdFont* font = uiFontForSize(2);
  const int height = fontLineHeight(*font);
  const int left = datum == middle_left ? x : datum == middle_right ? x - maxWidth : x - maxWidth / 2;
  const PlayerLayout::Rect field{left, y - height / 2, maxWidth, height};
  if (uiTextWidth(text, *font) > maxWidth) font = &kLcdFontSmall;
  drawClockText(fitTextForFont(text, maxWidth, *font), x, y, *font, cText, datum, -1, -1, &field);
}

static void drawClockBrand(int centerX, int centerY) {
  const LcdFont& font = COMPACT_LCD ? kLcdFontSmall : kLcdFontArtist;
  drawClockText("SimpleRadio", centerX, centerY, font, cText, middle_center, 6, 11);
}

static void drawDigitalClockDate(const struct tm& timeinfo, bool haveTime) {
  const String date = haveTime ? clockDateLine(timeinfo) : String(I18n::current().TIME_SYNC);
  const String weekday = haveTime ? String(I18n::current().weekday(timeinfo.tm_wday % 7)) : String("");
  drawClockLabel(date, sx(32), sy(58), sx(236), middle_left);
  drawClockLabel(weekday, SCREEN_W - sx(32), sy(58), sx(160), middle_right);
}

static void drawDigitalClockTime(const struct tm& timeinfo, bool haveTime, int previousMinute = -1) {
  const LcdFont& font = COMPACT_LCD ? kClockFontTimeCompact : kClockFontTime;
  if (!haveTime) {
    drawClockText("--:--", SCREEN_W / 2, sy(142), font, cMuted);
    return;
  }
  const String digits = digitalClockText(timeinfo.tm_hour * 60 + timeinfo.tm_min);
  const String before = previousMinute < 0 ? String() : digitalClockText(previousMinute);
  // The clock fonts have tabular digits. Use the zero's full ink height for
  // every cell so a shorter digit cannot move the colon or leave old pixels.
  GlyphInfo zero;
  findGlyph(font, '0', zero);
  const int top = sy(142) - zero.height / 2;
  int x = SCREEN_W / 2 - uiTextWidth(digits, font) / 2;
  for (unsigned i = 0; i < digits.length(); ++i) {
    GlyphInfo glyph;
    findGlyph(font, digits[i], glyph);
    if (i >= before.length() || digits[i] != before[i]) {
      const int inkTop = top + glyph.yOffset - zero.yOffset;
      const int cellTop = min(top, inkTop);
      const int cellBottom = max(top + zero.height, inkTop + glyph.height);
      const PlayerLayout::Rect cell{x, cellTop, glyph.xAdvance, cellBottom - cellTop};
      const int centerY = inkTop + glyph.height / 2;
      drawClockText(String(digits[i]), x, centerY, font, i < 3 ? cAccent : cText,
                    middle_left, -1, -1, &cell);
    }
    x += glyph.xAdvance;
  }
}

static void drawDigitalClockSecondBar(const struct tm& timeinfo, bool haveTime) {
  const int filled = haveTime ? constrain(timeinfo.tm_sec, 0, 59) : 0;
  if (filled == clockWaveLastFilled) return;
  // Reuse the volume/boot geometry, contour and partial-height fill verbatim.
  // Only the source of progress differs: elapsed seconds instead of volume.
  VuLayout layout = volumeMeterLayout();
  layout.axisY = sy(233);
  layout.maxH = min(layout.maxH, sy(23));
  layout.clearY = layout.axisY - layout.maxH - 1;
  layout.clearH = layout.maxH * 2 + 3;
  const uint32_t units = static_cast<uint32_t>(filled) * VU_BAR_COUNT * 256U / 59U;
  const uint32_t previousUnits = clockWaveLastFilled < 0 ? 0
    : static_cast<uint32_t>(clockWaveLastFilled) * VU_BAR_COUNT * 256U / 59U;
  const uint16_t ghost = blend565(cLine, cBg, 118);
  lcd.startWrite();
  for (int i = 0; i < VU_BAR_COUNT; ++i) {
    const int fill = constrain(static_cast<int32_t>(units) - i * 256, 0, 256);
    const int before = constrain(static_cast<int32_t>(previousUnits) - i * 256, 0, 256);
    if (clockWaveLastFilled >= 0 && fill == before) continue;
    lcd.fillRect(vuBarXInLayout(layout, i), layout.clearY, VU_BAR_W, layout.clearH, cBg);
    drawVolumeMeterBar(nullptr, layout, i, 0, volumeMeterGhostHeight(i, layout.maxH), ghost);
    if (fill > 0) {
      const uint8_t target = volumeMeterTargetHeight(i, layout.maxH, 0, false);
      const uint8_t height = max<int>(VU_MIN_H, target * fill / 256);
      drawVolumeMeterBar(nullptr, layout, i, 0, height, cAccent);
    }
  }
  lcd.endWrite();
  clockWaveLastFilled = filled;
}

static void drawDigitalClockFooter() {
  drawClockBrand(SCREEN_W / 2, sy(284));
}

static void drawDigitalClock(const struct tm& timeinfo, bool haveTime) {
  drawClockSurface();
  drawDigitalClockDate(timeinfo, haveTime);
  drawDigitalClockTime(timeinfo, haveTime);
  drawDigitalClockSecondBar(timeinfo, haveTime);
  drawDigitalClockFooter();
}

static void drawClockStroke(int x1, int y1, int x2, int y2, uint16_t color, int width) {
  const float dx = x2 - x1;
  const float dy = y2 - y1;
  const float lengthSquared = dx * dx + dy * dy;
  const float radius = max(1, width) * 0.5f;
  const float edge = radius + 0.5f;
  const int left = max(clockTile ? clockTile->x : 0, static_cast<int>(floorf(min(x1, x2) - edge)));
  const int right = min(clockTile ? clockTile->x + clockTile->width - 1 : SCREEN_W - 1,
                        static_cast<int>(ceilf(max(x1, x2) + edge)));
  const int top = max(clockTile ? clockTile->y : 0, static_cast<int>(floorf(min(y1, y2) - edge)));
  const int bottom = min(clockTile ? clockTile->y + clockTile->height - 1 : SCREEN_H - 1,
                         static_cast<int>(ceilf(max(y1, y2) + edge)));
  // The clock has a known solid background, so anti-aliasing needs neither
  // framebuffer allocation nor LCD readback (our SPI wiring has no MISO).
  for (int y = top; y <= bottom; ++y) {
    for (int x = left; x <= right; ++x) {
      const float along = lengthSquared > 0.0f
        ? constrain(((x - x1) * dx + (y - y1) * dy) / lengthSquared, 0.0f, 1.0f) : 0.0f;
      const float px = x - x1 - along * dx;
      const float py = y - y1 - along * dy;
      const float distanceSquared = px * px + py * py;
      if (distanceSquared >= edge * edge) continue;
      const float coverage = min(1.0f, edge - sqrtf(distanceSquared));
      writeClockPixel(x, y, color, static_cast<uint8_t>(coverage * 255.0f));
    }
  }
}

struct ClockHandSegment {
  int x1, y1, x2, y2, width;
};

static ClockHandSegment clockHandSegment(int cx, int cy, float angle, int length,
                                         int width, int tail = 0) {
  const float dx = cosf(angle);
  const float dy = sinf(angle);
  return {cx - static_cast<int>(lroundf(dx * tail)), cy - static_cast<int>(lroundf(dy * tail)),
          cx + static_cast<int>(lroundf(dx * length)), cy + static_cast<int>(lroundf(dy * length)), width};
}

static bool clockHandChanged(const ClockHandSegment& before, const ClockHandSegment& after) {
  return before.x1 != after.x1 || before.y1 != after.y1 || before.x2 != after.x2 ||
         before.y2 != after.y2 || before.width != after.width;
}

static bool clockHandTouchesTile(const ClockHandSegment& hand, const ClockTile& tile) {
  const int pad = (hand.width + 1) / 2 + 1;
  return min(hand.x1, hand.x2) - pad < tile.x + tile.width &&
         max(hand.x1, hand.x2) + pad >= tile.x &&
         min(hand.y1, hand.y2) - pad < tile.y + tile.height &&
         max(hand.y1, hand.y2) + pad >= tile.y;
}

static void drawClockHand(int cx, int cy, float angle, int length, uint16_t color,
                          int width, int tail = 0) {
  const ClockHandSegment hand = clockHandSegment(cx, cy, angle, length, width, tail);
  drawClockStroke(hand.x1, hand.y1, hand.x2, hand.y2, color, width);
}

static void drawClockWaveHand(int cx, int cy, float angle) {
  const float dx = cosf(angle);
  const float dy = sinf(angle);
  const int length = ss(108);
  const int tail = ss(20);
  const int maxHeight = max(2, ss(8));
  const int width = max(2, ss(3));
  // Rotate the existing VU/boot contour as a whole: the bars stay
  // perpendicular to the hand, with a short counterweight behind the pivot.
  for (int i = 0; i < VU_BAR_COUNT; ++i) {
    const float along = -static_cast<float>(tail) +
      static_cast<float>(length + tail) * i / (VU_BAR_COUNT - 1);
    int height = max(1, (kVuShape[i] * maxHeight + 127) / 255);
    const int endDistance = min(i, VU_BAR_COUNT - 1 - i);
    if (endDistance < 2) height = min(height, max(1, maxHeight * (endDistance + 1) / 3));
    const int halfStroke = max(0, height - (width + 1) / 2);
    const int x1 = cx + static_cast<int>(lroundf(dx * along - dy * halfStroke));
    const int y1 = cy + static_cast<int>(lroundf(dy * along + dx * halfStroke));
    const int x2 = cx + static_cast<int>(lroundf(dx * along + dy * halfStroke));
    const int y2 = cy + static_cast<int>(lroundf(dy * along - dx * halfStroke));
    drawClockStroke(x1, y1, x2, y2, cAccent, width);
  }
}

static void resetAnalogClockHandCache() {
  analogClockHandsValid = false;
}

static void analogClockAngles(const struct tm& timeinfo, bool haveTime, float& hourAngle, float& minuteAngle, float& secondAngle) {
  const int second = haveTime ? timeinfo.tm_sec : 0;
  const int minute = haveTime ? timeinfo.tm_min : 0;
  const int hour = haveTime ? timeinfo.tm_hour % 12 : 10;

  hourAngle = ((static_cast<float>(hour) + minute / 60.0f + second / 3600.0f) / 12.0f) * CLOCK_PI * 2.0f - CLOCK_PI / 2.0f;
  minuteAngle = ((static_cast<float>(minute) + second / 60.0f) / 60.0f) * CLOCK_PI * 2.0f - CLOCK_PI / 2.0f;
  secondAngle = (static_cast<float>(second) / 60.0f) * CLOCK_PI * 2.0f - CLOCK_PI / 2.0f;
}

static void drawAnalogClockMarks(int cx, int cy, int radius, uint16_t faceBg) {
  if (!clockTile) lcd.startWrite();
  for (int i = 0; i < 60; ++i) {
    float angle = (static_cast<float>(i) / 60.0f) * CLOCK_PI * 2.0f - CLOCK_PI / 2.0f;
    int outer = radius;
    const bool cardinal = i % 15 == 0;
    int inner = radius - ss(cardinal ? 18 : i % 5 == 0 ? 16 : 5);
    uint16_t color = cardinal ? cAccent : i % 5 == 0 ? cText : cMuted;
    int x1 = cx + static_cast<int>(cosf(angle) * inner);
    int y1 = cy + static_cast<int>(sinf(angle) * inner);
    int x2 = cx + static_cast<int>(cosf(angle) * outer);
    int y2 = cy + static_cast<int>(sinf(angle) * outer);
    drawClockStroke(x1, y1, x2, y2, color, cardinal ? max(3, ss(8)) : i % 5 == 0 ? max(2, ss(6)) : 1);
  }
  if (!clockTile) lcd.endWrite();
  const LcdFont& font = COMPACT_LCD ? kLcdFontMedium : kLcdFontArtist;
  const int labelRadius = radius - ss(34);
  drawClockText("12", cx, cy - labelRadius, font, cAccent);
  drawClockText("3", cx + labelRadius, cy, font, cAccent);
  drawClockText("6", cx, cy + labelRadius, font, cAccent);
  drawClockText("9", cx - labelRadius, cy, font, cAccent);
  (void)faceBg;
}

static void drawAnalogClockHands(float hourAngle, float minuteAngle, float secondAngle) {
  const int cx = sx(158);
  const int cy = sy(156);
  if (!clockTile) lcd.startWrite();
  drawClockHand(cx, cy, hourAngle, ss(60), cText, max(2, ss(6)));
  drawClockHand(cx, cy, minuteAngle, ss(98), cText, max(2, ss(4)));
  drawClockWaveHand(cx, cy, secondAngle);
  drawClockStroke(cx, cy, cx, cy, cAccent, max(6, ss(12)));
  if (!clockTile) lcd.endWrite();
}

static void drawAnalogClockFace(const struct tm& timeinfo, bool haveTime) {
  const int cx = sx(158);
  const int cy = sy(156);
  drawAnalogClockMarks(cx, cy, ss(123), cBg);
  if (!haveTime) return;

  float hourAngle;
  float minuteAngle;
  float secondAngle;
  analogClockAngles(timeinfo, haveTime, hourAngle, minuteAngle, secondAngle);
  drawAnalogClockHands(hourAngle, minuteAngle, secondAngle);
  analogClockLastHourAngle = hourAngle;
  analogClockLastMinuteAngle = minuteAngle;
  analogClockLastSecondAngle = secondAngle;
  analogClockHandsValid = true;
}

static void drawAnalogClockHandsOnly(const struct tm& timeinfo, bool haveTime) {
  if (!haveTime) return;
  const int cx = sx(158);
  const int cy = sy(156);

  float hourAngle;
  float minuteAngle;
  float secondAngle;
  analogClockAngles(timeinfo, haveTime, hourAngle, minuteAngle, secondAngle);

  if (!analogClockHandsValid) {
    drawAnalogClockFace(timeinfo, haveTime);
    return;
  }

  const ClockHandSegment before[3] = {
    clockHandSegment(cx, cy, analogClockLastHourAngle, ss(60), max(2, ss(6))),
    clockHandSegment(cx, cy, analogClockLastMinuteAngle, ss(98), max(2, ss(4))),
    clockHandSegment(cx, cy, analogClockLastSecondAngle, ss(108), max(2, ss(18)), ss(20))
  };
  const ClockHandSegment after[3] = {
    clockHandSegment(cx, cy, hourAngle, ss(60), max(2, ss(6))),
    clockHandSegment(cx, cy, minuteAngle, ss(98), max(2, ss(4))),
    clockHandSegment(cx, cy, secondAngle, ss(108), max(2, ss(18)), ss(20))
  };
  const bool changed[3] = {
    clockHandChanged(before[0], after[0]), clockHandChanged(before[1], after[1]),
    clockHandChanged(before[2], after[2])
  };

  // Compose each changed tile completely before sending it to the LCD. The
  // old hands are never erased on-screen; the second-hand bounds include the
  // full transverse waveform, and overlapping hands/labels are
  // restored together. This uses 1.5 KB of the existing display task's stack;
  // no persistent framebuffer, PSRAM slot or internal heap allocation.
  static constexpr int tileWidth = 32;
  static constexpr int tileHeight = 24;
  uint16_t pixels[tileWidth * tileHeight];
  const int extent = ss(131);
  const int left = max(0, cx - extent);
  const int right = min(SCREEN_W, cx + extent + 1);
  const int top = max(0, cy - extent);
  const int bottom = min(SCREEN_H, cy + extent + 1);
  for (int y = top; y < bottom; y += tileHeight) {
    for (int x = left; x < right; x += tileWidth) {
      ClockTile tile = {pixels, x, y, min(tileWidth, right - x), min(tileHeight, bottom - y)};
      bool dirty = false;
      for (int hand = 0; hand < 3; ++hand) {
        if (changed[hand] && (clockHandTouchesTile(before[hand], tile) || clockHandTouchesTile(after[hand], tile))) {
          dirty = true;
          break;
        }
      }
      if (!dirty) continue;
      for (int i = 0; i < tile.width * tile.height; ++i) pixels[i] = cBg;
      clockTile = &tile;
      drawAnalogClockMarks(cx, cy, ss(123), cBg);
      drawAnalogClockHands(hourAngle, minuteAngle, secondAngle);
      clockTile = nullptr;
      lcd.startWrite();
      lcd.setAddrWindow(tile.x, tile.y, tile.width, tile.height);
      lcd.writePixels(pixels, tile.width * tile.height, true);
      lcd.endWrite();
    }
  }

  analogClockLastHourAngle = hourAngle;
  analogClockLastMinuteAngle = minuteAngle;
  analogClockLastSecondAngle = secondAngle;
  analogClockHandsValid = true;
}

static void drawAnalogClockCaption(const struct tm& timeinfo, bool haveTime) {
  const int x = sx(300);
  const int width = SCREEN_W - x - sx(20);
  const int centerX = x + width / 2;
  const String yearMonth = haveTime
    ? String(timeinfo.tm_year + 1900) + " " + I18n::current().month(constrain(timeinfo.tm_mon, 0, 11))
    : String(I18n::current().TIME_SYNC);
  drawClockLabel(yearMonth, centerX, sy(100), width);
  const LcdFont& font = COMPACT_LCD ? kClockFontDayCompact : kClockFontDay;
  GlyphInfo zero;
  findGlyph(font, '0', zero);
  const PlayerLayout::Rect field{x, sy(160) - zero.height / 2, width, zero.height};
  drawClockText(haveTime ? String(timeinfo.tm_mday) : String("--"),
                centerX, sy(160), font, haveTime ? cAccent : cMuted, middle_center, -1, -1, &field);
  if (haveTime) drawClockLabel(I18n::current().weekday(timeinfo.tm_wday % 7), centerX, sy(217), width);
}

static void drawAnalogClock(const struct tm& timeinfo, bool haveTime) {
  drawClockSurface();
  resetAnalogClockHandCache();
  drawAnalogClockFace(timeinfo, haveTime);
  drawAnalogClockCaption(timeinfo, haveTime);
  drawClockBrand((sx(300) + SCREEN_W - sx(20)) / 2, sy(252));
}

void Display::startTask() {
  if (taskStarted) return;
  if (!pendingMutex) {
    pendingMutex = xSemaphoreCreateMutex();
  }
  if (!pendingMutex) {
    Serial.println("[display] pending mutex create failed");
    return;
  }

  BaseType_t ok = xTaskCreatePinnedToCore(
    displayTaskEntry,
    "display",
    DISPLAY_TASK_STACK,
    nullptr,
    1,
    &taskHandle,
    DISPLAY_TASK_CORE
  );
  if (ok == pdPASS) {
    taskStarted = true;
    Serial.printf("[display] task started on core %d\n", DISPLAY_TASK_CORE);
  } else {
    taskHandle = nullptr;
    Serial.println("[display] task start failed");
  }
}

void Display::taskLoop() {
  restoreAfterUpdate();
  DisplayModel model;
  bool hasModel = false;
  bool applyConfigRequest = false;
  bool activityRequest = false;
  bool artworkRefreshRequest = false;
  int bootProgressRequest = -1;
  bool bootFinishRequest = false;
  int pickerAction = 0;
  int pickerStationId = -1;
  uint32_t pickerRequest = 0;

  if (pendingMutex && xSemaphoreTake(pendingMutex, pdMS_TO_TICKS(2)) == pdTRUE) {
    if (hasPendingModel) {
      model = pendingModel;
      hasModel = true;
      hasPendingModel = false;
    }
    bootProgressRequest = pendingBootProgress;
    pendingBootProgress = -1;
    bootFinishRequest = pendingBootFinish;
    pendingBootFinish = false;
    pickerAction = pendingPickerAction;
    pickerStationId = pendingPickerStationId;
    pickerRequest = pendingPickerRequest;
    pendingPickerAction = 0;
    pendingPickerStationId = -1;
    pendingPickerRequest = 0;
    xSemaphoreGive(pendingMutex);
  }

  // Flag-only requests must survive contention with model/string copies.
  applyConfigRequest = pendingConfigApply.exchange(false);
  activityRequest = pendingActivity.exchange(false);
  artworkRefreshRequest = pendingArtworkRefresh.exchange(false);

  // Open the list before an unrelated model update can paint the player again.
  if (pickerAction == 1) showStationPickerNow(pickerStationId, pickerRequest);
  if (activityRequest && pickerAction != 1) notifyActivityNow();
  if (applyConfigRequest) applyConfigNow();
  if (bootProgressRequest >= 0) showBootProgressNow(static_cast<uint8_t>(bootProgressRequest));
  if (bootFinishRequest) finishBootNow();
  if (hasModel) renderNow(model);
  if (artworkRefreshRequest) refreshArtworkNow();
  if (pickerAction == 2) {
    hideStationPickerNow();
  }
  tickNow();
}

#if TFT_BL >= 0
// Run before Arduino setup(), USB startup and mounting LittleFS. Only use
// IDF GPIO here: the Arduino peripheral manager isn't initialized yet.
__attribute__((constructor(101))) static void holdBootBacklightOff() {
  constexpr auto pin = static_cast<gpio_num_t>(TFT_BL);
  gpio_set_level(pin, 0);  // Preload the output latch before enabling it.
  gpio_config_t cfg{};
  cfg.pin_bit_mask = 1ULL << TFT_BL;
  cfg.mode = GPIO_MODE_OUTPUT;
  cfg.pull_down_en = GPIO_PULLDOWN_ENABLE;
  gpio_config(&cfg);
}

static bool backlightPwm = false;
static void writeBacklight(uint8_t level) {
  if (backlightPwm) ledcWrite(TFT_BL, level);
  else digitalWrite(TFT_BL, level ? HIGH : LOW);
}
#endif

bool Display::serviceUpdate() {
  const int32_t value = OtaProgress::current();
  if (value == OtaProgress::Idle) return false;
  if (taskStarted && xTaskGetCurrentTaskHandle() != taskHandle) return true;
  const uint32_t now = millis();
  const bool first = lastUpdateValue == OtaProgress::Idle;
  const bool error = value == OtaProgress::Failed || value == OtaProgress::Recovery;
  if (error && lastUpdateValue == value) {
    if (value == OtaProgress::Failed && now - lastUpdateFrameMs >= 2000U) OtaProgress::dismissError();
    return true;
  }
  if (!first && !error && value != OtaProgress::Complete && now - lastUpdateFrameMs < OtaMotion::FrameMs) return true;
  if (value == OtaProgress::Complete && lastUpdateValue == value) return true;
  if (first) {
    setSpectrumDisplayVisibility(false);
    if (panelSleeping) {
      lcd.wakeup();
      vTaskDelay(pdMS_TO_TICKS(130));
      panelSleeping = false;
    }
  }
  const auto& strings = I18n::current();
  if (error) {
    drawProgressTitle(strings.OTA_FAILED);
    if (value == OtaProgress::Recovery) {
      drawUiText(strings.OTA_RETRY_WEB, SCREEN_W / 2, sy(198), *uiFontForSize(2), cAccent, cBg, middle_center);
    }
  } else {
    const bool fresh = first || lastUpdateValue == OtaProgress::Failed || lastUpdateValue == OtaProgress::Recovery;
    if (fresh) drawProgressTitle(strings.OTA_UPDATING);
    const uint8_t percent = value < 0 ? 0 : static_cast<uint8_t>(value);
    const uint32_t elapsed = fresh ? 0 : now - lastUpdateFrameMs;
    drawBootProgressMeter(percent, now, true, elapsed);
    if (fresh || lastUpdateValue != value) drawUpdatePercent(percent);
    OtaProgress::timing.record(fresh, elapsed);
  }
#if TFT_BL >= 0
  // Visible even from deep standby, without changing the saved brightness.
  if (first) {
    lcd.waitDMA();
    writeBacklight(lastBrightness > 0 ? lastBrightness : 64);
  }
#endif
  // Keep the one-time wake delay and title clear outside the moving sweep.
  lastUpdateFrameMs = first ? millis() : now;
  lastUpdateValue = value;
  return true;
}

// Called only inside a regular storage session, after a recoverable failure.
void Display::restoreAfterUpdate() {
  if (lastUpdateValue == OtaProgress::Idle) return;
  lastUpdateValue = OtaProgress::Idle;
  lastBrightness = -1;
  idleBlanked = idleClockActive = idleGuardBlanked = false;
  applyConfigNow();
  if (bootActive) drawBootScreen(bootProgress);
  else if (hasRenderedModel) renderCurrent();
}

void Display::begin() {
  lcd.init();
#if HAS_TOUCH
  touchReady = TouchPanel::begin();
  touchGuideRequested.store(touchReady.load() && !AppConfig::instance().touchGuideSeen);
#endif
  lcd.setRotation(DISPLAY_ROTATION);
  lcd.setColorDepth(16);
  lcd.invertDisplay(false);

  AppConfig& config = AppConfig::instance();
  lastThemeAccent = config.themeAccent;
  lastLanguage = I18n::current().LANGUAGE_CODE;
  lastThemeCustomColor = config.themeCustomColor;
  lastInvert = config.displayInvert;
  applyPalette(lastInvert, lastThemeAccent);

  bootActive = true;
  bootFinishRequested = false;
  bootProgress = 0;
  bootProgressTarget = 0;
  lastBootFrameMs = 0;
  bootFullSinceMs = 0;
  hasDeferredBootModel = false;
  drawBootScreen(0);
#if TFT_BL >= 0
  lcd.waitDMA();
  // Keep the GPIO low until the complete first frame is in display RAM.
  backlightPwm = ledcAttach(TFT_BL, 5000, 8);
  if (!backlightPwm) pinMode(TFT_BL, OUTPUT);
#endif
  lastActivityMs = millis();
  applyConfigNow();
  startTask();
}

void Display::showBootProgress(uint8_t progress) {
  progress = constrain(progress, 0, 100);
  if (!taskStarted || !pendingMutex) {
    showBootProgressNow(progress);
    return;
  }

  if (xSemaphoreTake(pendingMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
    pendingBootProgress = max<int>(pendingBootProgress, progress);
    xSemaphoreGive(pendingMutex);
  }
}

void Display::finishBoot() {
  if (!taskStarted || !pendingMutex) {
    finishBootNow();
    return;
  }

  if (xSemaphoreTake(pendingMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
    pendingBootProgress = 100;
    pendingBootFinish = true;
    xSemaphoreGive(pendingMutex);
  }
}

void Display::showBootProgressNow(uint8_t progress) {
  if (!bootActive) return;
  bootProgressTarget = max<uint8_t>(bootProgressTarget, constrain(progress, 0, 100));
}

void Display::finishBootNow() {
  if (!bootActive) return;
  bootProgressTarget = 100;
  bootFinishRequested = true;
}

void Display::applyConfig() {
  if (!taskStarted || !pendingMutex) {
    applyConfigNow();
    return;
  }

  pendingConfigApply.store(true);
}

static bool scheduledDaytime(const AppConfig& config) {
  // Avoid a blocking SNTP wait on every LCD frame during initial Wi-Fi setup.
  const time_t now = time(nullptr);
  if (now < 1483228800) return true;
  bool day;
  if (config.solarBrightness) {
    static SolarBrightness::MinuteCache sun;
    day = sun.daylight(now, config.solarLatitudeE2, config.solarLongitudeE2);
  } else {
    tm local{};
    localtime_r(&now, &local);
    const int minute = local.tm_hour * 60 + local.tm_min;
    day = config.dayStartMinute <= config.nightStartMinute ?
        minute >= config.dayStartMinute && minute < config.nightStartMinute :
        minute >= config.dayStartMinute || minute < config.nightStartMinute;
  }
  return day;
}

static uint8_t scheduledBrightness(const AppConfig& config) {
  return scheduledDaytime(config) ? config.dayBrightness : config.nightBrightness;
}

void Display::applyConfigNow() {
  AppConfig& config = AppConfig::instance();

  const bool idle = !lastModel.playing && config.displayIdleEnabled &&
      lastActivityMs > 0 &&
      millis() - lastActivityMs >= static_cast<unsigned long>(config.displayIdleSeconds) * 1000UL;
  const bool canShowIdle = idle && !lastModel.apMode && !touchSettingsOpen() && !stationPickerActive && !footerVolume.active;
  touchStandby = canShowIdle;
  const bool clockRequested = canShowIdle && config.displayClockEnabled;
  const bool offRequested = canShowIdle && !clockRequested && config.displayIdleBlank;
  const bool waking = panelSleeping && !offRequested;
  if (waking) {
    lcd.wakeup();
    // Match the supported controllers' sleep-out settling time. Only the LCD
    // task waits; audio, network and input keep running on their own tasks.
    vTaskDelay(pdMS_TO_TICKS(130));
    panelSleeping = false;
    idleBlanked = false;
    lastBrightness = -1;
    lastClockStamp = -1;
  }

  bool themeChanged = config.themeAccent != lastThemeAccent ||
                      config.themeCustomColor != lastThemeCustomColor;
  const bool languageChanged = lastLanguage != I18n::current().LANGUAGE_CODE;
  if (config.displayInvert != lastInvert || themeChanged || languageChanged) {
    lastLanguage = I18n::current().LANGUAGE_CODE;
    lastInvert = config.displayInvert;
    lastThemeAccent = config.themeAccent;
    lastThemeCustomColor = config.themeCustomColor;
    lcd.invertDisplay(false);
    applyPalette(config.displayInvert, config.themeAccent);
    if (idleClockActive) {
      lastClockStamp = -1;
      renderIdleClock(true);
    } else if (hasRenderedModel) {
      renderCurrent();
    }
  }

  uint8_t targetBrightness = offRequested ? 0 : idle ? config.displayIdleBrightness : config.brightness;
  if (!idle && config.autoBrightness) {
    targetBrightness = scheduledBrightness(config);
  }
#if HAS_TOUCH
  if (touchPage == View::Player && !idle && (playerLight.held || playerLight.saving)) {
    targetBrightness = playerLight.level;
  } else if (touchPage == View::Brightness) {
    // Even a zero level set from the web must leave the editor usable.
    if (brightnessPreview >= 0) targetBrightness = brightnessPreview;
    else if (targetBrightness < TouchControls::brightnessMin) targetBrightness = TouchControls::brightnessMin;
  }
#endif

  if (clockRequested) {
    String style = config.displayClockStyleId == DisplayClockStyle::Analog ? "analog" : "digital";
    if (!idleClockActive || lastClockStyle != style) {
      idleClockActive = true;
      idleBlanked = false;
      lastClockStamp = -1;
      renderIdleClock(true);
    }
  } else if (idleClockActive) {
    idleClockActive = false;
    lastClockStamp = -1;
    if (hasRenderedModel) renderCurrent();
  }

  if (offRequested && !idleBlanked) {
    idleBlanked = true;
    idleGuardBlanked = false;
    lcd.fillScreen(TFT_BLACK);
  }
  if (offRequested && !panelSleeping) {
#if TFT_BL >= 0
    writeBacklight(0);
#endif
    lcd.sleep();
    panelSleeping = true;
    lastBrightness = 0;
  }
  if (waking && !clockRequested && hasRenderedModel) renderCurrent();

  unsigned long now = millis();
  bool guardEligible = idle &&
                       !clockRequested &&
                       !idleBlanked &&
                       !lastModel.apMode &&
                       !touchSettingsOpen() &&
                       !stationPickerActive &&
                       !footerVolume.active;
  if (!guardEligible) {
    idleGuardBlanked = false;
    idleGuardLastMs = now;
    idleGuardRestoreMs = 0;
  } else if (!idleGuardBlanked) {
    if (idleGuardLastMs == 0) idleGuardLastMs = now;
    if (now - idleGuardLastMs >= IDLE_LCD_GUARD_MS) {
      idleGuardBlanked = true;
      idleGuardRestoreMs = now + IDLE_LCD_GUARD_BLACK_MS;
      lcd.fillScreen(TFT_BLACK);
    }
  }

  if (targetBrightness != lastBrightness) {
    lastBrightness = targetBrightness;
#if TFT_BL >= 0
    writeBacklight(targetBrightness);
#endif
  }

  StatusLed::instance().setDisplayBacklight(targetBrightness, idle && !idleBlanked, idleBlanked);
}

bool Display::isVolumeFeedbackActive() const {
  return volumeFeedbackVisible.load();
}

void Display::render(const DisplayModel& m) {
  if (!taskStarted || !pendingMutex) {
    renderNow(m);
    return;
  }

  if (xSemaphoreTake(pendingMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
    pendingModel = m;
    hasPendingModel = true;
    xSemaphoreGive(pendingMutex);
  }
}

void Display::renderNow(const DisplayModel& m) {
  if (bootActive) {
    deferredBootModel = m;
    hasDeferredBootModel = true;
    return;
  }

  auto finishRender = [](bool) {};

  uint8_t currentFooterMode = footerRenderKey();
  bool footerModeChanged = currentFooterMode != lastFooterMode;
  if (m.equals(lastModel) && !footerModeChanged && !idleGuardBlanked) return;
  if (footerModeChanged) {
    clearVuBars();
    resetVuAutoScale();
  }

  DisplayModel previous = lastModel;
  bool hadRenderedModel = hasRenderedModel;
  bool volumeChanged = m.volume != previous.volume;
  bool playbackChanged = displayModelsDifferForPlaybackInteraction(previous, m);
  const bool dismissSettings = touchSettingsOpen() && (playbackChanged || volumeChanged);
  if (dismissSettings) closeTouchSettings();
  const bool dismissLevel = playbackChanged && levelFeedbackActive();
  if (dismissLevel) {
    clearPlayerFeedback();
#if HAS_TOUCH
    if (gesture.down) gesture.consumed = true;
#endif
  }

  if (hasRenderedModel && !m.apMode && !stationPickerActive && volumeChanged && !playbackChanged) {
    showVolumeFeedback(millis(), previous.volume, m.volumeFromTouch || playerVolumeDragging());
    notifyActivityNow();
  }
  lastModel = m;
  hasRenderedModel = true;

  if (dismissSettings || dismissLevel) {
    renderCurrent();
    finishRender(true);
    return;
  }

  if (stationPickerActive && hadRenderedModel && !m.apMode && previous.apMode == m.apMode) {
    finishRender(false);
    return;
  }

  if ((idleBlanked || idleClockActive || idleGuardBlanked) && m.playing) {
    idleBlanked = false;
    idleClockActive = false;
    idleGuardBlanked = false;
    idleGuardLastMs = millis();
    idleGuardRestoreMs = 0;
    lastClockStamp = -1;
    lastBrightness = -1;
    applyConfigNow();
    renderCurrent();
    finishRender(true);
    return;
  }

  if (idleGuardBlanked) {
    finishRender(false);
    return;
  }

  if (!hadRenderedModel ||
      (playerSlide.running && (previous.stationId != m.stationId || previous.playing != m.playing)) ||
      m.apMode ||
      previous.apMode != m.apMode) {
    renderCurrent();
    finishRender(true);
    return;
  }

  renderPartial(previous, footerModeChanged);
  finishRender(false);
}

void Display::renderCurrent() {
  const uint8_t drawnFooter = footerRenderKey();
  playerLayout.snap(growthForFooter(drawnFooter));
  playerSlide.running = false;
  if (idleBlanked || idleClockActive || idleGuardBlanked) return;

  const DisplayModel& m = lastModel;

  if (m.apMode) {
    drawApMode(m);
    return;
  }

  if (stationPickerActive) {
    drawStationPicker(true);
    publishStationPickerPresentation();
    return;
  }

#if HAS_TOUCH
  if (touchSettingsOpen()) {
    drawTouchSettings();
    return;
  }
#endif
  drawPlayerSurface();
  drawArtIfNeeded(m, true);
  deferredArtworkRefresh = false;

  drawInfoRegion(m);
  drawFooterRegion(m);
  lastFooterMode = drawnFooter;
}

void Display::renderPartial(const DisplayModel& previous, bool footerModeChanged) {
  if (idleBlanked || idleClockActive || touchSettingsOpen()) return;

  const DisplayModel& m = lastModel;

  // Volume changes arrive throughout a drag. Avoid looking up two thumbnails
  // and touching LittleFS when neither the station nor the image has changed.
  bool logoMissing = previous.station != m.station &&
                     (!m.logoPath.length() ||
                      (m.logoPath.startsWith("/") && !ArtworkCache::instance().artworkExists(m.logoPath)));
  bool artChanged = logoMissing || previous.logoPath != m.logoPath;
  if (artChanged && previous.station == m.station &&
      !previous.hasStreamImage && !m.hasStreamImage &&
      !previous.albumArtworkMode && !m.albumArtworkMode) {
    String currentArtKey = artRenderKeyFor(m);
    if (readyArtKey(currentArtKey) && readyArtKey(artRenderKeyFor(previous))) {
      lastRenderedArtKey = currentArtKey;
      artChanged = false;
    }
  }
  bool infoChanged = previous.station != m.station ||
                     previous.artist != m.artist ||
                     previous.title != m.title ||
                     previous.playing != m.playing ||
                     previous.networkConnected != m.networkConnected ||
                     previous.streamConnectionState != m.streamConnectionState ||
                     previous.streamConnectFailures != m.streamConnectFailures;
  bool volumeChanged = previous.volume != m.volume;
  DisplayFooterMode currentFooterMode = footerMode();
  bool footerChanged = footerModeChanged ||
                       ((audioFooterMode() || currentFooterMode == DisplayFooterMode::Controls) && previous.playing != m.playing) ||
                       (currentFooterMode == DisplayFooterMode::Station && previous.station != m.station) ||
                       (currentFooterMode == DisplayFooterMode::Volume && volumeChanged);

  if (artChanged || (deferredArtworkRefresh && !playerSlide.running)) {
    drawArtIfNeeded(m);
  }

  if (infoChanged) {
    if (playerSlide.running) {
      playerSlide.invalidateCaptions();
      playerSlide.captureText(m, playerLayout.target);
    } else drawInfoRegion(m);
  }

  if (footerModeChanged || playerLayout.active()) {
    renderFooterConfigFrame();
  } else if (footerChanged) {
    // The pinned volume view receives the same level updates as the overlay.
    // Let the overlay update just its dirty strips until it gives the footer back.
    if (footerVolume.active && currentFooterMode == DisplayFooterMode::Volume) return;
    const uint8_t drawnFooter = footerRenderKey();
    drawFooterRegion(m);
    lastFooterMode = drawnFooter;
  }

}

void Display::tick() {
  if (!taskStarted && !serviceUpdate()) {
    restoreAfterUpdate();
    tickNow();
  }
}

void Display::renderStationPickerMarqueeFrame() {
  if (!stationPickerActive || !hasRenderedModel || idleBlanked || idleClockActive ||
      lastModel.apMode || pickerSelectionPending()) return;

  auto& manager = StationManager::instance();
  const bool changed = manager.revision() != pickerRenderedRevision;
  if (changed || stationPickerRenderedSelectedId != stationPickerSelectedId ||
      pickerPlayingId != (lastModel.playing ? lastModel.stationId : -1)) {
    drawStationPicker(changed);
    publishStationPickerPresentation();
    return;
  }
  const unsigned long now = millis();
  if (!StationPickerPolicy::elapsedAtLeast(now, pickerLastInputMs.load(), StationPickerPolicy::INPUT_SETTLE_MS)) return;

  const int readyRow = advancePickerLogo();
  if (readyRow >= 0 && readyRow < PICKER_VISIBLE_ROWS) {
    const auto& label = pickerLabels[readyRow];
    Station visible;
    if (label.index >= 0 && manager.stationAtIndex(label.index, visible)) {
      PickerBand band(pickerLayout.top(readyRow));
      drawPickerLogoTile(band, readyRow, visible, true);
    }
  }
  // Focus first, then the two neighbours. Only prefetch distinct offscreen
  // stations and keep an in-flight conversion bound to its station ID.
  static unsigned long lastLogoCheck = 0;
  if (pickerLogoJob.row < 0 && (pickerLogoCursor == 0 || now - lastLogoCheck >= 160)) {
    lastLogoCheck = now;
    constexpr int order[] = {StationPickerPolicy::FOCUS, 0, 2};
    const int slot = pickerLogoCursor++ % (PICKER_VISIBLE_ROWS + 2);
    Station station;
    if (slot < PICKER_VISIBLE_ROWS) {
      const int row = order[slot];
      const int index = pickerLabels[row].index;
      if (index >= 0 && manager.stationAtIndex(index, station)) beginPickerLogo(row, station, now);
    } else if (pickerStationCount > slot) {
      const int delta = slot == PICKER_VISIBLE_ROWS ? 2 : -2;
      const int index = (pickerFocusIndex + delta + pickerStationCount) % pickerStationCount;
      if (manager.stationAtIndex(index, station)) beginPickerLogo(reservePickerLogo(station), station, now);
    }
  }
  // Update at most one text rectangle per tick, keeping touch and audio
  // responsive even if every visible name overflows. No station/IO reads.
  static unsigned nextLabel = 0;
  for (int i = 0; i < PICKER_VISIBLE_ROWS; ++i) {
    const int row = nextLabel++ % PICKER_VISIBLE_ROWS;
    auto& label = pickerLabels[row];
    if (label.overflow <= 0 || !label.text.length()) continue;
    const int offset = StationPickerPolicy::textOffset(millis() - label.started, label.overflow, COMPACT_LCD);
    if (offset == label.offset) continue;
    PickerBand band(pickerLayout.top(row));
    drawPickerName(band, row, label.text, offset, true);
    label.offset = offset;
    break;
  }
}

#if HAS_TOUCH
static TouchControls::Point secondPoint(const TouchPanel::Sample& s) {
  return {s.second.x * 480 / SCREEN_W, s.second.y * 320 / SCREEN_H, s.second.id};
}

static void openTouchEq() {
  GraphicEq::Controls live;
  if (!PlayerState::instance().tryReadEq(live)) return;
  eqEdit = {};
  eqEdit.curve = live;
  touchPage = View::Equalizer;
  settingsSaveError = false;
  AppConfig::instance().readEqPresets(eqPresets);
  drawTouchSettings();
}

static void prepareEqTarget(TouchControls::Target& hit, int x, int y, uint32_t now) {
  static uint32_t lastCheck = 0;
  if (!gesture.down && now - lastCheck >= 100) {
    lastCheck = now;
    GraphicEq::Controls live;
    if (PlayerState::instance().tryReadEq(live) && eqEdit.sync(live, now)) {
      if (!eqEdit.ten()) touchPage = View::Equalizer;
      hit.view = touchPage;
      drawTouchSettings();
    }
  }
  if (hit.view == View::Equalizer) {
    hit.action = Eq::target(x, y, eqEdit.ten());
    if (hit.action == Action::EqDrag || hit.action == Action::EqSelect) hit.item = Eq::bandAt(x, eqEdit.ten());
  } else if (hit.action == Action::EqPreset) {
    hit.item = eqEdit.page * Eq::perPage + Eq::presetAt(x, y);
    if (hit.item >= eqPresetCount()) hit.action = Action::None;
  }
}

static void handleTouchEq(TouchControls::Command command, uint32_t now) {
  const int previous = eqEdit.selected, db = eqEdit.value();
  Eq::Send send = Eq::Send::None;
  switch (command.action) {
    case Action::EqClassic:
    case Action::EqGraphic:
      if (eqEdit.ten() == (command.action == Action::EqGraphic)) return;
      eqEdit.curve.graphic.enabled = !eqEdit.ten();
      eqEdit.selected = 0;
      sendTouchEq(Eq::Send::Commit);
      return drawTouchSettings();
    case Action::EqPresets:
      touchPage = View::EqPresets;
      eqEdit.page = std::max(0, activeEqPreset()) / Eq::perPage;
      return drawTouchSettings();
    case Action::EqPrevious:
    case Action::EqNext: {
      int page = eqEdit.page + (command.action == Action::EqNext ? 1 : -1);
      if (page < 0 || page * Eq::perPage >= eqPresetCount()) return;
      eqEdit.page = page;
      return drawTouchSettings();
    }
    case Action::EqPreset:
      if (!eqPresetBands(command.value, eqEdit.curve.graphic.gains)) return;
      touchPage = View::Equalizer;
      sendTouchEq(Eq::Send::Commit);
      return drawTouchSettings();
    case Action::EqReset:
      eqEdit.curve.classic = {};
      sendTouchEq(Eq::Send::Commit);
      return drawTouchSettings();
    case Action::EqLess:
    case Action::EqMore:
      send = eqEdit.step(command.action == Action::EqMore ? 1 : -1);
      break;
    case Action::EqSelect:
      eqEdit.selected = command.value;
      break;
    case Action::EqDrag:
    case Action::EqCommit:
      send = eqEdit.drag(gesture.start.item, command.value, command.action == Action::EqCommit, now);
      break;
    default:
      if (!eqEdit.dragging || (gesture.down && !gesture.consumed)) return;
      send = eqEdit.cancel();
      break;
  }
  sendTouchEq(send);
  if (previous != eqEdit.selected) {
    drawEqBand(previous);
    drawEqBand(eqEdit.selected);
  } else if (db != eqEdit.value()) drawEqBand(previous, true);
  if (previous != eqEdit.selected || db != eqEdit.value() || settingsSaveError) drawEqValue();
  if (eqEdit.ten() && send != Eq::Send::None && send != Eq::Send::Preview) drawEqPresetButton();
}

static void stopPlayerBrightness(const DisplayModel& m) {
  if (!playerLight.motion.active) return;
  playerLight = {};
  paintedLightMix = -1;
  drawInfoRegion(m);
}

static void stopPlayerVolume(const DisplayModel& m) {
  if (!footerVolume.active) return;
  clearPlayerFeedback();
  drawInfoRegion(m);
  if (footerMode() == DisplayFooterMode::Off)
    drawPlayerSurfaceRegion(FOOTER_REGION_X, FOOTER_REGION_Y, FOOTER_REGION_W, FOOTER_REGION_H);
  drawFooterRegion(m);
}

static void handlePlayerBrightness(const DisplayModel& m, const TouchControls::Command& command,
                                   TouchSettings::Save saved, uint32_t now) {
  using TouchSettings::Field;
  const auto& config = AppConfig::instance();
  if (playerLight.saving && saved != TouchSettings::Save::Pending) {
    playerLight.saving = false;
    if (saved == TouchSettings::Save::Failed) stopPlayerBrightness(m);
  }
  if (playerLight.held && (gesture.consumed || config.revision() != playerLight.revision)) {
    gesture.consumed = gesture.down;
    stopPlayerBrightness(m);
    return;
  }
  if (command.action == Action::PreviewBrightness) {
    if (!playerLight.held) {
      if (saved == TouchSettings::Save::Pending) { gesture.consumed = true; return; }
      stopPlayerVolume(m);
      playerLight.revision = config.revision();
      playerLight.held = true;
      playerLight.field = !config.autoBrightness ? Field::Brightness :
                          scheduledDaytime(config) ? Field::DayBrightness : Field::NightBrightness;
      playerLight.initial = playerLight.field == Field::Brightness ? config.brightness :
                            playerLight.field == Field::DayBrightness ? config.dayBrightness : config.nightBrightness;
    }
    playerLight.level = TouchControls::dragBrightness(playerLight.initial, command.value);
    playerLight.motion.touch(now);
  } else if (command.action == Action::CommitBrightness && playerLight.held) {
    playerLight.held = false;
    playerLight.motion.touch(now);
    if (TouchSettings::submit(playerLight.field, playerLight.level)) {
      submittedPage = View::Player;
      playerLight.saving = true;
    } else stopPlayerBrightness(m);
  } else if (playerLight.held && !gesture.down) stopPlayerBrightness(m);
}
#endif

void Display::pollTouch() {
#if HAS_TOUCH
  if (!touchReady) {
    if (!TouchPanel::retry()) return;
    touchReady = true;
    if (!AppConfig::instance().touchGuideSeen) touchGuideRequested.store(true);
  }
  const uint32_t now = millis();
  static uint32_t lastPoll = 0;
  if (now - lastPoll < (playerVolumeDragging() ? 12 : gesture.down ? 8 : 16)) return;
  lastPoll = now;

  auto& config = AppConfig::instance();
  const auto saved = TouchSettings::takeResult();
  const auto savedFooter = config.lcdFooterMode();
  const uint8_t baseKey = footerKeyFor(savedFooter);
  if (temporaryToolbar && toolbarBaseKey != baseKey) temporaryToolbar = false;
  if (saved == TouchSettings::Save::Saved && submittedPage == View::FooterChoices && touchPage == submittedPage) {
    closeTouchSettings();
    // Return at the size visible when settings opened, then let the existing
    // player animation grow the artwork if the new choice is Off.
    temporaryToolbar = savedFooter == DisplayFooterMode::Off;
    renderCurrent();
    temporaryToolbar = false;
  } else if (saved == TouchSettings::Save::Saved && touchPage == View::Brightness &&
             brightnessPreview >= 0 && !settingsSaveError) {
    // The released value is already painted. Restore the scheduled backlight
    // without blanking and redrawing the entire editor on each adjustment.
    brightnessPreview = -1;
    settingsRevision = config.revision();
  } else if (touchSettingsOpen() && (saved == TouchSettings::Save::Failed ||
             saved == TouchSettings::Save::Saved || settingsRevision != config.revision())) {
    brightnessPreview = -1;
    settingsSaveError = saved == TouchSettings::Save::Failed;
    if (touchPage == View::Equalizer || touchPage == View::EqPresets) {
      cancelTouchEq();
      config.readEqPresets(eqPresets);
      eqEdit.page = 0;
    }
    drawTouchSettings();
  }

  TouchControls::Target target;
  if (!hasRenderedModel || lastModel.apMode) target.view = View::Disabled;
  else if (touchStandby || idleBlanked || idleClockActive || idleGuardBlanked || panelSleeping) target.view = View::Standby;
  else if (stationPickerActive) target.view = View::Stations;
  else if (touchSettingsOpen()) target.view = touchPage;
  else if (footerVolume.active) target.view = playerVolumeDragging() ? gesture.start.view : View::InlineVolume;
  else if (playerLayout.active() && playerLayout.target == ART_GROWTH && footerMode() == DisplayFooterMode::Off)
    target.view = View::Player;
  else if (playerLayout.active() || lastFooterMode != footerRenderKey()) target.view = View::Disabled;
  else {
    if (!gesture.down && touchGuideRequested.exchange(false) && !touchGuideVisible) {
      touchGuidePage = 0;
      touchGuideVisible = true;
      target.view = View::Disabled; // Wait for the guide and the artwork transition to be painted.
    } else if (touchGuideVisible) target.view = View::Player;
    else target.view = footerMode() == DisplayFooterMode::Controls ? View::Toolbar : View::Player;
  }

  const auto sample = TouchPanel::read();
  if (target.view == View::Stations && (gesture.down || sample.contact == TouchPanel::Contact::Single ||
                                        sample.contact == TouchPanel::Contact::Pair)) {
    pickerLastInputMs.store(now);
  }
  const int x = sample.x * 480 / SCREEN_W;
  const int y = sample.y * 320 / SCREEN_H;
  target.action = TouchControls::target(target.view, x, y, footerGroup, config.autoBrightness);
  if (touchGuideVisible && target.view == View::Player)
    target.action = TouchControls::guideTarget(x, y);
  if (target.view == View::Player && playerLayout.active()) target.action = Action::None;
  const bool onPlayer = target.view == View::Player || target.view == View::Toolbar || target.view == View::InlineVolume;
  // Suppress taps on invisible controls during the artwork zoom and crossfade.
  if (target.view == View::InlineVolume && paintedVolumeMix < 128) target.action = Action::None;
  if (target.view == View::Toolbar && target.action == Action::Dismiss && !temporaryToolbar) target.action = Action::None;
  if (touchSettingsOpen()) {
    target.revision = config.revision();
    if (target.action == Action::Equalizer && settingsSaveError) target.action = Action::None;
    if (target.view == View::Equalizer || target.view == View::EqPresets) prepareEqTarget(target, x, y, now);
    if (target.action == Action::FooterGroup) target.item = TouchControls::footerGroupAt(x, y);
    if (target.action == Action::SelectChoice) target.item = TouchControls::choiceAt(touchPage, x, y, footerGroup);
    if (target.action == Action::BrightnessMode) target.item = TouchControls::brightnessModeAt(x, y);
    if (target.action == Action::BrightnessDrag) target.item = TouchControls::brightnessRowAt(x, y, config.autoBrightness);
    if (target.action == Action::ToggleInvert) target.item = !config.displayInvert;
    if (target.action == Action::ToggleLed) {
      if (TouchSettings::ledAvailable()) target.item = !config.frontLedEnabled;
      else target.action = Action::None;
    }
  }
  auto& stations = StationManager::instance();
  if (target.view == View::Stations && (gesture.down || sample.contact == TouchPanel::Contact::Single)) {
    target.request = pickerActiveSerial;
    target.revision = pickerRenderedRevision;
    const bool touchingBack = x < 72 && sample.y < pickerLayout.top(0);
    const int row = pickerLayout.rowAt(sample.y);
    const bool backGesture = gesture.down ? gesture.start.action == Action::Back : touchingBack;
    if (pickerSelectionPending() || (!backGesture && target.revision != stations.revision())) {
      target.view = View::Disabled;
    } else if (touchingBack) {
      target.action = Action::Back;
    } else if (row >= 0) {
      target.action = Action::StationRow;
      if (x >= 12 && x < 468) target.item = pickerLabels[row].stationId;
    }
  }

  if (onPlayer) target.revision = baseKey;
  if (onPlayer && gesture.pair.active) target.view = gesture.start.view;
  const auto second = secondPoint(sample);
  const bool guideButton = touchGuideVisible && !gesture.pair.active &&
      (TouchControls::inGuide(target.action) || (sample.contact == TouchPanel::Contact::Pair &&
       TouchControls::inGuide(TouchControls::guideTarget(second.x, second.y))));
  auto command = gesture.poll(sample.contact, target, sample.id, x, y, now,
                              !guideButton && !playerLayout.active(), config.touchDoubleTapMs, second);
  if (gesture.pairResult) TouchPanel::recordPair(gesture.pairResult, command.action);
  else if (command.action == Action::CycleFooter || (gesture.stationSwipe &&
           (command.action == Action::Next || command.action == Action::Previous)))
    TouchPanel::recordSwipe(command.action);
  if (touchPage == View::Brightness && saved != TouchSettings::Save::Pending) previewTouchBrightness(config, command);
  if (touchPage == View::Equalizer || touchPage == View::EqPresets) {
    handleTouchEq(command, now);
    if (command.action != Action::Back) command.action = Action::None;
  }
  if (onPlayer) {
    handlePlayerBrightness(lastModel, command, saved, now);
    if (footerVolume.active && gesture.down && !gesture.consumed) footerVolume.touch(now);
  } else {
    if (target.view == View::Disabled && hasRenderedModel && !lastModel.apMode && !playerLayout.active())
      stopPlayerBrightness(lastModel);
    clearPlayerFeedback();
  }
  if (gesture.down && !gesture.consumed && target.view != View::Disabled) {
    lastActivityMs = touchActivityMs = now;
  }
  // The user can spend as long as needed on stations or volume, then return
  // to the toolbar that opened the page with a fresh inactivity interval.
  if (stationPickerActive || footerVolume.active) touchActivityMs = now;
  if (command.action == Action::CommitBrightness || command.action == Action::CycleFooter)
    finishTouchGuide();
  switch (command.action) {
    case Action::None: break;
    case Action::PreviewBrightness:
    case Action::CommitBrightness: break; // Handled on the display task above.
    case Action::CycleFooter:
      if (TouchSettings::submit(TouchSettings::Field::Footer,
                                TouchControls::cycleFooter(TouchSettings::selectedFooter(), command.value))) {
        submittedPage = View::Player;
        stopPlayerBrightness(lastModel);
        stopPlayerVolume(lastModel);
        temporaryToolbar = false;
      }
      break;
    case Action::Wake: notifyActivityNow(); break;
    case Action::GuidePrevious:
    case Action::GuideNext:
      if (touchGuideVisible) touchGuidePage = TouchControls::turnGuide(touchGuidePage, command.action);
      break;
    case Action::DismissGuide: finishTouchGuide(); break;
    case Action::Reveal:
    case Action::Dismiss:
      if (footerVolume.active) {
        footerVolume.touchedAt = now - footerVolume.holdMs;
        break;
      }
      stopPlayerBrightness(lastModel);
      finishTouchGuide();
      temporaryToolbar = command.action == Action::Reveal;
      toolbarBaseKey = baseKey;
      touchActivityMs = now;
      break;
    case Action::Equalizer:
      openTouchEq();
      break;
    case Action::Settings:
    case Action::FooterChoices:
    case Action::Brightness:
    case Action::ThemeChoices:
      clearPlayerFeedback();
      touchPage = command.action == Action::Settings ? View::Settings :
                  command.action == Action::Brightness ? View::Brightness :
                  command.action == Action::FooterChoices ? View::FooterChoices : View::ThemeChoices;
      if (touchPage == View::FooterChoices) footerGroup = TouchControls::footerGroupFor(TouchSettings::selectedFooter());
      settingsSaveError = false;
      drawTouchSettings();
      break;
    case Action::FooterGroup:
      if (footerGroup != command.value) {
        footerGroup = command.value;
        if (settingsSaveError) {
          settingsSaveError = false;
          drawTouchSettings();
        } else drawFooterChoices();
      }
      break;
    case Action::BrightnessMode:
      if (TouchSettings::submit(TouchSettings::Field::AutoBrightness, command.value)) submittedPage = touchPage;
      break;
    case Action::BrightnessDrag: break; // Submitted once by previewTouchBrightness on release.
    case Action::ToggleInvert:
      if (TouchSettings::submit(TouchSettings::Field::Invert, command.value)) submittedPage = touchPage;
      break;
    case Action::SelectChoice:
      if (TouchSettings::submit(touchPage == View::FooterChoices ? TouchSettings::Field::Footer : TouchSettings::Field::Theme, command.value))
        submittedPage = touchPage;
      break;
    case Action::ToggleLed:
      if (TouchSettings::submit(TouchSettings::Field::Led, command.value)) submittedPage = touchPage;
      break;
    case Action::Volume:
      finishTouchGuide();
      temporaryToolbar = false;
      showVolumeFeedback(now, lastModel.volume, true, true);
      break;
    case Action::Back:
      if (target.view == View::Stations) InputController::instance().postTouch(command);
      else if (target.view == View::EqPresets) {
        touchPage = View::Equalizer;
        drawTouchSettings();
      } else if (target.view == View::Equalizer) {
        eqPresets.clear();
        touchPage = View::Settings;
        settingsSaveError = false;
        drawTouchSettings();
      } else if (target.view == View::ThemeChoices || target.view == View::FooterChoices || target.view == View::Brightness) {
        touchPage = View::Settings;
        brightnessPreview = -1;
        settingsSaveError = false;
        drawTouchSettings();
      } else {
        closeTouchSettings();
        renderCurrent();
      }
      break;
    default:
      if (InputController::instance().postTouch(command)) {
        if (command.action == Action::Next || command.action == Action::Previous || command.action == Action::TogglePlay)
          finishTouchGuide();
        if (command.action == Action::VolumeDrag || command.action == Action::PlayerVolume)
          gesture.sentSteps += command.value;
        if (command.action == Action::PlayerVolume || command.action == Action::PlayerMute ||
            command.action == Action::VolumeDrag || TouchControls::volumeButtonAction(command.action)) {
          finishTouchGuide();
          showVolumeFeedback(now, lastModel.volume, true);
        }
      }
      break;
  }
  const uint32_t inactiveMs = millis() - touchActivityMs;
  if (touchSettingsOpen() && inactiveMs >= 30000 && saved != TouchSettings::Save::Pending) {
    closeTouchSettings();
    renderCurrent();
  } else if (temporaryToolbar && !touchSettingsOpen() && inactiveMs >= TOUCH_TIMEOUT_MS) {
    temporaryToolbar = false;
  }
#endif
}

void Display::tickNow() {
  if (bootActive) {
    setSpectrumDisplayVisibility(false);
    unsigned long now = millis();
    if (!lastBootFrameMs || now - lastBootFrameMs >= BOOT_METER_RENDER_MS) {
      if (bootProgress < bootProgressTarget) {
        uint8_t remaining = bootProgressTarget - bootProgress;
        uint8_t step = max<uint8_t>(1, static_cast<uint8_t>((remaining + 5) / 6));
        bootProgress = min<uint8_t>(bootProgressTarget, bootProgress + step);
      }
      drawBootProgressMeter(bootProgress, now);
      lastBootFrameMs = now;

      if (bootFinishRequested && bootProgress >= 100) {
        if (!bootFullSinceMs) {
          bootFullSinceMs = now;
        } else if (now - bootFullSinceMs >= 220) {
          bootActive = false;
          bootFinishRequested = false;
          bootFullSinceMs = 0;
          if (hasDeferredBootModel) {
            DisplayModel model = deferredBootModel;
            hasDeferredBootModel = false;
            renderNow(model);
          }
          return;
        }
      }
    }
    applyConfigNow();
    return;
  }

  pollTouch();
  if (touchSettingsOpen()) {
    setSpectrumDisplayVisibility(false);
    applyConfigNow();
    return;
  }
  if (idleGuardBlanked) {
    setSpectrumDisplayVisibility(false);
    unsigned long now = millis();
    if (now < idleGuardRestoreMs) return;
    idleGuardBlanked = false;
    idleGuardLastMs = now;
    idleGuardRestoreMs = 0;
    lastClockStamp = -1;
    if (idleClockActive) {
      renderIdleClock(true);
    } else if (hasRenderedModel && !idleBlanked && !lastModel.apMode) {
      renderCurrent();
    }
  }

  if (idleClockActive) {
    renderIdleClock(false);
  }

  renderFooterConfigFrame();
  renderAudioMeterFrame(false);
  renderTextFooterFrame();
  renderStationPickerMarqueeFrame();

  if (hasRenderedModel && !idleBlanked && !idleClockActive && !lastModel.apMode && !stationPickerActive) {
    renderInlineVolume(lastModel);
#if HAS_TOUCH
    renderPlayerBrightness(lastModel);
#endif
  }
  applyConfigNow();
}

void Display::renderFooterConfigFrame() {
  const uint8_t desiredFooter = footerRenderKey();
  if (!hasRenderedModel || bootActive ||
      idleBlanked || idleClockActive || idleGuardBlanked || lastModel.apMode ||
      stationPickerActive) {
    if (playerSlide.running) {
      playerSlide.running = false;
      playerLayout.snap(playerLayout.position);
    }
    if (playerSlide.storage && (idleBlanked || idleClockActive || lastModel.apMode)) playerSlide.discard();
    return;
  }
  if (renderPlayerLayout(desiredFooter)) return;
  if (desiredFooter == lastFooterMode) {
    playerSlide.warm(lastModel);
    return;
  }
  clearVuBars();
  resetVuAutoScale();
  drawFooterRegion(lastModel);
  lastFooterMode = desiredFooter; // Acknowledge only the footer actually painted.
}

bool Display::renderPlayerLayout(uint8_t footerKey) {
  const int target = growthForFooter(footerKey);
  if (target != playerLayout.target) {
    const uint32_t requestMs = millis();
    setSpectrumDisplayVisibility(false);
    if (target == playerLayout.position || !playerSlide.prepare(lastModel, target)) {
      // Reversed before the first frame, or insufficient temporary PSRAM.
      // The direct renderer works at either size with a single scratch row.
      renderCurrent();
      return true;
    }
    if (playerLayout.position == 0) {
      playerSlide.clearFooter();
    }
    clearVuBars();
    resetVuAutoScale();
    playerLayout.start(target, millis());
    playerSlide.beginTiming(requestMs);
  }
  if (!playerLayout.active()) return false;
  const int previous = playerLayout.position;
  if (playerLayout.advance(millis())) {
    playerSlide.paint(previous);
    if (!playerLayout.active()) {
      playerSlide.running = false;
      drawFooterRegion(lastModel);
      lastFooterMode = footerKey;
      if (deferredArtworkRefresh) drawArtIfNeeded(lastModel);
    }
  }
  return true;
}

void Display::renderTextFooterFrame() {
  if (levelFeedbackActive()) return;
  if (!hasRenderedModel || bootActive || playerLayout.active() ||
      playerSlide.running || idleBlanked || idleClockActive || idleGuardBlanked ||
      lastModel.apMode || stationPickerActive) return;
  tickPlayerCaption(millis());
  if (playerLayout.position != 0) return;
  const auto mode = footerMode();
  if (mode == DisplayFooterMode::DateTime) drawDateTimeFooter();
  else if (mode == DisplayFooterMode::Station) StationFooter::tick(millis());
}

void Display::renderAudioMeterFrame(bool force) {
  const bool visible = hasRenderedModel &&
      !playerLayout.active() && playerLayout.position == 0 &&
      !idleBlanked && !idleClockActive && !lastModel.apMode &&
      !stationPickerActive && audioFooterMode();
  // Visibility is not playback. On stop the worker is disabled by AudioPlayer,
  // while the LCD retains its envelope and decays towards silence below.
  const bool spectrum = footerMode() == DisplayFooterMode::Spectrum;
  setSpectrumDisplayVisibility(visible && spectrum);
  if (!visible || spectrum || !lastModel.playing) nextVuFrameMs = 0;
  if (!visible) {
    return;
  }

  unsigned long now = millis();
  const uint32_t interval = spectrum ? SPECTRUM_RENDER_MS : VuDynamics::FrameMs;
  if (!force && now - lastMeterRenderMs < interval) return;
  lastMeterRenderMs = now;
  if (!spectrum && lastModel.playing) nextVuFrameMs = now + interval;

  if (!lastModel.playing && !spectrum) {
    // Visibility changes already zero the input bars. The LCD can still hold
    // the last frame, so also consult the rendered state before skipping it.
    if (vuRendered || vuBarsHaveSignal() || force) {
      clearVuBars();
      drawVuMeter(lastModel, force);
    }
    return;
  }

  AudioSpectrumSnapshot measurement;
  const uint32_t renderStartedUs = spectrum ? micros() : 0;
  bool active = spectrum
                  ? updateSpectrumBars(lastModel.playing, measurement) : updateVuBars(lastModel.playing);
  // After the final sub-pixel decay, erase the axis/last rendered frame once.
  const bool releaseFinished = spectrum && !lastModel.playing && !vuBarsHaveSignal() && vuRendered;
  if (!force && !active && !releaseFinished) return;
  drawVuMeter(lastModel, force);
  if (spectrum) AudioSpectrum::instance().noteDisplayFrame(measurement, renderStartedUs, micros());
}

uint32_t Display::showStationPicker(int selectedStationId) {
  if (!taskStarted || !pendingMutex) {
    const uint32_t request = nextPickerRequest();
    showStationPickerNow(selectedStationId, request);
    return request;
  }

  if (xSemaphoreTake(pendingMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
    const uint32_t request = nextPickerRequest();
    pendingActivity = true;
    pendingPickerAction = 1;
    pendingPickerStationId = selectedStationId;
    pendingPickerRequest = request;
    xSemaphoreGive(pendingMutex);
    return request;
  }
  return 0;
}

bool Display::stationPickerPresented(uint32_t request, uint32_t& presentedMs) const {
  if (!request || pickerRequestSerial.load(std::memory_order_acquire) != request ||
      pickerPresentedSerial.load(std::memory_order_acquire) != request) return false;
  presentedMs = pickerPresentedAt.load(std::memory_order_relaxed);
  return pickerPresentedSerial.load(std::memory_order_acquire) == request;
}

bool Display::stationPickerIdle(uint32_t request) const {
  uint32_t presented = 0;
  if (!stationPickerPresented(request, presented)) return false;
  const uint32_t lastInput = pickerLastInputMs.load();
  return StationPickerPolicy::idle(millis(), presented, lastInput);
}

void Display::publishStationPickerPresentation() {
  if (!hasRenderedModel || !stationPickerActive || !pickerRenderedRevision ||
      stationPickerRenderedSelectedId != stationPickerSelectedId || pickerSelectionPending()) return;
  if (pickerPresentedSerial.load(std::memory_order_acquire) == pickerActiveSerial) return;
  pickerPresentedAt.store(millis(), std::memory_order_relaxed);
  pickerPresentedSerial.store(pickerActiveSerial, std::memory_order_release);
}

void Display::showStationPickerNow(int selectedStationId, uint32_t request) {
  if (pickerRequestSerial.load(std::memory_order_acquire) != request) return;
  closeTouchSettings();
  clearPlayerFeedback();
  bool wasActive = stationPickerActive;
  pickerActiveSerial = request;
  pickerLastInputMs = millis();
  stationPickerActive = true;
  stationPickerSelectedId = selectedStationId;
  notifyActivityNow();
  if (pickerPresentedSerial.load(std::memory_order_acquire) == request) return;

  if (!hasRenderedModel || idleBlanked || idleClockActive || lastModel.apMode) {
    stationPickerRenderedSelectedId = -1;
    renderCurrent();
    return;
  }

  drawStationPicker(!wasActive);
  publishStationPickerPresentation();
}

void Display::hideStationPicker() {
  nextPickerRequest();
  if (!taskStarted || !pendingMutex) {
    hideStationPickerNow();
    return;
  }

  // Closing releases input ownership, so retain the request across contention
  // with the display task's short model copy.
  if (xSemaphoreTake(pendingMutex, portMAX_DELAY) == pdTRUE) {
    pendingActivity = true;
    pendingPickerAction = 2;
    pendingPickerStationId = -1;
    xSemaphoreGive(pendingMutex);
  }
}

void Display::hideStationPickerNow() {
  notifyActivityNow();
  if (!stationPickerActive) return;
  stationPickerActive = false;
  cancelPickerLogoJob();
  stationPickerRenderedSelectedId = -1;
  for (auto& label : pickerLabels) label = PickerLabel{};

  renderCurrent();
}

void Display::notifyActivity() {
  if (!taskStarted || !pendingMutex) {
    notifyActivityNow();
    return;
  }

  pendingActivity.store(true);
}

void Display::notifyActivityNow() {
  lastActivityMs = millis();
  if (stationPickerActive) pickerLastInputMs.store(lastActivityMs);
  bool wasIdle = idleBlanked || idleClockActive || idleGuardBlanked;
  idleGuardBlanked = false;
  idleGuardLastMs = lastActivityMs;
  idleGuardRestoreMs = 0;
  if (!wasIdle) return;

  idleBlanked = false;
  idleClockActive = false;
  lastClockStamp = -1;
  lastBrightness = -1;
  applyConfigNow();
  renderCurrent();
}

void Display::refreshArtwork() {
  if (!taskStarted || !pendingMutex) {
    refreshArtworkNow();
    return;
  }

  pendingArtworkRefresh.store(true);
}

void Display::refreshArtworkNow() {
  if (!hasRenderedModel || touchSettingsOpen() ||
      idleBlanked ||
      idleClockActive ||
      lastModel.apMode ||
      stationPickerActive) {
    deferredArtworkRefresh = true;
    return;
  }

  drawArtIfNeeded(lastModel);
}

void Display::renderIdleClock(bool force) {
  AppConfig& config = AppConfig::instance();
  String style = config.displayClockStyleId == DisplayClockStyle::Analog ? "analog" : "digital";

  struct tm timeinfo;
  bool haveTime = getLocalTime(&timeinfo, 5);
  const int stamp = haveTime ? timeinfo.tm_hour * 3600 + timeinfo.tm_min * 60 + timeinfo.tm_sec : 0;
  const int dayStamp = haveTime ? timeinfo.tm_year * 366 + timeinfo.tm_yday : -1;

  bool styleChanged = style != lastClockStyle;
  bool timeAvailabilityChanged = haveTime != lastClockHadTime;
  if (!force && !styleChanged && !timeAvailabilityChanged &&
      stamp == lastClockStamp && dayStamp == lastClockDayStamp) return;

  if (force || styleChanged || timeAvailabilityChanged || lastClockStamp < 0) {
    if (style == "analog") {
      drawAnalogClock(timeinfo, haveTime);
    } else {
      resetAnalogClockHandCache();
      drawDigitalClock(timeinfo, haveTime);
    }
  } else if (style == "analog") {
    drawAnalogClockHandsOnly(timeinfo, haveTime);
    if (dayStamp != lastClockDayStamp) {
      drawAnalogClockCaption(timeinfo, haveTime);
    }
  } else {
    if (dayStamp != lastClockDayStamp) {
      drawDigitalClockDate(timeinfo, haveTime);
    }
    if (stamp / 60 != lastClockStamp / 60) {
      drawDigitalClockTime(timeinfo, haveTime, lastClockStamp / 60);
    }
    drawDigitalClockSecondBar(timeinfo, haveTime);
  }

  lastClockStamp = stamp;
  lastClockDayStamp = dayStamp;
  lastClockHadTime = haveTime;
  lastClockStyle = style;
}
