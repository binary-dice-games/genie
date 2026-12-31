# MIT License © 2026 Binary Dice Games
#
# Install rules and the release archive of the genie engine
# (docs/releases.md). `cmake --install` and `cpack` lay the engine out flat,
# the way app/install_layout.hpp looks for its files beside the executable:
#
#   genie-<version>-<platform>/
#     genie[.exe]                    the editor and player
#     genie_asset_processor[.exe]    the asset baker the editor runs
#     *.dll                          Windows: runtime libraries
#     resources/sketch/              built-in sketch symbols and fonts
#     projects/demo/                 the demo project, sources and baked
#     tools/pack_project.py          packs a built game for the browser
#     tools/serve.py                 serves the browser player locally
#     tools/import/                  the importers the asset baker runs
#     licenses/                      third-party licenses
#     README.md, LICENSE
#
# Configure a release with -DGENIE_RELOCATABLE=ON so no build-tree path is
# compiled in; the archive is genie-<version>-<platform>.tar.gz (Linux) or
# .zip (Windows), from `cpack --config <build>/CPackConfig.cmake`.

set(genie_release_dest .)

install(TARGETS genie RUNTIME DESTINATION ${genie_release_dest})
if(TARGET genie_asset_processor)
  install(TARGETS genie_asset_processor RUNTIME DESTINATION ${genie_release_dest})
endif()
install(DIRECTORY ${CMAKE_SOURCE_DIR}/resources/sketch DESTINATION resources)

if(NOT GENIE_PLAYER_ONLY)
  # Baked by genie_demo_assets during the build; shipping resources/ (with
  # the baker's cache) lets it open without a rebake, so without glslc.
  install(FILES ${CMAKE_SOURCE_DIR}/projects/demo/genie.project DESTINATION projects/demo)
  install(DIRECTORY ${CMAKE_SOURCE_DIR}/projects/demo/assets ${CMAKE_SOURCE_DIR}/projects/demo/resources
      DESTINATION projects/demo)
endif()

install(FILES ${CMAKE_SOURCE_DIR}/tools/wasm/pack_project.py ${CMAKE_SOURCE_DIR}/tools/wasm/serve.py
    DESTINATION tools)
if(NOT GENIE_PLAYER_ONLY)
  # Found beside genie_asset_processor (find_importers_dir()).
  install(FILES ${CMAKE_SOURCE_DIR}/tools/import/importers.json ${CMAKE_SOURCE_DIR}/tools/import/import_request.py
      ${CMAKE_SOURCE_DIR}/tools/import/aseprite_import.py ${CMAKE_SOURCE_DIR}/tools/import/glb_import.py
      ${CMAKE_SOURCE_DIR}/tools/import/tmx_import.py ${CMAKE_SOURCE_DIR}/tools/import/sheet_import.py
      ${CMAKE_SOURCE_DIR}/tools/import/sprite_assets.py
      DESTINATION tools/import)
endif()
install(FILES ${CMAKE_SOURCE_DIR}/packaging/README.md ${CMAKE_SOURCE_DIR}/LICENSE DESTINATION ${genie_release_dest})

# Every bundled library's license, from the submodules' top-level files.
file(GLOB genie_release_deps LIST_DIRECTORIES true
    ${CMAKE_SOURCE_DIR}/extern/*
    ${CMAKE_SOURCE_DIR}/extern/wish/extern/*
    ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison/extern/*)
foreach(dep IN LISTS genie_release_deps)
  get_filename_component(dep_name ${dep} NAME)
  if(NOT IS_DIRECTORY ${dep} OR dep_name STREQUAL "googletest")
    continue()
  endif()
  file(GLOB dep_licenses LIST_DIRECTORIES false
      ${dep}/LICENSE* ${dep}/License* ${dep}/COPYING* ${dep}/UNLICENSE* ${dep}/NOTICE*)
  if(dep_licenses)
    install(FILES ${dep_licenses} DESTINATION licenses/${dep_name})
  endif()
endforeach()

if(WIN32)
  # DLLs genie links (CMake 3.21+), and the MSVC runtime, so the archive
  # runs without the Visual C++ redistributable (Windows 10+ has the UCRT).
  if(NOT CMAKE_VERSION VERSION_LESS 3.21)
    install(FILES $<TARGET_RUNTIME_DLLS:genie> DESTINATION ${genie_release_dest})
  endif()
  set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION ${genie_release_dest})
  include(InstallRequiredSystemLibraries)
endif()

# ── The archive ──────────────────────────────────────────────────────────────

# <os>-<arch>: linux-x86_64, linux-arm64, windows-x86_64.
string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" genie_release_arch)
if(genie_release_arch MATCHES "^(amd64|x64|x86_64)$")
  set(genie_release_arch x86_64)
elseif(genie_release_arch MATCHES "^(aarch64|arm64)$")
  set(genie_release_arch arm64)
endif()
string(TOLOWER "${CMAKE_SYSTEM_NAME}" genie_release_os)
set(GENIE_RELEASE_PLATFORM "${genie_release_os}-${genie_release_arch}" CACHE STRING
    "Platform part of the release archive's name")
set(GENIE_RELEASE_VERSION "${PROJECT_VERSION}" CACHE STRING
    "Version part of the release archive's name (a release tag's version)")

set(CPACK_PACKAGE_NAME genie)
set(CPACK_PACKAGE_VENDOR "Binary Dice Games")
set(CPACK_PACKAGE_VERSION ${GENIE_RELEASE_VERSION})
set(CPACK_PACKAGE_FILE_NAME genie-${GENIE_RELEASE_VERSION}-${GENIE_RELEASE_PLATFORM})
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "genie 2D game engine: editor and player")
set(CPACK_RESOURCE_FILE_LICENSE ${CMAKE_SOURCE_DIR}/LICENSE)
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)
set(CPACK_PACKAGE_DIRECTORY ${CMAKE_BINARY_DIR}/dist)
if(WIN32)
  set(CPACK_GENERATOR ZIP)
else()
  set(CPACK_GENERATOR TGZ)
endif()
include(CPack)
