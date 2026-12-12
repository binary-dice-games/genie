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
    # .wasm + .data. The demo project is packaged into the virtual filesystem
    # at /project (MEMFS).
    target_compile_definitions(genie PRIVATE GENIE_DEFAULT_PROJECT="/project")
    set_target_properties(genie PROPERTIES SUFFIX ".html")
    set(genie_wasm_shell ${CMAKE_CURRENT_SOURCE_DIR}/wasm/shell.html)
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
        "-sEXPORTED_RUNTIME_METHODS=['callMain']"
        --shell-file ${genie_wasm_shell}
    )
    if(GENIE_PLAYER_ONLY)
      # The player ships one project, normally a build (genie --build):
      # genie.project, packages/ and resources/.
      set(GENIE_WASM_PROJECT "${CMAKE_SOURCE_DIR}/projects/demo/build" CACHE PATH
          "Project directory packaged into the WebAssembly player")
      if(NOT EXISTS "${GENIE_WASM_PROJECT}/genie.project")
        message(FATAL_ERROR
            "GENIE_WASM_PROJECT=${GENIE_WASM_PROJECT} has no genie.project. Build "
            "the project first (genie --project=projects/demo --build) or point "
            "GENIE_WASM_PROJECT at another one.")
      endif()
      target_link_options(genie PRIVATE "--preload-file=${GENIE_WASM_PROJECT}@/project")
      # Relink when the project's content changes.
      file(GLOB_RECURSE genie_wasm_content CONFIGURE_DEPENDS "${GENIE_WASM_PROJECT}/*")
      set_property(TARGET genie APPEND PROPERTY LINK_DEPENDS ${genie_wasm_content})
    else()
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
  elseif(NOT GENIE_PLAYER_ONLY)
    # The project opened without --project, and the baker --rebake runs,
    # regardless of the process's working directory.
    target_compile_definitions(genie PRIVATE
      GENIE_DEFAULT_PROJECT="${CMAKE_SOURCE_DIR}/projects/demo"
      GENIE_ASSET_PROCESSOR="$<TARGET_FILE:genie_asset_processor>")
  endif()
endif()
