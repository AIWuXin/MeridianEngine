# A process error alone must never count as a successful negative test.
execute_process(COMMAND "${REPLAY}" 600000 4 1 3 120 8 37 2 --drop-event --temporal 122599 128 --runtime
    RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT "${status}" STREQUAL "1"
   OR NOT err MATCHES "commit=[^ ]+ scene=bridge_cycle_v1 seed=464384013 expected_boundary=1 actual_boundary=[0-9]+"
   OR NOT err MATCHES "recent_input="
   OR NOT err MATCHES "reproduce=meridian_replay 600000 4 1 3 [0-9]+ 8 37 2 --drop-event --temporal 122599 128 --runtime"
   OR NOT err MATCHES "divergence_tick=0 checkpoint=0 phase=admission_size object=0 index=[0-9]+ field=0"
   OR NOT err MATCHES "subject=[0-9]+" OR out MATCHES "result=PASS")
    message(FATAL_ERROR "Missing first-divergence diagnostic. ${out} ${err}")
endif()
message(STATUS "Rejected missing event. ${err}")
