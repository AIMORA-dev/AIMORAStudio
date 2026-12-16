# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# A native application quit can exit successfully before Qt Test finishes.
# Check the process exit independently since PASS_REGULAR_EXPRESSION ignores it.
execute_process(COMMAND "${FEEDER_TEST}" -o -,txt -o feeder-results.xml,xml
    RESULT_VARIABLE status OUTPUT_VARIABLE log ECHO_OUTPUT_VARIABLE)
if(NOT "${status}" STREQUAL "0" OR
   NOT log MATCHES "PASS +: FeederIntegrationTests::operatingPoints[(][)]" OR
   NOT log MATCHES "PASS +: FeederIntegrationTests::cleanupTestCase[(][)]" OR
   NOT log MATCHES "Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted,")
    message(FATAL_ERROR "Feeder journey failed or incomplete (exit ${status})")
endif()
