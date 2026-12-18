# Copy the projects so test exports never modify the examples.
# Each run uses a fresh directory so stale assets cannot mask missing files.
string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef run_id)
set(WORK "${WORK}/${run_id}")
file(MAKE_DIRECTORY "${WORK}")
foreach(template platformer2d firstperson3d)
  set(project "${WORK}/${template}")
  set(output "${WORK}/${template}-export")
  file(COPY "${SOURCE}/${template}/" DESTINATION "${project}")
  execute_process(COMMAND "${EXPORTER}" --project "${project}" --out "${output}" --player "${PLAYER}"
    RESULT_VARIABLE exported OUTPUT_VARIABLE log ERROR_VARIABLE err)
  if(NOT exported EQUAL 0)
    message(FATAL_ERROR "${template} export failed: ${log} ${err}")
  endif()
  execute_process(COMMAND "${PLAYER}" --export "${output}" --headless 10
    RESULT_VARIABLE played OUTPUT_VARIABLE log ERROR_VARIABLE err)
  if(NOT played EQUAL 0)
    message(FATAL_ERROR "${template} playback failed: ${log} ${err}")
  endif()
endforeach()
