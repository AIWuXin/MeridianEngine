# Verify that a saved agreement can actually narrow a replay, including
# live traffic and a duplicate closure. Use a fresh checkpoint per run.
string(RANDOM LENGTH 24 ALPHABET 0123456789abcdef token)
set(snapshot "${CMAKE_CURRENT_BINARY_DIR}/meridian-replay-${token}.bin")
execute_process(COMMAND "${REPLAY}" 600000 4 1 0 99 8 37 2 --export "${snapshot}"
    RESULT_VARIABLE exported OUTPUT_VARIABLE first)
if(NOT "${exported}" STREQUAL "0" OR NOT first MATCHES "steps=99 .*differences=0 result=PASS")
    message(FATAL_ERROR "Failed to export the agreed boundary: ${first}")
endif()
if(WINDOW_TRIAL)
    set(extra --temporal 253671 128)
endif()
execute_process(COMMAND "${REPLAY}" 600000 8 1 3 110 4 293 6 --from "${snapshot}" 1 ${extra} ${RESTART_MODE}
    RESULT_VARIABLE resumed OUTPUT_VARIABLE second)
file(REMOVE "${snapshot}")
if(NOT "${resumed}" STREQUAL "0" OR NOT second MATCHES "replay_from=99 interval=1"
    OR NOT second MATCHES "steps=11 .*snapshots=13 .*reads=1 .*differences=0 result=PASS")
    message(FATAL_ERROR "Replay did not narrow to steps 99 through 109: ${second}")
endif()
message(STATUS "${second}")
if(RESTART_MODE AND NOT second MATCHES "runtime_steps=11 runtime_boundary=110 .*system_50=11")
    message(FATAL_ERROR "Restart bypassed registered systems")
endif()
