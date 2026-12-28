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
#include <vector>

#include "embedded_font.h"
#include "libretro_x360_popup.h"

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "third_party/imgui/imstb_truetype.h"

namespace xe {
namespace libretro_toast {
namespace {

using Clock = std::chrono::steady_clock;

// As on the console: the circle appears, the bar grows out of it, and both go
// the same way back.
constexpr double kCircleSeconds = 0.2;
constexpr double kGrowSeconds = 0.35;
constexpr double kShownSeconds = 5.5;
// The logo in the ring of light, then the achievement icon in its place.
constexpr double kLogoSeconds = 2.0;
constexpr double kSwapSeconds = 0.3;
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
constexpr Color kPanel{38, 40, 44};
constexpr Color kDark{14, 15, 17};
constexpr Color kRing{142, 200, 40};
constexpr Color kRingOff{70, 76, 70};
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

  // The ring of light: four quarters with gaps between them, clockwise from
  // the top left one, which is player 1's. |lit| is how bright each is.
  void Ring(int x, int y, int size, double thickness, const double (&lit)[4],
            double alpha) const {
    const double r = size / 2.0, glow = thickness * 1.6;
    for (int yy = -int(glow); yy < size + int(glow); ++yy) {
      for (int xx = -int(glow); xx < size + int(glow); ++xx) {
        const double dx = xx + 0.5 - r, dy = yy + 0.5 - r;
        const double d = std::sqrt(dx * dx + dy * dy);
        if (d > r + glow || d < r - thickness - glow) continue;
        const int quarter = dy < 0 ? (dx < 0 ? 0 : 1) : (dx < 0 ? 3 : 2);
        const double light = lit[quarter];
        const double gap = std::clamp(
            std::min(std::abs(dx), std::abs(dy)) - thickness * 0.45 + 0.5, 0.0,
            1.0);
        const double band =
            std::clamp(r - d + 0.5, 0.0, 1.0) *
            std::clamp(d - (r - thickness) + 0.5, 0.0, 1.0) * gap;
        const double away =
            d > r ? d - r : std::max(0.0, r - thickness - d);
        const double halo = std::max(0.0, 1.0 - away / glow);
        Blend(x + xx, y + yy, kRing, alpha * light * 0.35 * halo * halo * gap);
        const Color c{
            uint8_t(kRingOff.r + (kRing.r - kRingOff.r) * light),
            uint8_t(kRingOff.g + (kRing.g - kRingOff.g) * light),
            uint8_t(kRingOff.b + (kRing.b - kRingOff.b) * light)};
        Blend(x + xx, y + yy, c, alpha * band);
      }
    }
  }

  // Coverage drawn in one colour, cut off at |right|.
  void Mask(int x, int y, const std::vector<uint8_t>& mask, int mw, int mh,
            int right, Color c, double alpha) const {
    for (int yy = 0; yy < mh; ++yy) {
      for (int xx = 0; xx < mw && x + xx < right; ++xx) {
        const uint8_t v = mask[size_t(yy) * mw + xx];
        if (v) Blend(x + xx, y + yy, c, alpha * v / 255.0);
      }
    }
  }

