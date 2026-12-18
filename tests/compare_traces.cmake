# runs trace_original and trace_refactored and fails if their output is different
# anywhere except the first line (that line only says which build it is)
# the ctest check "refactor_matches_original" calls this
execute_process(COMMAND ${A} OUTPUT_VARIABLE out_a RESULT_VARIABLE rc_a)
execute_process(COMMAND ${B} OUTPUT_VARIABLE out_b RESULT_VARIABLE rc_b)
if(NOT rc_a EQUAL 0 OR NOT rc_b EQUAL 0)
  message(FATAL_ERROR "a trace program failed to run (${rc_a}, ${rc_b})")
endif()
# drop the first line by position. i tried string(REGEX REPLACE "^...") first, but cmake
# keeps matching ^ at each new start and it deleted every line, so both traces came out
# empty and "matched" (the length check below is there to catch that)
string(FIND "${out_a}" "\n" nl_a)
string(FIND "${out_b}" "\n" nl_b)
math(EXPR start_a "${nl_a} + 1")
math(EXPR start_b "${nl_b} + 1")
string(SUBSTRING "${out_a}" ${start_a} -1 body_a)
string(SUBSTRING "${out_b}" ${start_b} -1 body_b)
file(WRITE ${OUT_DIR}/trace_original.txt "${out_a}")
file(WRITE ${OUT_DIR}/trace_refactored.txt "${out_b}")
string(LENGTH "${body_a}" len)
if(len LESS 1000)
  message(FATAL_ERROR "trace is suspiciously short (${len} chars), the scenarios didn't run")
endif()
if(NOT body_a STREQUAL body_b)
  message(FATAL_ERROR "refactored code behaves differently. Compare ${OUT_DIR}/trace_original.txt "
                      "and ${OUT_DIR}/trace_refactored.txt (for example: diff the two files)")
endif()
message(STATUS "identical traces, ${len} characters")
