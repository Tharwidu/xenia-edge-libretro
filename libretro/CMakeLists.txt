# xenia-libretro: the libretro core, a shared library wrapping the emulator
# with a headless UI (no wx/GTK). Enabled via -DXENIA_BUILD_LIBRETRO=ON, which
# also swaps the xam UI implementations for stubs and strips wx from xenia-ui.

add_library(xenia-libretro SHARED
  libretro.cpp
  libretro_audio_driver.cc
  libretro_disc.cc
  libretro_disc_install.cc
  libretro_headless_stubs.cc
  libretro_hid.cc
  libretro_keyboard.cc
  libretro_toast.cc
  libretro_x360_popup.cc
  libretro_vk_presenter.cc
)
set_target_properties(xenia-libretro PROPERTIES
  OUTPUT_NAME "xenia_edge_libretro"
  PREFIX ""
)

target_include_directories(xenia-libretro PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${PROJECT_SOURCE_DIR}/third_party/Vulkan-Headers/include
  ${PROJECT_SOURCE_DIR}/third_party/ffmpeg-xenia
  ${PROJECT_SOURCE_DIR}/third_party/FFmpeg
  # embedded_font.h
  ${PROJECT_BINARY_DIR}/src/xenia/ui
)

target_link_libraries(xenia-libretro PRIVATE
  xenia-apu
  xenia-apu-nop
  xenia-apu-sdl
  xenia-base
  xenia-core
  xenia-cpu
  xenia-gpu
  xenia-gpu-null
  xenia-gpu-vulkan
  xenia-helper-sdl
  xenia-hid
  xenia-hid-nop
  xenia-kernel
  xenia-net
  xenia-patcher
  xenia-ui
  xenia-ui-vulkan
  xenia-vfs
  capstone
  fmt
  glslang-spirv
  imgui
  libavcodec
  libavutil
  mspack
  snappy
  zlib-ng
  xxhash
)

if(XE_TARGET_X86_64)
  target_link_libraries(xenia-libretro PRIVATE xenia-cpu-backend-x64)
endif()

if(WIN32)
  target_link_libraries(xenia-libretro PRIVATE
    dxgi vulkan-1 winmm)
  if(DEFINED ENV{VULKAN_SDK})
    target_include_directories(xenia-libretro PRIVATE "$ENV{VULKAN_SDK}/Include")
    target_link_directories(xenia-libretro PRIVATE "$ENV{VULKAN_SDK}/Lib")
  endif()
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # The libretro VK presenter calls Vulkan entry points directly; xenia itself
  # only loads Vulkan dynamically.
  target_link_libraries(xenia-libretro PRIVATE vulkan)
  # $ORIGIN lets a libSDL3.so.0 shipped next to the core resolve when the
  # frontend dlopens the core from its cores directory (SDL3 is deliberately
  # a shared library on Linux; see third_party/CMakeLists.txt).
  set_target_properties(xenia-libretro PROPERTIES BUILD_RPATH "$ORIGIN")
  # Static libs resolve circular deps via a link group, mirroring the
  # executable flags set in the top-level CMakeLists. --no-undefined makes
  # missing symbols fail the link instead of surfacing at dlopen time.
  target_link_options(xenia-libretro PRIVATE -Wl,--start-group -Wl,--no-undefined)
  # Export only retro_*. Without this the core exported ~14,900 symbols,
  # including a whole statically-linked ffmpeg, and the frontend's own
  # libavcodec preempted our calls - which segfaulted the XMA decoder the first
  # time this core was ever loaded into RetroArch. See libretro/libretro.version.
  target_link_options(xenia-libretro PRIVATE
    "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/libretro.version")
  # Relink whenever the script changes; CMake does not track it as a source.
  set_property(TARGET xenia-libretro APPEND PROPERTY
    LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/libretro.version")
endif()

xe_target_defaults(xenia-libretro)
