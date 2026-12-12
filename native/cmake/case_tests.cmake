# Read by ctest itself, each time it runs (CMakeLists.txt, kp_case_tests: each test program whose cases have names,
# tests/cases.h, calls this). It asks the program for its cases (--list) and gives each an entry, NAME.CASE, the
# program run with that case alone: the program's own table is the only list there is.
function(kp_case_entries name program)
  execute_process(COMMAND ${program} --list OUTPUT_VARIABLE cases RESULT_VARIABLE listed)
  if(NOT listed EQUAL 0)
    add_test(${name}.list ${program} --list)  # not built, or --list fails: an entry that fails and says so
    return()
  endif()
  string(REGEX MATCHALL "[^\n]+" cases "${cases}")
  foreach(case IN LISTS cases)
    add_test(${name}.${case} ${program} ${case})
  endforeach()
endfunction()
