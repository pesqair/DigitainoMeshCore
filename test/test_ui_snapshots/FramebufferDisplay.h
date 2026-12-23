#pragma once

// A 128x64 1-bit display in memory that draws like SH1106Display (Adafruit GFX
// classic font, transparent background, no auto-wrap), plus a small PNG writer.

#include <helpers/ui/DisplayDriver.h>
#include <stdint.h>
#include <stdio.h>
#include <string>
#include <vector>
#include "glcdfont.h"

class FramebufferDisplay : public DisplayDriver {
public:
  static const int W = 128, H = 64;

  FramebufferDisplay() : DisplayDriver(W, H) { startFrame(); }

  bool isOn() override { return true; }
  void turnOn() override {}
  void turnOff() override {}
  void clear() override { memset(_px, 0, sizeof(_px)); }
  void startFrame(ColorVal = UIColor::window_bkg) override {
    clear();
    _lit = true;
    _size = 1;
    _cx = _cy = 0;
    oob_writes = 0;
  }
  void endFrame() override {}
  void setTextSize(int sz) override { _size = sz > 0 ? sz : 1; }
  void setColor(ColorVal c) override { _lit = c != UIColor::window_bkg; }
  void setCursor(int x, int y) override { _cx = x; _cy = y; }

  void print(const char* str) override {
    for (; *str; str++) {
      if (*str == '\n') { _cx = 0; _cy += 8 * _size; continue; }
      if (*str == '\r') continue;
      for (int col = 0; col < 5; col++) {
        uint8_t line = glcdfont[(uint8_t)*str * 5 + col];
        for (int row = 0; row < 8; row++) {
          if (line >> row & 1) fillRect(_cx + col * _size, _cy + row * _size, _size, _size);
        }
      }
      _cx += 6 * _size;
    }
  }

  void fillRect(int x, int y, int w, int h) override {
    for (int j = y; j < y + h; j++)
      for (int i = x; i < x + w; i++) set(i, j);
  }
  void drawRect(int x, int y, int w, int h) override {
    fillRect(x, y, w, 1);
    fillRect(x, y + h - 1, w, 1);
    fillRect(x, y, 1, h);
    fillRect(x + w - 1, y, 1, h);
  }
  void drawXbm(int x, int y, const uint8_t* bits, int w, int h) override {   // MSB first, as on the device
    for (int j = 0; j < h; j++)
      for (int i = 0; i < w; i++)
        if (bits[j * ((w + 7) / 8) + i / 8] & (0x80 >> (i & 7))) set(x + i, y + j);
  }
  uint16_t getTextWidth(const char* str) override { return strlen(str) * 6 * _size; }

  bool lit(int x, int y) const { return _px[y][x]; }
  bool same(const FramebufferDisplay& o) const { return memcmp(_px, o._px, sizeof(_px)) == 0; }

  int oob_writes;   // attempted pixel writes outside the screen in this frame

  bool writePng(const std::string& path, int scale = 4) const {
    const uint32_t w = W * scale, h = H * scale;
    std::vector<uint8_t> raw;
    for (uint32_t y = 0; y < h; y++) {
      raw.push_back(0);   // filter: none
      for (uint32_t x = 0; x < w; x++) raw.push_back(lit(x / scale, y / scale) ? 255 : 0);
    }

    std::vector<uint8_t> z = { 0x78, 0x01 };
    for (size_t pos = 0; pos < raw.size();) {
      size_t n = raw.size() - pos < 65535 ? raw.size() - pos : 65535;
      z.push_back(pos + n == raw.size());   // stored block, last one flagged
      z.push_back(n & 0xFF);
      z.push_back(n >> 8);
      z.push_back(~n & 0xFF);
      z.push_back(~n >> 8 & 0xFF);
      z.insert(z.end(), raw.begin() + pos, raw.begin() + pos + n);
      pos += n;
    }
    uint32_t a = 1, b = 0;
    for (uint8_t v : raw) { a = (a + v) % 65521; b = (b + a) % 65521; }
    be32(z, b << 16 | a);

    std::vector<uint8_t> ihdr;
    be32(ihdr, w);
    be32(ihdr, h);
    ihdr.insert(ihdr.end(), { 8, 0, 0, 0, 0 });   // 8-bit greyscale

    std::vector<uint8_t> out = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    chunk(out, "IHDR", ihdr);
    chunk(out, "IDAT", z);
    chunk(out, "IEND", {});
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(out.data(), 1, out.size(), f) == out.size();
    return fclose(f) == 0 && ok;
  }

private:
  uint8_t _px[H][W];
  bool _lit;
  int _size, _cx, _cy;

  void set(int x, int y) {
    if (x < 0 || y < 0 || x >= W || y >= H) oob_writes++;
    else _px[y][x] = _lit;
  }

  static void be32(std::vector<uint8_t>& v, uint32_t n) {
    for (int s = 24; s >= 0; s -= 8) v.push_back(n >> s & 0xFF);
  }
  static void chunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data) {
    be32(out, data.size());
    size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    uint32_t crc = 0xFFFFFFFF;
    for (size_t i = start; i < out.size(); i++) {
      crc ^= out[i];
      for (int k = 0; k < 8; k++) crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320 : 0);
    }
    be32(out, ~crc);
  }
};