  // An RGBA image scaled into a box, averaging what falls on each pixel.
  void Image(int x, int y, int size, const libretro_x360_popup::Icon& icon,
             double alpha) const {
    for (int yy = 0; yy < size; ++yy) {
      for (int xx = 0; xx < size; ++xx) {
        const double sx = (xx + 0.5) * icon.width / size - 0.5;
        const double sy = (yy + 0.5) * icon.height / size - 0.5;
        const int x0 = int(std::floor(sx)), y0 = int(std::floor(sy));
        double sum[4] = {};
        for (int j = 0; j < 2; ++j) {
          for (int i = 0; i < 2; ++i) {
            const double weight = (i ? sx - x0 : 1.0 - (sx - x0)) *
                                  (j ? sy - y0 : 1.0 - (sy - y0));
            const int px = std::clamp(x0 + i, 0, icon.width - 1);
            const int py = std::clamp(y0 + j, 0, icon.height - 1);
            const uint8_t* p =
                &icon.rgba[(size_t(py) * icon.width + size_t(px)) * 4];
            const double a = weight * p[3] / 255.0;
            for (int k = 0; k < 3; ++k) sum[k] += p[k] * a;
            sum[3] += a;
          }
        }
        if (sum[3] <= 0.0) continue;
        Blend(x + xx, y + yy,
              {uint8_t(sum[0] / sum[3]), uint8_t(sum[1] / sum[3]),
               uint8_t(sum[2] / sum[3])},
              alpha * sum[3]);
      }
    }
  }
};

// ---- text ------------------------------------------------------------------

std::u32string FromUtf8(const std::string& s) {
  std::u32string out;
  for (size_t i = 0; i < s.size();) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    const int more = c < 0x80 ? 0 : c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
    char32_t code = more ? c & (0x3F >> more) : c;
    ++i;
    for (int k = 0; k < more && i < s.size(); ++k, ++i) {
      code = (code << 6) | (static_cast<unsigned char>(s[i]) & 0x3F);
    }
    if (code >= 0x20) out.push_back(code);
  }
  if (out.size() > kMaxChars) {
    out.resize(kMaxChars - 1);
    out.push_back(U'\u2026');
  }
  return out;
}

struct Line {
  std::vector<uint8_t> mask;
  int width = 0, height = 0;
};

// One line of text in the UI font, with the Japanese one for what it lacks.
Line Render(const std::string& text, float pixels) {
  static stbtt_fontinfo fonts[2];
  static const bool ready = [] {
    const unsigned char* data[] = {
        ui::embedded_font::Inter_VariableFont_opsz_wght_ttf_data,
        ui::embedded_font::MPLUS1p_Regular_ttf_data};
    for (int i = 0; i < 2; ++i) {
      if (!stbtt_InitFont(&fonts[i], data[i], 0)) return false;
    }
    return true;
  }();
  Line line;
  if (!ready) return line;
  int ascent[2], descent, gap;
  float scale[2];
  for (int i = 0; i < 2; ++i) {
    scale[i] = stbtt_ScaleForPixelHeight(&fonts[i], pixels);
    stbtt_GetFontVMetrics(&fonts[i], &ascent[i], &descent, &gap);
  }
  struct Glyph {
    int font, index;
    float x;
  };
  std::vector<Glyph> glyphs;
  float x = 0;
  for (const char32_t code : FromUtf8(text)) {
    int font = 0, index = stbtt_FindGlyphIndex(&fonts[0], int(code));
    if (!index) {
      font = 1;
      index = stbtt_FindGlyphIndex(&fonts[1], int(code));
    }
    int advance, bearing;
    stbtt_GetGlyphHMetrics(&fonts[font], index, &advance, &bearing);
    if (!glyphs.empty() && glyphs.back().font == font) {
      x += scale[font] *
           stbtt_GetGlyphKernAdvance(&fonts[font], glyphs.back().index, index);
    }
    glyphs.push_back({font, index, x});
    x += advance * scale[font];
  }
  line.width = int(x) + 2;
  line.height = int(pixels * 1.25f) + 1;
  line.mask.resize(size_t(line.width) * line.height);
  const float baseline = ascent[0] * scale[0];
  for (const Glyph& glyph : glyphs) {
    int w, h, ox, oy;
    const float shift = glyph.x - std::floor(glyph.x);
    unsigned char* bitmap = stbtt_GetGlyphBitmapSubpixel(
        &fonts[glyph.font], scale[glyph.font], scale[glyph.font], shift, 0,
        glyph.index, &w, &h, &ox, &oy);
    if (!bitmap) continue;
    for (int yy = 0; yy < h; ++yy) {
      const int ty = int(baseline) + oy + yy;
      if (ty < 0 || ty >= line.height) continue;
      for (int xx = 0; xx < w; ++xx) {
        const int tx = int(glyph.x) + ox + xx;
        if (tx < 0 || tx >= line.width) continue;
        uint8_t& to = line.mask[size_t(ty) * line.width + tx];
        to = std::max(to, bitmap[yy * w + xx]);
      }
    }
    stbtt_FreeBitmap(bitmap, nullptr);
  }
  return line;
}

// The current popup's lines, rendered once for the size they are drawn at.
int rendered_height = 0;
Line title_line, text_line, letter_line;

double Ease(double t) {
  t = std::clamp(t, 0.0, 1.0);
  return t * t * (3.0 - 2.0 * t);
}

}  // namespace

