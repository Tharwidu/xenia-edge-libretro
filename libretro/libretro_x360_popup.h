/*
 * Xenia Edge - Xbox 360 Emulator Libretro Core
 * The console's own notification sound, logo and achievement icon.
 *
 * They are Microsoft's, so the core does not ship them. A user who adds one of
 * these to system/xenia/ gets them:
 *   SystemUpdate_17559_USB.zip   Microsoft's last system update, as downloaded
 *   su20076000_00000000          the one file needed from its $SystemUpdate
 * They are taken out once, into system/xenia/achievement/, where the user can
 * also put files of their own:
 *   popup.wav (16-bit PCM) or NotifyPopup.xma, icon.png and logo.png
 */

#ifndef LIBRETRO_X360_POPUP_H
#define LIBRETRO_X360_POPUP_H

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

#include "libretro.h"

namespace xe {
namespace libretro_x360_popup {

struct Icon {
  int width = 0, height = 0;
  std::vector<uint8_t> rgba;
};

// Finds or extracts the files. Before a title starts, not while one runs.
void Load(const std::filesystem::path& xenia_system_dir,
          void (*log)(enum retro_log_level, const char*, ...));

// The icon, empty when there is none.
const Icon& AchievementIcon();

// The sphere the popup opens with, empty when there is none.
const Icon& Logo();

// Starts the sound. Any thread.
void PlaySound();

// Adds the playing sound to interleaved stereo at 48 kHz. Returns false when
// nothing is playing.
bool Mix(int16_t* samples, size_t frames);

}  // namespace libretro_x360_popup
}  // namespace xe

#endif  // LIBRETRO_X360_POPUP_H
