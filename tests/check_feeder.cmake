# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# A native application quit can exit successfully before Qt Test finishes.
# Check the process exit independently since PASS_REGULAR_EXPRESSION ignores it.
cmake_minimum_required(VERSION 3.28)
set(methods fixedTerminalEditor contactEditor contactControls operatingPoints workshop cableDraft loadDraft previousService cableCalculator)
if(NOT METHOD IN_LIST methods)
    message(FATAL_ERROR "Unknown feeder journey")
endif()
string(RANDOM LENGTH 16 suffix)
if(METHOD STREQUAL "cableCalculator")
    # Generate fresh projects with the same Service that will open them.
    set(fixtures "${CMAKE_CURRENT_BINARY_DIR}/calculator-${suffix}")
    file(MAKE_DIRECTORY "${fixtures}")
    set(ENV{AIMORA_CALCULATION_FIXTURES} "${fixtures}")
    execute_process(COMMAND "$ENV{AIMORA_NATIVE_JULIA_EXECUTABLE}" --startup-file=no
        "--project=$ENV{AIMORA_NATIVE_SERVICE_PROJECT}"
        "$ENV{AIMORA_NATIVE_SERVICE_PROJECT}/test/calculator_requests.jl"
        COMMAND_ERROR_IS_FATAL ANY)
endif()

# Use the same installed test fonts as the other offscreen Windows journeys.
if(WIN32 AND EXISTS "${CMAKE_CURRENT_BINARY_DIR}/offscreen-fonts/segoeui.ttf")
    set(ENV{QT_QPA_FONTDIR} "${CMAKE_CURRENT_BINARY_DIR}/offscreen-fonts")
endif()

# A GUI process on Windows need not have a usable stdout stream. Give both
# Qt loggers fresh files so a previous successful run cannot satisfy this one.
set(report "${METHOD}-${suffix}")
if(EXISTS "${report}.txt" OR EXISTS "${report}.xml")
    message(FATAL_ERROR "Feeder report already exists")
endif()
execute_process(COMMAND "${FEEDER_TEST}" "${METHOD}" -o "${report}.txt,txt" -o "${report}.xml,xml"
    RESULT_VARIABLE status OUTPUT_QUIET ERROR_QUIET)
foreach(format IN ITEMS txt xml)
    set(size_${format} missing)
    if(EXISTS "${report}.${format}")
        file(SIZE "${report}.${format}" size_${format})
    endif()
endforeach()
message(STATUS "${METHOD} exit=${status} text=${size_txt} xml=${size_xml}")
if(NOT "${status}" STREQUAL "0" OR size_txt STREQUAL "missing" OR size_xml STREQUAL "missing")
    message(FATAL_ERROR "Feeder journey failed or missing a report")
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/connected_equipment.py"
    feeder "${METHOD}" "${report}" COMMAND_ERROR_IS_FATAL ANY)
