# MIT License © 2026 Binary Dice Games
#
# Ogg, Vorbis and Theora: the decoders of video (spec/16_video/DESIGN.md) and
# of Ogg Vorbis sounds (spec/10_audio/DESIGN.md), vendored as git submodules
# and built on every platform, the browser included.
#
#   Ogg::ogg         extern/ogg, upstream CMake
#   Vorbis::vorbis   extern/vorbis, upstream CMake (uses the Ogg::ogg target)
#   Vorbis::vorbisenc   (tests only)
#   Vorbis::vorbisfile  sounds, through extern/miniaudio's miniaudio_libvorbis
#   genie_theora     extern/theora: no upstream CMake (autotools only), so its
#                    lib/ sources are listed here. Decoder and encoder in one
#                    static library -- the linker only pulls the encoder's
#                    objects into the tests that use it. Portable C only: the
#                    x86/ARM assembly paths (OC_X86_ASM, OC_ARM_ASM) stay off.

set(genie_saved_build_testing ${BUILD_TESTING})
set(genie_saved_build_shared ${BUILD_SHARED_LIBS})
set(BUILD_TESTING OFF)
set(BUILD_SHARED_LIBS OFF)
set(INSTALL_DOCS OFF CACHE BOOL "" FORCE)
set(INSTALL_PKG_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
set(INSTALL_CMAKE_PACKAGE_MODULE OFF CACHE BOOL "" FORCE)

add_subdirectory(extern/ogg EXCLUDE_FROM_ALL)
add_subdirectory(extern/vorbis EXCLUDE_FROM_ALL)

set(BUILD_TESTING ${genie_saved_build_testing})
set(BUILD_SHARED_LIBS ${genie_saved_build_shared})

foreach(xiph_target ogg vorbis vorbisenc vorbisfile)
  set_target_properties(${xiph_target} PROPERTIES FOLDER extern POSITION_INDEPENDENT_CODE ON)
endforeach()

set(genie_theora_dir ${CMAKE_SOURCE_DIR}/extern/theora/lib)
add_library(genie_theora STATIC
  # Shared and decoder sources (lib/Makefile.am: decoder_sources).
  ${genie_theora_dir}/apiwrapper.c
  ${genie_theora_dir}/bitpack.c
  ${genie_theora_dir}/decapiwrapper.c
  ${genie_theora_dir}/decinfo.c
  ${genie_theora_dir}/decode.c
  ${genie_theora_dir}/dequant.c
  ${genie_theora_dir}/fragment.c
  ${genie_theora_dir}/huffdec.c
  ${genie_theora_dir}/idct.c
  ${genie_theora_dir}/info.c
  ${genie_theora_dir}/internal.c
  ${genie_theora_dir}/quant.c
  ${genie_theora_dir}/state.c
  # Encoder-only sources (lib/Makefile.am: encoder_uniq_sources).
  ${genie_theora_dir}/analyze.c
  ${genie_theora_dir}/fdct.c
  ${genie_theora_dir}/encfrag.c
  ${genie_theora_dir}/encapiwrapper.c
  ${genie_theora_dir}/encinfo.c
  ${genie_theora_dir}/encode.c
  ${genie_theora_dir}/enquant.c
  ${genie_theora_dir}/huffenc.c
  ${genie_theora_dir}/mathops.c
  ${genie_theora_dir}/mcenc.c
  ${genie_theora_dir}/rate.c
  ${genie_theora_dir}/tokenize.c)
target_include_directories(genie_theora PUBLIC ${CMAKE_SOURCE_DIR}/extern/theora/include)
target_link_libraries(genie_theora PUBLIC Ogg::ogg)
set_target_properties(genie_theora PROPERTIES FOLDER extern POSITION_INDEPENDENT_CODE ON C_STANDARD 99)
if(MSVC)
  # Upstream C relies on implicit narrowing conversions throughout.
  target_compile_options(genie_theora PRIVATE /wd4244 /wd4267 /wd4018 /wd4554 /wd4334)
else()
  target_compile_options(genie_theora PRIVATE -w)
endif()
