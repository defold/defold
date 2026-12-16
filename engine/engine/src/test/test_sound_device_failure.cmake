# A missing output device should cause one startup failure and no per-play errors.
execute_process(
  COMMAND "${ENGINE}"
    "--config=resource.uri=file:${CONTENT_ROOT}"
    --config=bootstrap.main_collection=/sound_device_failure/main.collectionc
    --config=bootstrap.debug_init_script=
    --config=sound.max_sound_instances=1
    "${CONTENT_ROOT}/game.projectc"
  RESULT_VARIABLE _result
  OUTPUT_VARIABLE _stdout
  ERROR_VARIABLE _stderr
  TIMEOUT 30)
set(_log "${_stdout}\n${_stderr}")
if(NOT "${_result}" STREQUAL "0" OR NOT _log MATCHES "Failed to open sound device 'default': RESULT_DEVICE_NOT_FOUND"
   OR _log MATCHES "ERROR:(GAMESYS|SCRIPT):")
  message(FATAL_ERROR "Sound device failure test failed (${_result})\n${_log}")
endif()
