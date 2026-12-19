#pragma once
#include "msp4031_color.h"

// LovyanGFX 1.3.1, single-lane ST7796 in RGB565. At this boundary fills,
// individual pixels, sprites, images and DMA all carry panel-order colors.
// Do not modify the source image, the pixel cache, or any register data.
namespace Msp4031Color {
class ColorBus final : public lgfx::Bus_SPI {
  using Base = lgfx::Bus_SPI;
  bool ram = false;
  bool inside = false;
  static constexpr uint32_t chunk = 240;
  alignas(4) uint16_t buffers[2][chunk]{};
  unsigned index = 0;

  bool filtering() const { return ram && !inside; }
  void sendChunk(uint32_t count) {
    // Each call starts after the preceding transfer. Alternate the two
    // DMA sources so the last transfer can finish while filling the next.
    writePrepared([&] {
      Base::writeBytes(reinterpret_cast<const uint8_t*>(buffers[index]), count * 2, true, true);
    });
    index ^= 1;
  }
public:
  // Only for packets already in calibrated wire format. Keep the guard
  // through nested SPI fallbacks, then restore ordinary pixel handling.
  template<typename Write>
  void writePrepared(Write write) {
    const bool previous = inside;
    inside = true;
    write();
    inside = previous;
  }

  bool writeCommand(uint32_t data, uint_fast8_t bits) override {
    ram = bits == 8 && (data == 0x2C || data == 0x3C);
    return Base::writeCommand(data, bits);
  }
  void writeData(uint32_t data, uint_fast8_t bits) override {
    Base::writeData(filtering() && bits == 16 ? correctWire(data) : data, bits);
  }
  void writeDataRepeat(uint32_t data, uint_fast8_t bits, uint32_t count) override {
    Base::writeDataRepeat(filtering() && bits == 16 ? correctWire(data) : data, bits, count);
  }
  void writeBytes(const uint8_t* src, uint32_t length, bool dc, bool dma) override {
    if (!filtering() || !dc || (length & 1)) {
      Base::writeBytes(src, length, dc, dma);
      return;
    }
    while (length) {
      const auto n = length >= chunk * 2 ? chunk : length / 2;
      for (uint32_t i = 0; i < n; ++i, src += 2)
        buffers[index][i] = correctWire(src[0] | (src[1] << 8));
      sendChunk(n);
      length -= 2 * n;
    }
  }
  void writePixels(lgfx::pixelcopy_t* pc, uint32_t length) override {
    if (!filtering() || pc->dst_bits != 16) {
      // The base implementation may call writeBytes virtually.
      writePrepared([&] { Base::writePixels(pc, length); });
      return;
    }
    while (length) {
      const auto n = length > chunk ? chunk : length;
      auto* out = buffers[index];
      pc->fp_copy(out, 0, n, pc);
      for (uint32_t i = 0; i < n; ++i) out[i] = correctWire(out[i]);
      sendChunk(n);
      length -= n;
    }
  }
  void addDMAQueue(const uint8_t* src, uint32_t length) override {
    if (filtering()) writeBytes(src, length, true, true);
    else Base::addDMAQueue(src, length);
  }
};
}  // namespace Msp4031Color
