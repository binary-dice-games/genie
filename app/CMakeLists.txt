# genie app -- genie's equivalent of a single-binary wish app: a
# genie::server (renderer + engine state) and a genie::client (app_client:
# opens a project's scene in the editor or the game view) in one process, connected through
# an in-memory bison RMI transport. The renderer is chosen at runtime via
# --renderer (see main.cpp's make_renderer()).
if(WISH_ENABLE_SDL3 OR WISH_ENABLE_WEB)
  # The app's own halves (spec/26_genie_app_and_demos/DESIGN.md section 3):
  # options parsing/precedence (needs genie::config and genie::project, so
  # genie_core) and the content-free client (client only, like any wish
  # client). Libraries so tests drive them without main().
  add_library(genie_app_options STATIC
      app_options.hpp
      app_options.cpp
      install_layout.hpp
      install_layout.cpp
  )
  target_include_directories(genie_app_options PUBLIC ${CMAKE_SOURCE_DIR})
  target_link_libraries(genie_app_options PUBLIC genie_core gflags)
  set_target_properties(genie_app_options PROPERTIES FOLDER app)

  add_library(genie_app_client STATIC
      app_client.hpp
      app_client.cpp
  )
  target_include_directories(genie_app_client PUBLIC ${CMAKE_SOURCE_DIR})
  target_link_libraries(genie_app_client PUBLIC genie_client)
  set_target_properties(genie_app_client PROPERTIES FOLDER app)

  add_executable(genie main.cpp)
  if(WIN32)
    # The executable's own icon (Explorer, the taskbar); running windows also
    # set it themselves (src/render/window_icon.hpp).
    enable_language(RC)
    target_sources(genie PRIVATE genie.rc)
  endif()
  target_include_directories(genie PRIVATE
      ${CMAKE_SOURCE_DIR}
      ${CMAKE_SOURCE_DIR}/extern/wish/src
      ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison
  )
  target_link_libraries(genie PRIVATE genie_server genie_app_options genie_app_client genie_extensions gflags)
  target_compile_definitions(genie PRIVATE GENIE_VERSION_STRING="${PROJECT_VERSION}")
  set_target_properties(genie PROPERTIES FOLDER app)
  # Keeps the demo project baked before genie can be run
  # (spec/13_asset_toolchains/DESIGN.md) -- see the top-level CMakeLists.txt's
  # genie_demo_assets target.
  if(NOT GENIE_PLAYER_ONLY)
    add_dependencies(genie genie_demo_assets)
  endif()
  if(EMSCRIPTEN)
    # Browser build (spec/20_webassembly/DESIGN.md): genie.html + .js +
    # .wasm. The project is read from /project (MEMFS): the player's page
    # fills it from a data file made by tools/wasm/pack_project.py, the full
    # build preloads the demo (genie.data).
    target_compile_definitions(genie PRIVATE GENIE_DEFAULT_PROJECT="/project")
    set_target_properties(genie PROPERTIES SUFFIX ".html")
    # The data file the page loads without ?package= (none for the full build).
    set(GENIE_WASM_DEFAULT_PACKAGE "")
    if(GENIE_PLAYER_ONLY)
      set(GENIE_WASM_DEFAULT_PACKAGE demo.data)
    endif()
    set(genie_wasm_shell ${CMAKE_CURRENT_BINARY_DIR}/wasm/shell.html)
    configure_file(wasm/shell.html ${genie_wasm_shell} @ONLY)
    # Beside genie.html: adds COOP/COEP on hosts that cannot (GitHub Pages).
    configure_file(wasm/coi-serviceworker.js ${CMAKE_CURRENT_BINARY_DIR}/coi-serviceworker.js COPYONLY)
    set(GENIE_WASM_PTHREAD_POOL_SIZE 32 CACHE STRING
        "Web Workers preallocated for pthreads (must cover every thread started before the first frame)")
    target_link_options(genie PRIVATE
        -pthread
        -fwasm-exceptions
        -sUSE_WEBGL2=1
        -sMIN_WEBGL_VERSION=2
        -sMAX_WEBGL_VERSION=2
        -sFULL_ES3=1
        -sGL_ENABLE_GET_PROC_ADDRESS=1
        -sALLOW_MEMORY_GROWTH=1
        -sINITIAL_MEMORY=268435456
        -sSTACK_SIZE=1048576
        -sDEFAULT_PTHREAD_STACK_SIZE=1048576
        -sPTHREAD_POOL_SIZE=${GENIE_WASM_PTHREAD_POOL_SIZE}
        -sEXIT_RUNTIME=0
        -lidbfs.js
        -sENVIRONMENT=web,worker
        -sFORCE_FILESYSTEM=1
        "-sEXPORTED_RUNTIME_METHODS=['callMain','FS_createPath','FS_createDataFile','addRunDependency','removeRunDependency']"
        --shell-file ${genie_wasm_shell}
    )
    if(NOT GENIE_PLAYER_ONLY)
      target_link_options(genie PRIVATE
          "--preload-file=${CMAKE_SOURCE_DIR}/projects/demo/genie.project@/project/genie.project"
          "--preload-file=${CMAKE_SOURCE_DIR}/projects/demo/resources@/project/resources")
    endif()
    if(GENIE_WASM_RELEASE)
      target_link_options(genie PRIVATE -flto --closure=1)
    else()
      target_link_options(genie PRIVATE -sASSERTIONS=1)
    endif()
    set_property(TARGET genie APPEND PROPERTY LINK_DEPENDS ${genie_wasm_shell})
  elseif(NOT GENIE_PLAYER_ONLY AND NOT GENIE_RELOCATABLE)
    # The project opened without --project, and the baker --rebake runs,
    # regardless of the process's working directory. A relocatable release
    # finds both beside the executable instead (app/install_layout.hpp).
    target_compile_definitions(genie PRIVATE
      GENIE_DEFAULT_PROJECT="${CMAKE_SOURCE_DIR}/projects/demo"
      GENIE_ASSET_PROCESSOR="$<TARGET_FILE:genie_asset_processor>")
  endif()
endif()
