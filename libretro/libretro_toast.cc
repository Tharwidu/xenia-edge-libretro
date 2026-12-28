/*
 * Xenia Edge - Xbox 360 Emulator Libretro Core
 * Achievement popups. See libretro_toast.h.
 */

#include "libretro_toast.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <mutex>
#include <utility>

#include "libretro_font.h"

namespace xe {
namespace libretro_toast {
namespace {

using Clock = std::chrono::steady_clock;

constexpr double kFadeSeconds = 0.35;
constexpr double kShownSeconds = 5.0;
constexpr size_t kMaxQueued = 16;
constexpr size_t kMaxChars = 48;

struct Toast {
  std::string title;
  std::string text;
};

std::mutex mutex;
std::deque<Toast> queue;
bool started = false;
Clock::time_point start;

struct Color {
  uint8_t r, g, b;
};
constexpr Color kPanel{24, 24, 28};
constexpr Color kGreen{16, 124, 16};
constexpr Color kWhite{255, 255, 255};
constexpr Color kGrey{200, 200, 206};

struct Canvas {
  uint8_t* pixels;
  int w, h;
  size_t pitch;
  bool bgra;

  void Blend(int x, int y, Color c, double alpha) const {
    if (x < 0 || y < 0 || x >= w || y >= h || alpha <= 0.0) return;
    const int a = int(std::min(alpha, 1.0) * 256.0);
    uint8_t* p = pixels + size_t(y) * pitch + size_t(x) * 4;
    const uint8_t rgb[3] = {bgra ? c.b : c.r, c.g, bgra ? c.r : c.b};
    for (int i = 0; i < 3; ++i) {
      p[i] = uint8_t((p[i] * (256 - a) + rgb[i] * a) >> 8);
    }
  }

  // A box with fully round ends; a circle when bw == bh.
  void Pill(int x, int y, int bw, int bh, Color c, double alpha) const {
    const double r = bh / 2.0;
    for (int yy = 0; yy < bh; ++yy) {
      const double dy = yy + 0.5 - r;
      for (int xx = 0; xx < bw; ++xx) {
        const double px = xx + 0.5;
        const double cx = std::clamp(px, r, std::max(r, bw - r));
        const double d = std::sqrt((px - cx) * (px - cx) + dy * dy);
        Blend(x + xx, y + yy, c, alpha * std::clamp(r - d + 0.5, 0.0, 1.0));
      }
    }
  }

  void Text(int x, int y, const std::string& s, int scale, Color c,
            double alpha) const {
    for (char ch : s) {
      const uint8_t* glyph =
          kFontGlyphs[static_cast<unsigned char>(ch) - kFontFirst];
      for (int gy = 0; gy < kFontHeight * scale; ++gy) {
        for (int gx = 0; gx < kFontWidth * scale; ++gx) {
          if (glyph[gy / scale] & (0x80 >> (gx / scale))) {
            Blend(x + gx, y + gy, c, alpha);
          }
        }
      }
      x += kFontWidth * scale;
    }
  }
};

// The glyphs cover printable ASCII: one '?' for any other character.
std::string Printable(const std::string& s) {
  std::string out;
  for (unsigned char c : s) {
    if (c >= kFontFirst && c <= kFontLast) {
      out.push_back(char(c));
    } else if (c >= 0x80 && (c & 0xC0) != 0x80) {
      out.push_back('?');
    }
  }
  if (out.size() > kMaxChars) {
    out.resize(kMaxChars - 3);
    out += "...";
  }
  return out;
}

}  // namespace

void Show(std::string title, std::string text) {
  std::lock_guard<std::mutex> lock(mutex);
  if (queue.size() < kMaxQueued) {
    queue.push_back({Printable(title), Printable(text)});
  }
}

bool Visible() {
  std::lock_guard<std::mutex> lock(mutex);
  return !queue.empty();
}

void DrawOverlay(uint8_t* pixels, uint32_t width, uint32_t height,
                 size_t pitch, bool bgra) {
  std::lock_guard<std::mutex> lock(mutex);
  if (queue.empty() || !pixels) return;
  const auto now = Clock::now();
  if (!started) {
    started = true;
    start = now;
  }
  const double t = std::chrono::duration<double>(now - start).count();
  if (t >= kShownSeconds) {
    queue.pop_front();
    started = false;
    return;
  }
  const double alpha = std::clamp(
      std::min(t, kShownSeconds - t) / kFadeSeconds, 0.0, 1.0);

  const Canvas c{pixels, int(width), int(height), pitch, bgra};
  const Toast& toast = queue.front();
  // Read from across a room, or off a TV in VR: twice the glyph size at 720p.
  const int s = std::max(1, int(height) / 360);
  const int panel_h = 48 * s;
  const int icon = 36 * s;
  const int pad = 6 * s;
  const int text_w =
      int(std::max(toast.title.size(), toast.text.size())) * kFontWidth * s;
  const int panel_w = pad + icon + 2 * pad + text_w + 4 * pad;
  const int x = (c.w - panel_w) / 2;
  // Inside the title safe area, rising a little as it fades in.
  const int y = c.h - c.h / 10 - panel_h + int((1.0 - alpha) * 10 * s);

  c.Pill(x, y, panel_w, panel_h, kPanel, alpha * 0.9);
  const int ix = x + pad, iy = y + (panel_h - icon) / 2;
  c.Pill(ix, iy, icon, icon, kGreen, alpha);
  c.Pill(ix + 3 * s, iy + 3 * s, icon - 6 * s, icon - 6 * s, kWhite, alpha);
  c.Pill(ix + 5 * s, iy + 5 * s, icon - 10 * s, icon - 10 * s, kGreen, alpha);
  c.Text(ix + (icon - kFontWidth * s) / 2, iy + (icon - kFontHeight * s) / 2,
         "G", s, kWhite, alpha);

  const int tx = ix + icon + 2 * pad;
  c.Text(tx, y + 7 * s, toast.title, s, kWhite, alpha);
  c.Text(tx, y + 25 * s, toast.text, s, kGrey, alpha);
}

void Clear() {
  std::lock_guard<std::mutex> lock(mutex);
  queue.clear();
  started = false;
}

}  // namespace libretro_toast
}  // namespace xe
