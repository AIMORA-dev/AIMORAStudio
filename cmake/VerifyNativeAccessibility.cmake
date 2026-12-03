# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED AIMORA_ACCESSIBILITY_EXECUTABLE OR
   NOT EXISTS "${AIMORA_ACCESSIBILITY_EXECUTABLE}")
    message(FATAL_ERROR "Set AIMORA_ACCESSIBILITY_EXECUTABLE to the built accessibility test executable.")
endif()
if(WIN32)
    set(native_platform windows)
elseif(APPLE)
    set(native_platform cocoa)
elseif(UNIX AND NOT "$ENV{DISPLAY}" STREQUAL "")
    set(native_platform xcb)
else()
    message(FATAL_ERROR "Native desktop accessibility qualification requires Windows, macOS, or an explicitly provisioned Linux DISPLAY; offscreen fallback is not permitted.")
endif()

get_filename_component(test_directory "${AIMORA_ACCESSIBILITY_EXECUTABLE}" DIRECTORY)
set(test_log "${test_directory}/native-accessibility-scale2.txt")
string(TIMESTAMP started_at "%s" UTC)
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
        "QT_QPA_PLATFORM=${native_platform}" "QT_SCALE_FACTOR=2"
        "${AIMORA_ACCESSIBILITY_EXECUTABLE}" -o "${test_log},txt"
    WORKING_DIRECTORY "${test_directory}"
    RESULT_VARIABLE test_result
    OUTPUT_VARIABLE test_output
    ERROR_VARIABLE test_error
)
string(TIMESTAMP finished_at "%s" UTC)
math(EXPR elapsed_seconds "${finished_at} - ${started_at}")
message(STATUS "Native ${native_platform} accessibility at 200%: ${elapsed_seconds}s, exit ${test_result}")
if(EXISTS "${test_log}")
    file(READ "${test_log}" test_report)
    message(STATUS "${test_report}")
else()
    message(FATAL_ERROR "Native accessibility produced no test report:\n${test_output}\n${test_error}")
endif()
if(NOT test_result STREQUAL "0" OR
   NOT test_report MATCHES "Totals: [1-9][0-9]* passed, 0 failed, 0 skipped, 0 blacklisted" OR
   test_report MATCHES "QFATAL|FAIL!")
    message(FATAL_ERROR "Native accessibility qualification failed:\n${test_output}\n${test_error}")
endif()
