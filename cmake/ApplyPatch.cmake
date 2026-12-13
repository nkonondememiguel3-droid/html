# Applies PATCH to the current directory (a git checkout) unless it is
# already applied, so re-running the step is harmless.
#   cmake -DPATCH=<file> -P ApplyPatch.cmake
find_package(Git REQUIRED QUIET)
set(opts --ignore-whitespace --whitespace=nowarn)
execute_process(COMMAND ${GIT_EXECUTABLE} apply ${opts} --reverse --check ${PATCH}
  RESULT_VARIABLE applied OUTPUT_QUIET ERROR_QUIET)
if(applied EQUAL 0)
  return()
endif()
execute_process(COMMAND ${GIT_EXECUTABLE} apply ${opts} ${PATCH}
  RESULT_VARIABLE failed)
if(NOT failed EQUAL 0)
  message(FATAL_ERROR "could not apply ${PATCH}")
endif()
