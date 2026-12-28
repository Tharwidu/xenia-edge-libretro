/*
 * Xenia Edge - Xbox 360 Emulator Libretro Core
 * The console's own notification sound, logo and achievement icon. See the header.
 */

#include "libretro_x360_popup.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>

#include "third_party/stb/stb_image.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/memory.h"
#include "xenia/base/string.h"
#include "xenia/cpu/lzx.h"
#include "xenia/vfs/devices/xcontent_container_device.h"
#include "xenia/vfs/entry.h"
#include "xenia/vfs/file.h"
#include "zlib-ng.h"

extern "C" {
#include "libavcodec/avcodec.h"
#include "libavutil/channel_layout.h"
#include "libavutil/frame.h"
#include "libavutil/mem.h"
}

namespace xe {
namespace libretro_x360_popup {
namespace {

using Bytes = std::vector<uint8_t>;
namespace fs = std::filesystem;

constexpr char kUpdateZip[] = "SystemUpdate_17559_USB.zip";
constexpr char kUpdatePackage[] = "su20076000_00000000";
constexpr uint64_t kMaxPackageSize = 64 << 20;
constexpr uint32_t kMaxImageSize = 32 << 20;
constexpr size_t kMaxFileSize = 4 << 20;

Icon icon, logo;
std::vector<int16_t> sound;  // interleaved stereo, 48 kHz
// Frame the sound is at, or -1.
std::atomic<int64_t> position{-1};

uint32_t Be32(const uint8_t* p) { return xe::load_and_swap<uint32_t>(p); }
uint16_t Be16(const uint8_t* p) { return xe::load_and_swap<uint16_t>(p); }
uint32_t Le32(const uint8_t* p) { return xe::load<uint32_t>(p); }
uint16_t Le16(const uint8_t* p) { return xe::load<uint16_t>(p); }

bool Read(const fs::path& path, uint64_t offset, size_t size, Bytes* out) {
  FILE* file = xe::filesystem::OpenFile(path, "rb");
  if (!file) return false;
  out->resize(size);
  const bool ok = xe::filesystem::Seek(file, int64_t(offset), SEEK_SET) &&
                  fread(out->data(), 1, size, file) == size;
  fclose(file);
  return ok;
}

bool ReadAll(const fs::path& path, size_t max, Bytes* out) {
  std::error_code ec;
  const uint64_t size = fs::file_size(path, ec);
  return !ec && size && size <= max && Read(path, 0, size_t(size), out);
}

bool Write(const fs::path& path, const Bytes& data) {
  FILE* file = xe::filesystem::OpenFile(path, "wb");
  if (!file) return false;
  const bool ok = fwrite(data.data(), 1, data.size(), file) == data.size();
  return fclose(file) == 0 && ok;
}

// The update package out of the zip.
bool UnzipPackage(const fs::path& zip, Bytes* out) {
  std::error_code ec;
  const uint64_t size = fs::file_size(zip, ec);
  if (ec || size < 22) return false;
  Bytes tail;
  const size_t tail_size = size_t(std::min<uint64_t>(size, 65557));
  if (!Read(zip, size - tail_size, tail_size, &tail)) return false;
  size_t end = tail.size() - 22;
  while (Le32(&tail[end]) != 0x06054B50) {
    if (!end--) return false;
  }
  const uint32_t directory_size = Le32(&tail[end + 12]);
  const uint32_t directory_offset = Le32(&tail[end + 16]);
  Bytes directory;
  if (directory_size > (1 << 20) ||
      uint64_t(directory_offset) + directory_size > size ||
      !Read(zip, directory_offset, directory_size, &directory)) {
    return false;
  }
  for (size_t at = 0; at + 46 <= directory.size();) {
    const uint8_t* entry = &directory[at];
    if (Le32(entry) != 0x02014B50) return false;
    const size_t name_size = Le16(entry + 28);
    const size_t next =
        at + 46 + name_size + Le16(entry + 30) + Le16(entry + 32);
    if (next > directory.size()) return false;
    const std::string_view name(reinterpret_cast<const char*>(entry + 46),
                                name_size);
    if (!name.ends_with(kUpdatePackage)) {
      at = next;
      continue;
    }
    const uint16_t method = Le16(entry + 10);
    const uint32_t packed = Le32(entry + 20), unpacked = Le32(entry + 24);
    const uint32_t local = Le32(entry + 42);
    Bytes header, data;
    if (packed > kMaxPackageSize || unpacked > kMaxPackageSize ||
        !Read(zip, local, 30, &header) || Le32(header.data()) != 0x04034B50 ||
        !Read(zip, uint64_t(local) + 30 + Le16(&header[26]) + Le16(&header[28]),
              packed, &data)) {
      return false;
    }
    if (method == 0) {
      *out = std::move(data);
      return true;
    }
    if (method != 8) return false;
    out->resize(unpacked);
    zng_stream stream = {};
    if (zng_inflateInit2(&stream, -15) != Z_OK) return false;
    stream.next_in = data.data();
    stream.avail_in = packed;
    stream.next_out = out->data();
    stream.avail_out = unpacked;
    const int result = zng_inflate(&stream, Z_FINISH);
    zng_inflateEnd(&stream);
    return result == Z_STREAM_END && !stream.avail_out;
  }
  return false;
}

// One file out of the update package.
bool ReadPackageFile(const fs::path& package, std::string_view name,
                     Bytes* out) {
  auto device = vfs::XContentContainerDevice::CreateContentDevice("", package);
  if (!device || !device->Initialize()) return false;
  // Public in the base class.
  vfs::Entry* root = static_cast<vfs::Device&>(*device).ResolvePath("/");
  if (!root) return false;
  for (const auto& entry : root->children()) {
    if (entry->name() != name || !entry->size() ||
        entry->size() > kMaxPackageSize) {
      continue;
    }
    vfs::File* file = nullptr;
    if (XFAILED(entry->Open(vfs::FileAccess::kFileReadData, &file))) {
      return false;
    }
    out->resize(entry->size());
    size_t read = 0;
    const X_STATUS status = file->ReadSync(*out, 0, &read);
    file->Destroy();
    return !XFAILED(status) && read == out->size();
  }
  return false;
}

// The image of an unencrypted, LZX-compressed XEX, as the update's are, and
// where its resources are in it.
class XexImage {
 public:
  bool Load(const Bytes& xex) {
    if (xex.size() < 24 || Be32(&xex[0]) != 0x58455832) return false;  // XEX2
    const uint32_t body = Be32(&xex[8]), security = Be32(&xex[16]);
    const uint32_t headers = Be32(&xex[20]);
    if (headers > 64 || xex.size() < 24 + headers * 8 ||
        uint64_t(security) + 0x114 > xex.size() || body > xex.size()) {
      return false;
    }
    uint32_t format = 0, resources = 0;
    for (uint32_t i = 0; i < headers; ++i) {
      const uint32_t key = Be32(&xex[24 + i * 8]);
      const uint32_t value = Be32(&xex[28 + i * 8]);
      if (key == 0x3FF) format = value;
      if (key == 0x2FF) resources = value;
    }
    const uint32_t image_size = Be32(&xex[security + 4]);
    load_address_ = Be32(&xex[security + 0x110]);
    if (!format || !resources || uint64_t(format) + 16 > xex.size() ||
        uint64_t(resources) + 4 > xex.size() || image_size > kMaxImageSize ||
        Be16(&xex[format + 4]) != 0 || Be16(&xex[format + 6]) != 2) {
      return false;
    }
    const uint32_t window = Be32(&xex[format + 8]);
    uint32_t block_size = Be32(&xex[format + 12]);
    // Blocks: the size of the next one, its hash, then chunks after their
    // sizes, up to an empty one.
    Bytes stream;
    size_t block = body;
    while (block_size) {
      if (block_size < 26 || block + block_size > xex.size()) return false;
      const size_t block_end = block + block_size;
      const uint32_t next_size = Be32(&xex[block]);
      size_t at = block + 24;
      while (at + 2 <= block_end) {
        const size_t chunk = Be16(&xex[at]);
        at += 2;
        if (!chunk) break;
        if (at + chunk > block_end) return false;
        stream.insert(stream.end(), xex.begin() + at, xex.begin() + at + chunk);
        at += chunk;
      }
      block = block_end;
      block_size = next_size;
    }
    image_.resize(image_size);
    if (lzx_decompress(stream.data(), stream.size(), image_.data(),
                       image_.size(), window, nullptr, 0) != 0) {
      return false;
    }
    const uint32_t table_size = Be32(&xex[resources]);
    if (table_size < 4 || uint64_t(resources) + table_size > xex.size()) {
      return false;
    }
    table_.assign(xex.begin() + resources + 4,
                  xex.begin() + resources + table_size);
    return true;
  }

