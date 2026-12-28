/*
 * Xenia Edge - Xbox 360 Emulator Libretro Core
 * Achievement popups.
 *
 * The app shows them in its window through ImGui; the core has neither, so it
 * draws its own over the CPU copy of the frame, as the on-screen keyboard is.
 */

#ifndef LIBRETRO_TOAST_H
#define LIBRETRO_TOAST_H

#include <cstddef>
#include <cstdint>
#include <string>

namespace xe {
namespace libretro_toast {

// Queues a popup. Any thread; popups are shown one after another.
void Show(std::string title, std::string text);

// True while there is a popup to draw. The frame has to be copied for it.
bool Visible();

// Paints the current popup over a 32-bit frame. bgra: bytes are B,G,R,X per
// pixel (XRGB8888); otherwise R,G,B,X.
void DrawOverlay(uint8_t* pixels, uint32_t width, uint32_t height,
                 size_t pitch, bool bgra);

// Drops everything queued. Call when the content is unloaded.
void Clear();

}  // namespace libretro_toast
}  // namespace xe

#endif  // LIBRETRO_TOAST_H
