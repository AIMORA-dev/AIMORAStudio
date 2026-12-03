if(NOT AIMORA_TEST_EXECUTABLE OR NOT AIMORA_TEST_FUNCTION OR NOT AIMORA_TEST_LOG)
    message(FATAL_ERROR "Connected drafting test configuration is incomplete.")
endif()

file(REMOVE "${AIMORA_TEST_LOG}")
execute_process(
    COMMAND "${AIMORA_TEST_EXECUTABLE}" "${AIMORA_TEST_FUNCTION}"
        -o "${AIMORA_TEST_LOG},txt"
    RESULT_VARIABLE native_test_exit
    OUTPUT_VARIABLE native_test_output
    ERROR_VARIABLE native_test_errors)
if(EXISTS "${AIMORA_TEST_LOG}")
    file(READ "${AIMORA_TEST_LOG}" native_test_report)
    message("${native_test_report}")
endif()
if(NOT native_test_output STREQUAL "")
    message("${native_test_output}")
endif()
if(NOT native_test_errors STREQUAL "")
    message("${native_test_errors}")
endif()
if(NOT native_test_exit STREQUAL "0")
    message(FATAL_ERROR "Connected drafting journey ${AIMORA_TEST_FUNCTION} exited ${native_test_exit}.")
endif()
