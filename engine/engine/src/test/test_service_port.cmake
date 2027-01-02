# The editor must see the listener stop between the two starts on sys.reboot(),
# even when the project filters INFO. A normal exit must not signal a reboot.
set(ENV{DM_SERVICE_PORT} "dynamic")
foreach(_level IN ITEMS 2 5)
  execute_process(
    COMMAND "${ENGINE}"
      "--config=resource.uri=file:${CONTENT_ROOT}"
      --config=bootstrap.main_collection=/service/runtime.collectionc
      --config=bootstrap.debug_init_script=
      "--config=project.minimum_log_level=${_level}"
      "--config=test.reboot_project=${CONTENT_ROOT}/game.projectc"
      "${CONTENT_ROOT}/game.projectc"
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _stdout
    ERROR_VARIABLE _stderr
    TIMEOUT 30)
  set(_log "${_stdout}\n${_stderr}")
  set(_service_event "ENGINE: Engine service (started|stopping) on port [1-9][0-9]*")
  string(REGEX MATCHALL "${_service_event}" _events "${_log}")
  string(REGEX REPLACE "${_service_event}" "\\1" _events "${_events}")
  if(NOT "${_result}" STREQUAL "0" OR NOT "${_events}" STREQUAL "started;stopping;started")
    message(FATAL_ERROR "Service port discovery failed at log level ${_level} (${_result})\n${_log}")
  endif()
endforeach()