  // A file in the XUIZ package a resource holds.
  bool GetFile(std::string_view resource, std::string_view name,
               Bytes* out) const {
    for (size_t i = 0; i + 16 <= table_.size(); i += 16) {
      const char* id = reinterpret_cast<const char*>(&table_[i]);
      if (std::string_view(id, strnlen(id, 8)) != resource) continue;
      const uint32_t address = Be32(&table_[i + 8]);
      const uint32_t size = Be32(&table_[i + 12]);
      if (address < load_address_ ||
          uint64_t(address - load_address_) + size > image_.size()) {
        return false;
      }
      return FindInPackage(&image_[address - load_address_], size, name, out);
    }
    return false;
  }

 private:
  static bool FindInPackage(const uint8_t* data, size_t size,
                            std::string_view name, Bytes* out) {
    if (size < 0x16 || Be32(data) != 0x5855495A) return false;  // XUIZ
    const uint32_t version = Be32(data + 4);
    const uint64_t files = 0x16 + uint64_t(Be32(data + 0x10));
    size_t at = 0x16;
    for (uint32_t i = Be16(data + 0x14); i; --i) {
      if (at + 9 > size) return false;
      const uint32_t file_size = Be32(data + at);
      const uint32_t file_offset = Be32(data + at + 4);
      const size_t length = data[at + 8];
      at += 9;
      const size_t step = version == 3 ? 1 : 2;
      if (at + length * step > size) return false;
      std::string file_name;
      for (size_t c = 0; c < length; ++c) {
        file_name.push_back(char(data[at + c * step + step - 1]));
      }
      at += length * step;
      if (file_name != name) continue;
      if (file_size > kMaxFileSize || files + file_offset + file_size > size) {
        return false;
      }
      const uint8_t* start = data + files + file_offset;
      out->assign(start, start + file_size);
      return true;
    }
    return false;
  }

