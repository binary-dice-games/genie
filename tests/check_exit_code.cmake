# Runs CMD (a ;-list) and fails unless it exits with EXPECTED and, when
# OUTPUT_MATCH is set, prints a line matching it. Used by tests/CMakeLists.txt
# for the genie app's exit-code tests.
execute_process(COMMAND ${CMD} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 60)
if(NOT "${rc}" STREQUAL "${EXPECTED}")
  message(FATAL_ERROR "expected exit code ${EXPECTED}, got ${rc}\nstdout: ${out}\nstderr: ${err}")
endif()
if(DEFINED OUTPUT_MATCH AND NOT out MATCHES "${OUTPUT_MATCH}")
  message(FATAL_ERROR "output does not match '${OUTPUT_MATCH}':\n${out}")
endif()
