# Discovery and generation of cmake/Extensions.cmake on a throwaway tree.
include("${SOURCE_DIR}/cmake/Extensions.cmake")

function(expect actual expected what)
  if(NOT "${actual}" STREQUAL "${expected}")
    message(FATAL_ERROR "${what}: got '${actual}', expected '${expected}'")
  endif()
endfunction()

set(projects "${WORK_DIR}/projects")
file(REMOVE_RECURSE "${WORK_DIR}")
file(WRITE "${projects}/2d-Game/genie.project" "{}")
file(WRITE "${projects}/2d-Game/src/deep/a.cpp" "")
file(WRITE "${projects}/alpha/genie.project" "{}")
file(WRITE "${projects}/alpha/src/a.cpp" "")
file(WRITE "${projects}/no_src/genie.project" "{}")
file(WRITE "${projects}/headers_only/genie.project" "{}")
file(WRITE "${projects}/headers_only/src/a.hpp" "")
file(WRITE "${projects}/no_manifest/src/a.cpp" "")

genie_find_extensions("${projects}" "" found)
expect("${found}" "${projects}/2d-Game;${projects}/alpha" "discovery")
genie_find_extensions("${projects}" "alpha" found)
expect("${found}" "${projects}/2d-Game" "disabled")
genie_extension_id("2d-Game" id)
expect("${id}" "2d_game" "id")

genie_write_install_source("${WORK_DIR}/install.cpp" "${found}")
file(READ "${WORK_DIR}/install.cpp" source)
if(NOT source MATCHES "genie_extension_create_2d_game\\(\\)\\)")
  message(FATAL_ERROR "generated source does not install 2d_game:\n${source}")
endif()
genie_write_install_source("${WORK_DIR}/empty.cpp" "")
file(READ "${WORK_DIR}/empty.cpp" source)
if(NOT source MATCHES "void install_extensions")
  message(FATAL_ERROR "no install_extensions() without extensions")
endif()

# Colliding ids fail (run in a child so the failure can be observed).
file(WRITE "${projects}/2d_game/genie.project" "{}")
file(WRITE "${projects}/2d_game/src/a.cpp" "")
file(WRITE "${WORK_DIR}/collide.cmake"
    "include(\"${SOURCE_DIR}/cmake/Extensions.cmake\")\ngenie_find_extensions(\"${projects}\" \"\" found)\n")
execute_process(COMMAND ${CMAKE_COMMAND} -P "${WORK_DIR}/collide.cmake"
    RESULT_VARIABLE result ERROR_VARIABLE error OUTPUT_QUIET)
if(result EQUAL 0 OR NOT error MATCHES "id")
  message(FATAL_ERROR "colliding ids did not fail: ${result} ${error}")
endif()