  Bytes image_, table_;
  uint32_t load_address_ = 0;
};

// Finds a chunk of a RIFF file.
bool RiffChunk(const Bytes& riff, const char* id, const uint8_t** data,
               size_t* size) {
  if (riff.size() < 12 || memcmp(riff.data(), "RIFF", 4)) return false;
  for (size_t at = 12; at + 8 <= riff.size();) {
    const size_t chunk = Le32(&riff[at + 4]);
    if (chunk > riff.size() - at - 8) return false;
    if (!memcmp(&riff[at], id, 4)) {
      *data = &riff[at + 8];
      *size = chunk;
      return true;
    }
    at += 8 + chunk + (chunk & 1);
  }
  return false;
}

// Decodes an XMA1 stream to one float vector per channel.
bool DecodeXma(const uint8_t* format, size_t format_size, const uint8_t* data,
               size_t size, uint32_t* rate, std::vector<float> (*pcm)[2]) {
  // XMAWAVEFORMAT with one stream, after the format tag and sample size.
  if (format_size < 32 || Le16(format + 8) != 1) return false;
  const uint8_t* extra = format + 4;
  *rate = Le32(extra + 12);
  const int channels = extra[8 + 17];
  if (channels < 1 || channels > 2 || *rate < 8000 || *rate > 96000) {
    return false;
  }
  const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_XMA1);
  AVCodecContext* context = codec ? avcodec_alloc_context3(codec) : nullptr;
  AVPacket* packet = av_packet_alloc();
  AVFrame* frame = av_frame_alloc();
  bool ok = false;
  if (context && packet && frame) {
    context->sample_rate = int(*rate);
    av_channel_layout_default(&context->ch_layout, channels);
    context->extradata_size = int(format_size - 4);
    context->extradata = static_cast<uint8_t*>(
        av_mallocz(format_size - 4 + AV_INPUT_BUFFER_PADDING_SIZE));
    memcpy(context->extradata, extra, format_size - 4);
    ok = avcodec_open2(context, codec, nullptr) >= 0;
    const auto receive = [&] {
      while (avcodec_receive_frame(context, frame) >= 0) {
        for (int c = 0; c < channels; ++c) {
          const auto* samples =
              reinterpret_cast<const float*>(frame->extended_data[c]);
          (*pcm)[c].insert((*pcm)[c].end(), samples,
                           samples + frame->nb_samples);
        }
      }
    };
    for (size_t at = 0; ok && at + 2048 <= size; at += 2048) {
      ok = av_new_packet(packet, 2048) >= 0;
      if (!ok) break;
      memcpy(packet->data, data + at, 2048);
      avcodec_send_packet(context, packet);
      av_packet_unref(packet);
      receive();
    }
    if (ok) {
      avcodec_send_packet(context, nullptr);
      receive();
    }
  }
  av_frame_free(&frame);
  av_packet_free(&packet);
  avcodec_free_context(&context);
  if (channels == 1) (*pcm)[1] = (*pcm)[0];
  return ok && !(*pcm)[0].empty() && (*pcm)[0].size() == (*pcm)[1].size();
}

bool LoadSound(const Bytes& riff) {
  const uint8_t *format, *data;
  size_t format_size, size;
  if (!RiffChunk(riff, "fmt ", &format, &format_size) || format_size < 16 ||
      !RiffChunk(riff, "data", &data, &size)) {
    return false;
  }
  uint32_t rate = 0;
  std::vector<float> pcm[2];
  if (Le16(format) == 0x165) {
    if (!DecodeXma(format, format_size, data, size, &rate, &pcm)) return false;
  } else if (Le16(format) == 1 && Le16(format + 14) == 16) {
    const size_t channels = Le16(format + 2);
    rate = Le32(format + 4);
    if (channels < 1 || channels > 2 || rate < 8000 || rate > 192000) {
      return false;
    }
    for (size_t at = 0; at + channels * 2 <= size; at += channels * 2) {
      for (size_t c = 0; c < 2; ++c) {
        const size_t from = std::min(c, channels - 1);
        pcm[c].push_back(int16_t(Le16(data + at + from * 2)) / 32768.0f);
      }
    }
  } else {
    return false;
  }
  const size_t in = pcm[0].size();
  const size_t frames =
      std::min<size_t>(size_t(double(in) * 48000.0 / rate), 48000 * 10);
  sound.resize(frames * 2);
  for (size_t i = 0; i < frames; ++i) {
    const double at = double(i) * rate / 48000.0;
    const size_t a = std::min(size_t(at), in - 1), b = std::min(a + 1, in - 1);
    const float f = float(at - double(a));
    for (int c = 0; c < 2; ++c) {
      const float v = pcm[c][a] + (pcm[c][b] - pcm[c][a]) * f;
      sound[i * 2 + c] = int16_t(std::clamp(v, -1.0f, 1.0f) * 32767.0f);
    }
  }
  return !sound.empty();
}

bool LoadIcon(const Bytes& png, Icon* out) {
  int w = 0, h = 0, n = 0;
  if (!stbi_info_from_memory(png.data(), int(png.size()), &w, &h, &n) ||
      w > 1024 || h > 1024) {
    return false;
  }
  uint8_t* pixels =
      stbi_load_from_memory(png.data(), int(png.size()), &w, &h, &n, 4);
  if (!pixels) return false;
  out->width = w;
  out->height = h;
  out->rgba.assign(pixels, pixels + size_t(w) * h * 4);
  stbi_image_free(pixels);
  return true;
}

// Cuts the transparent margins off, down to a centred square.
void Trim(Icon* image) {
  const int w = image->width, h = image->height;
  int margin = std::min(w, h) / 2;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      if (image->rgba[(size_t(y) * w + x) * 4 + 3] > 64) {
        margin = std::min({margin, x, y, w - 1 - x, h - 1 - y});
      }
    }
  }
  const int cw = w - 2 * margin, ch = h - 2 * margin;
  if (!margin || cw < 1 || ch < 1) return;
  Icon cut{cw, ch, std::vector<uint8_t>(size_t(cw) * ch * 4)};
  for (int y = 0; y < ch; ++y) {
    memcpy(&cut.rgba[size_t(y) * cw * 4],
           &image->rgba[(size_t(y + margin) * w + margin) * 4], size_t(cw) * 4);
  }
  *image = std::move(cut);
}

