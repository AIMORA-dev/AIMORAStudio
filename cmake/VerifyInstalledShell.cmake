# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED AIMORA_INSTALLED_EXECUTABLE OR
   NOT EXISTS "${AIMORA_INSTALLED_EXECUTABLE}")
    message(FATAL_ERROR "Set AIMORA_INSTALLED_EXECUTABLE to the installed Studio executable.")
endif()

set(shell_environment
    --unset=QT_PLUGIN_PATH
    --unset=QT_QPA_PLATFORM_PLUGIN_PATH
    --unset=QTDIR
    --unset=QT_DEBUG_PLUGINS
    --unset=QT_QPA_PLATFORM
    --unset=LD_LIBRARY_PATH
)
if(WIN32)
    list(APPEND shell_environment
        "PATH=$ENV{SystemRoot}/System32\;$ENV{SystemRoot}"
        "QT_QPA_PLATFORM=windows"
    )
endif()

get_filename_component(installed_directory "${AIMORA_INSTALLED_EXECUTABLE}" DIRECTORY)
foreach(shell_theme IN ITEMS light dark)
    string(TIMESTAMP started_at "%s" UTC)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env ${shell_environment}
            "${AIMORA_INSTALLED_EXECUTABLE}"
            --shell-smoke --reset-workspace --theme "${shell_theme}"
        WORKING_DIRECTORY "${installed_directory}"
        RESULT_VARIABLE shell_result
        OUTPUT_VARIABLE shell_output
        ERROR_VARIABLE shell_error
    )
    string(TIMESTAMP finished_at "%s" UTC)
    math(EXPR elapsed_seconds "${finished_at} - ${started_at}")
    message(STATUS "Installed ${shell_theme} shell: ${elapsed_seconds}s, exit ${shell_result}")
    if(NOT shell_result STREQUAL "0" OR
       NOT shell_output MATCHES "AIMORAStudio native shell smoke passed")
        message(FATAL_ERROR "Installed ${shell_theme} shell failed:\n${shell_output}\n${shell_error}")
    endif()
endforeach()