void Show(std::string title, std::string text) {
  std::lock_guard<std::mutex> lock(mutex);
  if (queue.size() < kMaxQueued) {
    queue.push_back({std::move(title), std::move(text)});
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
    rendered_height = 0;
    libretro_x360_popup::PlaySound();
  }
  const double t = std::chrono::duration<double>(now - start).count();
  if (t >= kShownSeconds) {
    queue.pop_front();
    started = false;
    return;
  }
  const double edge = std::min(t, kShownSeconds - t);
  const double circle = Ease(edge / kCircleSeconds);
  const double grown = Ease((edge - kCircleSeconds) / kGrowSeconds);

  const Canvas c{pixels, int(width), int(height), pitch, bgra};
  const Toast& toast = queue.front();
  // Read from across a room, or off a TV in VR: an eleventh of the height.
  const int panel_h = std::max(24, int(height) / 11);
  const int font = panel_h * 36 / 100;
  if (rendered_height != panel_h) {
    rendered_height = panel_h;
    title_line = Render(toast.title, float(font));
    text_line = Render(toast.text, float(font));
    letter_line = Render("G", float(panel_h) * 0.55f);
  }
  const int text_w = std::max(title_line.width, text_line.width);
  const int full_w = panel_h + panel_h / 8 + text_w + panel_h * 45 / 100;
  const int panel_w = panel_h + int((full_w - panel_h) * grown);
  const int x = (c.w - panel_w) / 2;
  // Inside the title safe area.
  const int y = c.h - c.h / 10 - panel_h;
  const int rim = std::max(1, panel_h / 32);

  c.Pill(x - rim, y - rim, panel_w + 2 * rim, panel_h + 2 * rim, kDark,
         circle * 0.55);
  c.Pill(x, y, panel_w, panel_h, kPanel, circle * 0.93);

  // The circle: a dark well in a ring, and the achievement icon in it.
  const int inset = panel_h / 12, ring = std::max(2, panel_h / 20);
  const int well = panel_h - 2 * inset;
  c.Pill(x + inset, y + inset, well, well, kDark, circle);
  // The light runs around the ring twice, then stays on player 1's quarter.
  double lit[4];
  const double turn = t / kLogoSeconds * 8.0;
  for (int q = 0; q < 4; ++q) {
    if (turn >= 8.0) {
      lit[q] = q == 0 ? 1.0 : 0.0;
    } else {
      const double behind = std::fmod(turn - q + 8.0, 4.0);
      lit[q] = std::max(0.0, 1.0 - behind / 2.0);
    }
  }
  c.Ring(x + inset, y + inset, well, ring, lit, circle);

  const auto& icon = libretro_x360_popup::AchievementIcon();
  const auto& logo = libretro_x360_popup::Logo();
  const double swapped =
      logo.rgba.empty() ? 1.0 : Ease((t - kLogoSeconds) / kSwapSeconds);
  if (swapped < 1.0) {
    const int size = well - 2 * ring - std::max(2, panel_h / 24);
    c.Image(x + (panel_h - size) / 2, y + (panel_h - size) / 2, size, logo,
            circle * (1.0 - swapped));
  }
  if (!icon.rgba.empty()) {
    const int size = well * 62 / 100;
    c.Image(x + (panel_h - size) / 2, y + (panel_h - size) / 2, size, icon,
            circle * swapped);
  } else if (logo.rgba.empty()) {
    c.Mask(x + (panel_h - letter_line.width) / 2 + 1,
           y + (panel_h - int(panel_h * 0.55f)) / 2, letter_line.mask,
           letter_line.width, letter_line.height, x + panel_h, kWhite, circle);
  }

  const int tx = x + panel_h + panel_h / 8;
  const int right = x + panel_w - panel_h / 4;
  const int line_h = font * 112 / 100;
  const int ty = y + (panel_h - 2 * line_h) / 2;
  c.Mask(tx, ty, title_line.mask, title_line.width, title_line.height, right,
         kWhite, grown);
  c.Mask(tx, ty + line_h, text_line.mask, text_line.width, text_line.height,
         right, kGrey, grown);
}

void Clear() {
  std::lock_guard<std::mutex> lock(mutex);
  queue.clear();
  started = false;
}

}  // namespace libretro_toast
}  // namespace xe