// Takes the console's files out of the update into |to|.
bool Extract(const fs::path& from, const fs::path& to) {
  std::error_code ec;
  fs::path package = from / kUpdatePackage;
  const bool unzip = !fs::exists(package, ec);
  if (unzip) {
    Bytes data;
    if (!UnzipPackage(from / kUpdateZip, &data)) return false;
    fs::create_directories(to, ec);
    package = to / "update.tmp";
    if (!Write(package, data)) return false;
  }
  Bytes xex, sound_file, icon_file, logo_file;
  XexImage xam;
  const bool ok = ReadPackageFile(package, "$flash_xam.xex", &xex) &&
                  xam.Load(xex) &&
                  xam.GetFile("skin", "NotifyPopup.xma", &sound_file) &&
                  xam.GetFile("xam", "Achievement.png", &icon_file) &&
                  xam.GetFile("xam", "xenonLogo.png", &logo_file);
  if (unzip) fs::remove(package, ec);
  if (!ok) return false;
  fs::create_directories(to, ec);
  return Write(to / "NotifyPopup.xma", sound_file) &&
         Write(to / "icon.png", icon_file) &&
         Write(to / "logo.png", logo_file);
}

}  // namespace

void Load(const fs::path& xenia_system_dir,
          void (*log)(enum retro_log_level, const char*, ...)) {
  position = -1;
  if (!sound.empty() && !icon.rgba.empty()) return;
  const fs::path folder = xenia_system_dir / "achievement";
  std::error_code ec;
  const bool have_sound = fs::exists(folder / "popup.wav", ec) ||
                          fs::exists(folder / "NotifyPopup.xma", ec);
  const bool have_icon = fs::exists(folder / "icon.png", ec);
  if (!have_sound && !have_icon &&
      (fs::exists(xenia_system_dir / kUpdatePackage, ec) ||
       fs::exists(xenia_system_dir / kUpdateZip, ec))) {
    if (Extract(xenia_system_dir, folder)) {
      log(RETRO_LOG_INFO,
          "Achievement popups: took the console's sound and icon out of the "
          "system update\n");
    } else {
      log(RETRO_LOG_WARN,
          "Achievement popups: the system update in system/xenia is not the "
          "17559 one, or is damaged\n");
    }
  }
  Bytes data;
  const bool got_sound =
      (ReadAll(folder / "popup.wav", 8 << 20, &data) && LoadSound(data)) ||
      (ReadAll(folder / "NotifyPopup.xma", kMaxFileSize, &data) &&
       LoadSound(data));
  const bool got_icon =
      ReadAll(folder / "icon.png", kMaxFileSize, &data) && LoadIcon(data, &icon);
  if (ReadAll(folder / "logo.png", kMaxFileSize, &data)) {
    if (LoadIcon(data, &logo)) Trim(&logo);
  }
  log(RETRO_LOG_INFO, "Achievement popups: sound %s, icon %s\n",
      got_sound ? "loaded" : "none", got_icon ? "loaded" : "built in");
}

const Icon& AchievementIcon() { return icon; }

const Icon& Logo() { return logo; }

void PlaySound() {
  if (!sound.empty()) position = 0;
}

bool Mix(int16_t* samples, size_t frames) {
  const int64_t at = position;
  if (at < 0) return false;
  const size_t total = sound.size() / 2;
  const size_t count = std::min(frames, total - size_t(at));
  for (size_t i = 0; i < count * 2; ++i) {
    samples[i] = int16_t(std::clamp(
        int(samples[i]) + int(sound[size_t(at) * 2 + i]), -32768, 32767));
  }
  position = size_t(at) + count >= total ? -1 : at + int64_t(count);
  return true;
}

}  // namespace libretro_x360_popup
}  // namespace xe
