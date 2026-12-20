# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# A native application quit can exit successfully before Qt Test finishes.
# Check the process exit independently since PASS_REGULAR_EXPRESSION ignores it.
if(METHOD STREQUAL "operatingPoints")
    set(report feeder-results.xml)
elseif(METHOD STREQUAL "workshop")
    set(report workshop-results.xml)
elseif(METHOD STREQUAL "cableDraft")
    set(report cable-draft-results.xml)
elseif(METHOD STREQUAL "cableCalculator")
    set(report calculator-results.xml)
    # Generate fresh projects with the same Service that will open them.
    string(RANDOM LENGTH 16 suffix)
    set(fixtures "${CMAKE_CURRENT_BINARY_DIR}/calculator-${suffix}")
    file(MAKE_DIRECTORY "${fixtures}")
    set(ENV{AIMORA_CALCULATION_FIXTURES} "${fixtures}")
    execute_process(COMMAND "$ENV{AIMORA_NATIVE_JULIA_EXECUTABLE}" --startup-file=no
        "--project=$ENV{AIMORA_NATIVE_SERVICE_PROJECT}"
        "$ENV{AIMORA_NATIVE_SERVICE_PROJECT}/test/calculator_requests.jl"
        COMMAND_ERROR_IS_FATAL ANY)
else()
    message(FATAL_ERROR "Unknown feeder journey")
endif()
execute_process(COMMAND "${FEEDER_TEST}" "${METHOD}" -o -,txt -o "${report},xml"
    RESULT_VARIABLE status OUTPUT_VARIABLE log ECHO_OUTPUT_VARIABLE)
if(NOT "${status}" STREQUAL "0" OR
   NOT log MATCHES "PASS +: FeederIntegrationTests::${METHOD}[(][)]" OR
   NOT log MATCHES "PASS +: FeederIntegrationTests::cleanupTestCase[(][)]" OR
   NOT log MATCHES "Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted,")
    message(FATAL_ERROR "Feeder journey failed or incomplete (exit ${status})")
endif()
file(READ "${report}" xml)
if(NOT xml MATCHES "<TestFunction name=\"${METHOD}\"" OR NOT xml MATCHES "</TestCase>")
    message(FATAL_ERROR "Incomplete feeder XML report")
endif()
