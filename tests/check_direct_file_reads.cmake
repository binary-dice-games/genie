# MIT License © 2026 Binary Dice Games
# Fails when a session-content reader opens a file directly instead of
# through genie's vfs (spec/36_asset_packages PLAN step 1): packaged players
# have no loose files, so such a read works in the editor and fails in a
# shipped game.
#
# Usage: cmake -DSOURCE_DIR=<repo> -P check_direct_file_reads.cmake
#
# Allowed: files that read only what is never packaged -- engine config, the
# project manifest, toolchains and the editor (source assets), package and
# vfs internals themselves, persistent script storage, embedded resources.

cmake_minimum_required(VERSION 3.20)
set(PATTERN "std::ifstream|fopen\\(|stbi_load\\(|avformat_open_input\\(")
set(ALLOWED
  src/audio/audio_manager.cpp          # ma_sound_init_from_file goes through the ma_vfs adapter
  src/video/video_manager.cpp          # avformat_open_input over a vfs AVIOContext
  src/config/config.cpp                # --config file, outside the sandbox
  src/server/project.cpp               # genie.project manifest
  src/scripting/script_runtime.cpp     # persistent save storage, writable
  src/persistence/save_file.cpp        # save games: writable user directory, never packaged
  src/persistence/settings_store.cpp   # player settings: writable user directory, never packaged
  src/persistence/save_directory.cpp   # the project's .gitignore
  src/sketch/                          # pure library (no vfs); symbols read from roots on disk
  src/metadata/asset_info.cpp          # .info sidecars are editor-only
  src/editor/                          # editor works on loose files
  src/mcp/                             # editor tooling
  src/toolchains/                      # bake: source assets
  src/source_tree/                     # genie.project "folders" and source assets
  src/packaging/                       # package internals
  src/baked/baked_file.cpp             # read_file(): editor/MCP/toolchains; engine loaders decode vfs bytes
  src/perf/process_memory.cpp          # /proc/self/statm, not session content
)

file(GLOB_RECURSE sources RELATIVE "${SOURCE_DIR}" "${SOURCE_DIR}/src/*.cpp")
set(offenders "")
foreach(f IN LISTS sources)
  if(f MATCHES "/tests/")
    continue()
  endif()
  set(allowed FALSE)
  foreach(a IN LISTS ALLOWED)
    string(FIND "${f}" "${a}" pos)
    if(pos EQUAL 0)
      set(allowed TRUE)
    endif()
  endforeach()
  if(allowed)
    continue()
  endif()
  file(STRINGS "${SOURCE_DIR}/${f}" hits REGEX "${PATTERN}")
  foreach(h IN LISTS hits)
    string(STRIP "${h}" h)
    if(NOT h MATCHES "^//|^\\*|^/\\*")
      list(APPEND offenders "${f}: ${h}")
    endif()
  endforeach()
endforeach()
if(offenders)
  list(JOIN offenders "\n  " text)
  message(FATAL_ERROR "direct file reads in session-content readers (use vfs::open/read_all):\n  ${text}")
endif()
