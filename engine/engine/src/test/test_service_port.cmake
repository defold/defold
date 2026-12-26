# The editor must receive exactly one port announcement even when INFO is filtered.
set(ENV{DM_SERVICE_PORT} "dynamic")
foreach(_level IN ITEMS 2 5)
  execute_process(
    COMMAND "${ENGINE}"
      "--config=resource.uri=file:${CONTENT_ROOT}"
      --config=bootstrap.main_collection=/service/runtime.collectionc
      --config=bootstrap.debug_init_script=
      "--config=project.minimum_log_level=${_level}"
      --config=test.exit_on_init=1
      "${CONTENT_ROOT}/game.projectc"
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _stdout
    ERROR_VARIABLE _stderr
    TIMEOUT 30)
  set(_log "${_stdout}\n${_stderr}")
  string(REGEX MATCHALL "ENGINE: Engine service started on port [1-9][0-9]*" _ports "${_log}")
  list(LENGTH _ports _count)
  if(NOT "${_result}" STREQUAL "0" OR NOT _count EQUAL 1)
    message(FATAL_ERROR "Service port discovery failed at log level ${_level} (${_result})\n${_log}")
  endif()
endforeach()
