# roundtrip regression: generate test maps with mktestmap, load them back
if(NOT DEFINED TOOL_DIR OR NOT DEFINED TEST_DIR OR NOT DEFINED CMAKE_SOURCE_DIR)
  message(FATAL_ERROR "run via ctest roundtrip target")
endif()

find_program(TOOL mktestmap HINTS ${TOOL_DIR} REQUIRED)
find_program(TEST xs_load_test HINTS ${TEST_DIR} REQUIRED)

set(out_dir ${CMAKE_BINARY_DIR}/test_data)
file(MAKE_DIRECTORY ${out_dir})

execute_process(COMMAND ${TOOL} ${out_dir}
  RESULT_VARIABLE r1 OUTPUT_VARIABLE o1)
if(NOT r1 EQUAL 0)
  message(FATAL_ERROR "mktestmap failed: ${r1} ${o1}")
endif()

execute_process(COMMAND ${TEST} ${out_dir}/testroom_v20.bsp
  RESULT_VARIABLE r2 OUTPUT_VARIABLE o2 ERROR_VARIABLE e2)
message("${o2}${e2}")
if(NOT r2 EQUAL 0)
  message(FATAL_ERROR "load_test failed: ${r2}")
endif()

message(STATUS "roundtrip OK")
