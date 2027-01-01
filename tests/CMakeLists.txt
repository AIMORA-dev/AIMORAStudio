# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
add_executable(aimora_studio_endpoint_preview_tests endpoint_preview_tests.cpp)
add_executable(aimora_studio_radial_identity_tests radial_identity_tests.cpp)
add_executable(aimora_studio_arc_scene_transport_tests arc_scene_transport_tests.cpp)
target_link_libraries(aimora_studio_arc_scene_transport_tests PRIVATE AIMORA::StudioShell AIMORA::StudioCanvas Qt6::Test)
aimora_target_defaults(aimora_studio_arc_scene_transport_tests)
add_test(NAME aimora.arc-scene-transport COMMAND aimora_studio_arc_scene_transport_tests)
set_tests_properties(aimora.arc-scene-transport PROPERTIES LABELS "protocol;geometry")
add_executable(aimora_studio_radial_grip_tests radial_grip_tests.cpp)
add_executable(aimora_studio_project_file_action_tests project_file_action_tests.cpp)
add_executable(aimora_studio_path_grip_preview_tests path_grip_preview_tests.cpp)
target_link_libraries(aimora_studio_path_grip_preview_tests PRIVATE AIMORA::StudioCommands Qt6::Test)
aimora_target_defaults(aimora_studio_path_grip_preview_tests)
add_test(NAME aimora.path-grip-preview COMMAND aimora_studio_path_grip_preview_tests)
if(AIMORA_NATIVE_JULIA_EXECUTABLE AND AIMORA_NATIVE_SERVICE_PROJECT)
    add_executable(aimora_studio_project_dialog_service_tests project_dialog_service_tests.cpp)
    target_link_libraries(aimora_studio_project_dialog_service_tests PRIVATE AIMORA::StudioShell Qt6::Widgets Qt6::Test)
    aimora_target_defaults(aimora_studio_project_dialog_service_tests)
    add_test(NAME aimora.julia-project-dialogs COMMAND aimora_studio_project_dialog_service_tests)
    set_tests_properties(aimora.julia-project-dialogs PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;AIMORA_TEST_JULIA_EXECUTABLE=${AIMORA_NATIVE_JULIA_EXECUTABLE};AIMORA_TEST_SERVICE_PROJECT=${AIMORA_NATIVE_SERVICE_PROJECT};JULIA_NUM_THREADS=1;OPENBLAS_NUM_THREADS=1" LABELS "shell;project;julia")
endif()
target_link_libraries(aimora_studio_project_file_action_tests PRIVATE AIMORA::StudioShell Qt6::Widgets Qt6::Test)
aimora_target_defaults(aimora_studio_project_file_action_tests)
add_test(NAME aimora.project-file-actions COMMAND aimora_studio_project_file_action_tests)
set_tests_properties(aimora.project-file-actions PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" LABELS "shell;project")

add_executable(aimora_studio_radial_grip_service_tests radial_grip_service_tests.cpp)
add_executable(aimora_studio_compact_window_chrome_tests compact_window_chrome_tests.cpp)
add_executable(aimora_studio_command_completion_editing_tests command_completion_editing_tests.cpp)
add_executable(aimora_studio_interface_scaling_tests interface_scaling_tests.cpp)
add_executable(aimora_studio_command_history_draft_tests command_history_draft_tests.cpp)
target_link_libraries(aimora_studio_command_history_draft_tests PRIVATE AIMORA::StudioShell Qt6::Widgets Qt6::Test)
aimora_target_defaults(aimora_studio_command_history_draft_tests)
add_test(NAME aimora.command-history-draft COMMAND aimora_studio_command_history_draft_tests)
set_tests_properties(aimora.command-history-draft PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" LABELS "interaction;accessibility")
target_link_libraries(aimora_studio_interface_scaling_tests PRIVATE AIMORA::StudioShell Qt6::Widgets Qt6::Test)
aimora_target_defaults(aimora_studio_interface_scaling_tests)
add_test(NAME aimora.interface-scaling COMMAND aimora_studio_interface_scaling_tests)
set_tests_properties(aimora.interface-scaling PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" LABELS "shell;accessibility")
target_link_libraries(aimora_studio_command_completion_editing_tests PRIVATE AIMORA::StudioShell Qt6::Widgets Qt6::Test)
aimora_target_defaults(aimora_studio_command_completion_editing_tests)
add_test(NAME aimora.command-completion-editing COMMAND aimora_studio_command_completion_editing_tests)
set_tests_properties(aimora.command-completion-editing PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" LABELS "interaction;accessibility")
target_link_libraries(aimora_studio_compact_window_chrome_tests PRIVATE AIMORA::StudioShell Qt6::Widgets Qt6::Test)
aimora_target_defaults(aimora_studio_compact_window_chrome_tests)
add_test(NAME aimora.compact-window-chrome COMMAND aimora_studio_compact_window_chrome_tests)
set_tests_properties(aimora.compact-window-chrome PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" LABELS "shell;accessibility")
target_link_libraries(aimora_studio_radial_grip_service_tests PRIVATE AIMORA::StudioShell AIMORA::StudioProtocol AIMORA::StudioCanvas Qt6::Widgets Qt6::Test)
aimora_target_defaults(aimora_studio_radial_grip_service_tests)
if(AIMORA_NATIVE_JULIA_EXECUTABLE AND AIMORA_NATIVE_SERVICE_PROJECT)
    add_test(NAME aimora.julia-radial-grips COMMAND aimora_studio_radial_grip_service_tests)
    set_tests_properties(aimora.julia-radial-grips PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" LABELS "julia;integration;geometry")
    set_property(TEST aimora.julia-radial-grips APPEND PROPERTY ENVIRONMENT
        "AIMORA_NATIVE_JULIA_EXECUTABLE=${AIMORA_NATIVE_JULIA_EXECUTABLE};AIMORA_NATIVE_SERVICE_PROJECT=${AIMORA_NATIVE_SERVICE_PROJECT};JULIA_NUM_THREADS=1;OPENBLAS_NUM_THREADS=1")
else()
    message(STATUS "Julia radial workflows are unavailable in this configuration; connected gates require Julia and AIMORAService.")
endif()
target_link_libraries(aimora_studio_radial_grip_tests PRIVATE AIMORA::StudioShell AIMORA::StudioCanvas Qt6::Widgets Qt6::Test)
aimora_target_defaults(aimora_studio_radial_grip_tests)
add_test(NAME aimora.radial-grips COMMAND aimora_studio_radial_grip_tests)
set_tests_properties(aimora.radial-grips PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" LABELS "interaction;geometry")
target_link_libraries(aimora_studio_radial_identity_tests PRIVATE AIMORA::StudioCanvas Qt6::Test)
aimora_target_defaults(aimora_studio_radial_identity_tests)
add_test(NAME aimora.radial-identity COMMAND aimora_studio_radial_identity_tests)
set_tests_properties(aimora.radial-identity PROPERTIES LABELS "geometry;renderer")
add_executable(aimora_studio_precision_key_repeat_tests precision_key_repeat_tests.cpp)
target_link_libraries(aimora_studio_precision_key_repeat_tests PRIVATE AIMORA::StudioShell Qt6::Widgets Qt6::Test)
aimora_target_defaults(aimora_studio_precision_key_repeat_tests)
add_test(NAME aimora.precision-key-repeat COMMAND aimora_studio_precision_key_repeat_tests)
set_tests_properties(aimora.precision-key-repeat PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" LABELS "interaction;precision")
target_link_libraries(aimora_studio_endpoint_preview_tests PRIVATE AIMORA::StudioCommands Qt6::Test)
aimora_target_defaults(aimora_studio_endpoint_preview_tests)
add_test(NAME aimora.endpoint-preview COMMAND aimora_studio_endpoint_preview_tests)
set_tests_properties(aimora.endpoint-preview PROPERTIES LABELS "interaction;geometry")

add_executable(aimora_studio_resource_tests resource_lifecycle_tests.cpp)
target_link_libraries(
    aimora_studio_resource_tests
    PRIVATE
        AIMORA::StudioShell
        AIMORA::StudioRenderer
        Qt6::Widgets
        Qt6::Test
)
aimora_target_defaults(aimora_studio_resource_tests)
add_test(NAME aimora.resource-lifecycle COMMAND aimora_studio_resource_tests)
set_tests_properties(
    aimora.resource-lifecycle
    PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" LABELS "resource;renderer"
)

foreach(theme IN ITEMS light dark)
    add_test(
        NAME aimora.shell-smoke-${theme}
        COMMAND $<TARGET_FILE:aimora_studio_app> --shell-smoke --theme=${theme}
    )
    set_tests_properties(
        aimora.shell-smoke-${theme}
        PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
            LABELS "shell;startup"
    )
endforeach()

add_executable(aimora_studio_foundation_tests foundation_tests.cpp)

target_link_libraries(
    aimora_studio_foundation_tests
    PRIVATE
        AIMORA::StudioCore
        AIMORA::StudioProtocol
        AIMORA::StudioCanvas
        AIMORA::StudioInspector
        AIMORA::StudioCommands
        AIMORA::StudioThemes
        Qt6::Widgets
        Qt6::Test
)

aimora_target_defaults(aimora_studio_foundation_tests)

if(AIMORA_ENABLE_CLANG_TIDY)
    set_property(TARGET aimora_studio_foundation_tests PROPERTY CXX_CLANG_TIDY "")
endif()

add_executable(aimora_studio_shell_tests shell_tests.cpp)
target_link_libraries(
    aimora_studio_shell_tests
    PRIVATE
        AIMORA::StudioShell
        AIMORA::StudioThemes
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::Test
)
target_compile_definitions(
    aimora_studio_shell_tests
    PRIVATE AIMORA_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
)
aimora_target_defaults(aimora_studio_shell_tests)

if(AIMORA_ENABLE_CLANG_TIDY)
    set_property(TARGET aimora_studio_shell_tests PROPERTY CXX_CLANG_TIDY "")
endif()

add_executable(aimora_studio_canvas_tests canvas_tests.cpp)
target_link_libraries(
    aimora_studio_canvas_tests
    PRIVATE
        AIMORA::StudioCanvas
        Qt6::Gui
        Qt6::Widgets
        Qt6::Test
)
aimora_target_defaults(aimora_studio_canvas_tests)

add_executable(aimora_studio_renderer_tests renderer_tests.cpp)
target_link_libraries(
    aimora_studio_renderer_tests
    PRIVATE
        AIMORA::StudioRenderer
        Qt6::Gui
        Qt6::Widgets
        Qt6::Test
)
aimora_target_defaults(aimora_studio_renderer_tests)

add_executable(aimora_studio_interaction_tests interaction_tests.cpp)
target_link_libraries(
    aimora_studio_interaction_tests
    PRIVATE
        AIMORA::StudioCommands
        AIMORA::StudioShell
        Qt6::Gui
        Qt6::Widgets
        Qt6::Test
)
aimora_target_defaults(aimora_studio_interaction_tests)

if(AIMORA_ENABLE_CLANG_TIDY)
    set_property(TARGET aimora_studio_canvas_tests PROPERTY CXX_CLANG_TIDY "")
    set_property(TARGET aimora_studio_renderer_tests PROPERTY CXX_CLANG_TIDY "")
    set_property(TARGET aimora_studio_interaction_tests PROPERTY CXX_CLANG_TIDY "")
endif()

add_executable(aimora_studio_mock_service mock_service.cpp)
target_link_libraries(
    aimora_studio_mock_service
    PRIVATE
        AIMORA::StudioProtocol
        Qt6::Core
        Qt6::Network
)
aimora_target_defaults(aimora_studio_mock_service)
add_dependencies(aimora_studio_interaction_tests aimora_studio_mock_service)
add_dependencies(aimora_studio_shell_tests aimora_studio_mock_service)

add_executable(aimora_studio_protocol_tests protocol_tests.cpp)
target_link_libraries(
    aimora_studio_protocol_tests
    PRIVATE
        AIMORA::StudioProtocol
        Qt6::Core
        Qt6::Network
        Qt6::Test
)
aimora_target_defaults(aimora_studio_protocol_tests)
add_dependencies(aimora_studio_protocol_tests aimora_studio_mock_service)

add_executable(aimora_studio_inspector_tests inspector_tests.cpp)
target_link_libraries(
    aimora_studio_inspector_tests
    PRIVATE
        AIMORA::StudioInspector
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::Test
)
aimora_target_defaults(aimora_studio_inspector_tests)

add_executable(aimora_studio_catalog_tests catalog_tests.cpp)
target_link_libraries(
    aimora_studio_catalog_tests
    PRIVATE
        AIMORA::StudioCatalog
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::Test
)
aimora_target_defaults(aimora_studio_catalog_tests)

if(AIMORA_ENABLE_CLANG_TIDY)
    set_property(TARGET aimora_studio_protocol_tests PROPERTY CXX_CLANG_TIDY "")
    set_property(TARGET aimora_studio_mock_service PROPERTY CXX_CLANG_TIDY "")
    set_property(TARGET aimora_studio_inspector_tests PROPERTY CXX_CLANG_TIDY "")
    set_property(TARGET aimora_studio_catalog_tests PROPERTY CXX_CLANG_TIDY "")
endif()

add_test(NAME aimora.foundation COMMAND aimora_studio_foundation_tests)
add_test(NAME aimora.shell COMMAND aimora_studio_shell_tests)
add_test(NAME aimora.canvas COMMAND aimora_studio_canvas_tests)
add_test(NAME aimora.renderer COMMAND aimora_studio_renderer_tests)
add_test(NAME aimora.interaction COMMAND aimora_studio_interaction_tests)
add_test(NAME aimora.protocol COMMAND aimora_studio_protocol_tests)
add_test(NAME aimora.inspector COMMAND aimora_studio_inspector_tests)
add_test(NAME aimora.catalog COMMAND aimora_studio_catalog_tests)
set_tests_properties(
    aimora.foundation aimora.shell aimora.canvas aimora.renderer aimora.interaction aimora.inspector
    aimora.catalog
    PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
)
set_tests_properties(
    aimora.protocol
    PROPERTIES
        ENVIRONMENT "AIMORA_MOCK_SERVICE_PATH=$<TARGET_FILE:aimora_studio_mock_service>"
)
set_tests_properties(
    aimora.interaction
    PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;AIMORA_MOCK_SERVICE_PATH=$<TARGET_FILE:aimora_studio_mock_service>"
)

add_test(
    NAME aimora.structure
    COMMAND
        ${CMAKE_COMMAND}
        -DAIMORA_SOURCE_DIR=${PROJECT_SOURCE_DIR}
        -P ${PROJECT_SOURCE_DIR}/cmake/VerifySourceTree.cmake
)
add_test(
    NAME aimora.theme-fixtures
    COMMAND
        ${CMAKE_COMMAND}
        -DAIMORA_SOURCE_DIR=${PROJECT_SOURCE_DIR}
        -P ${PROJECT_SOURCE_DIR}/cmake/VerifyThemeFixtures.cmake
)
add_test(
    NAME aimora.protocol-source
    COMMAND
        ${CMAKE_COMMAND}
        -DAIMORA_SOURCE_DIR=${PROJECT_SOURCE_DIR}
        -P ${PROJECT_SOURCE_DIR}/cmake/VerifyServiceProtocol.cmake
)

add_executable(aimora_studio_service_launch_tests service_launch_tests.cpp)
set_target_properties(aimora_studio_service_launch_tests PROPERTIES AUTOMOC ON)
target_link_libraries(aimora_studio_service_launch_tests PRIVATE aimora_studio_protocol Qt6::Test)
aimora_target_defaults(aimora_studio_service_launch_tests)
add_test(NAME aimora.service-launch COMMAND aimora_studio_service_launch_tests)

add_executable(aimora_studio_julia_drafting_tests julia_drafting_integration_tests.cpp)
set_target_properties(aimora_studio_julia_drafting_tests PROPERTIES AUTOMOC ON)
target_link_libraries(aimora_studio_julia_drafting_tests PRIVATE aimora_studio_protocol Qt6::Test)
aimora_target_defaults(aimora_studio_julia_drafting_tests)
set(AIMORA_NATIVE_JULIA_EXECUTABLE "" CACHE FILEPATH "Julia executable for opt-in native integration")
set(AIMORA_NATIVE_SERVICE_PROJECT "" CACHE PATH "Canonical AIMORAService checkout for native integration")
set(AIMORA_NATIVE_DRAWING_FIXTURE "" CACHE FILEPATH "Canonical project fixture script for native integration")
set(AIMORA_NATIVE_INTEGRATION_CASE "" CACHE STRING "Optional QtTest function to run in the Julia-connected integration lane")
if(AIMORA_NATIVE_JULIA_EXECUTABLE AND AIMORA_NATIVE_SERVICE_PROJECT)
    # The equipment tests create writable copies of sibling examples and need no generator.
    set(equipment_cases transformer_inputs winding_metadata industrial_equipment industrial_placement
        balanced_feeder cable_draft load_draft terminal_feeder)
    add_executable(aimora_studio_feeder_tests feeder_integration_tests.cpp)
    set_target_properties(aimora_studio_feeder_tests PROPERTIES AUTOMOC ON)
    target_link_libraries(aimora_studio_feeder_tests PRIVATE aimora_studio_shell Qt6::Test)
    aimora_target_defaults(aimora_studio_feeder_tests)
    function(aimora_feeder_journey name method)
        add_test(NAME "aimora.julia-drafting.${name}" COMMAND "${CMAKE_COMMAND}"
            "-DFEEDER_TEST=$<TARGET_FILE:aimora_studio_feeder_tests>" "-DMETHOD=${method}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_feeder.cmake")
        set_tests_properties("aimora.julia-drafting.${name}" PROPERTIES
            LABELS "equipment;integration;julia" RUN_SERIAL TRUE TIMEOUT 0
            ENVIRONMENT "AIMORA_NATIVE_JULIA_EXECUTABLE=${AIMORA_NATIVE_JULIA_EXECUTABLE};AIMORA_NATIVE_SERVICE_PROJECT=${AIMORA_NATIVE_SERVICE_PROJECT};JULIA_NUM_THREADS=1;OPENBLAS_NUM_THREADS=1;QTEST_FUNCTION_TIMEOUT=1800000")
    endfunction()
    aimora_feeder_journey(cable-draft cableDraft)
    aimora_feeder_journey(load-draft loadDraft)
    aimora_feeder_journey(fixed-terminal-editor fixedTerminalEditor)
    aimora_feeder_journey(contact-editor contactEditor)
    set(AIMORA_PREVIOUS_SERVICE_PROJECT "" CACHE PATH "Compatible Service preceding load drafts")
    if(AIMORA_PREVIOUS_SERVICE_PROJECT)
        aimora_feeder_journey(previous-service previousService)
        set_property(TEST aimora.julia-drafting.previous-service APPEND PROPERTY
            ENVIRONMENT "AIMORA_PREVIOUS_SERVICE_PROJECT=${AIMORA_PREVIOUS_SERVICE_PROJECT}")
        set_tests_properties(aimora.julia-drafting.previous-service PROPERTIES
            ENVIRONMENT_MODIFICATION "AIMORA_STUDY_SOLVER_PATH=unset:")
    endif()
    set_tests_properties(aimora.julia-drafting.cable-draft aimora.julia-drafting.load-draft
        aimora.julia-drafting.fixed-terminal-editor aimora.julia-drafting.contact-editor PROPERTIES
        ENVIRONMENT_MODIFICATION "AIMORA_STUDY_SOLVER_PATH=unset:")
    if(DEFINED ENV{AIMORA_STUDY_SOLVER_PATH} AND NOT "$ENV{AIMORA_STUDY_SOLVER_PATH}" STREQUAL "")
        list(APPEND equipment_cases series_rlc_inspector balanced_operating_points conductor_results
            equipment_calculations)
        aimora_feeder_journey(feeder operatingPoints)
        aimora_feeder_journey(switching contactControls)
        aimora_feeder_journey(workshop workshop)
        aimora_feeder_journey(calculator cableCalculator)
    endif()
    # CTest's dashboard default can interrupt a progressing cold Julia run.
    # The Qt journeys check readiness and each individual response separately.
    foreach(equipment_case IN LISTS equipment_cases)
        add_test(NAME "aimora.julia-equipment.${equipment_case}" COMMAND
            "${AIMORA_NATIVE_JULIA_EXECUTABLE}" --startup-file=no
            "--project=${AIMORA_NATIVE_SERVICE_PROJECT}"
            "${AIMORA_NATIVE_SERVICE_PROJECT}/test/${equipment_case}.jl")
        set_tests_properties("aimora.julia-equipment.${equipment_case}" PROPERTIES
            LABELS "equipment;integration;julia" RUN_SERIAL TRUE TIMEOUT 0
            ENVIRONMENT "JULIA_NUM_THREADS=1;OPENBLAS_NUM_THREADS=1")
    endforeach()
    if(NOT AIMORA_NATIVE_DRAWING_FIXTURE)
        set(equipment_method quickInsertEquipment)
        set(equipment_report equipment-journeys)
        if(AIMORA_NATIVE_EQUIPMENT_ROW)
            if(NOT AIMORA_NATIVE_EQUIPMENT_ROW MATCHES "^(blank|pump-station)$")
                message(FATAL_ERROR "Unknown connected drawing")
            endif()
            string(APPEND equipment_method ":${AIMORA_NATIVE_EQUIPMENT_ROW}")
            string(APPEND equipment_report "-${AIMORA_NATIVE_EQUIPMENT_ROW}")
        endif()
        add_test(NAME aimora.julia-drafting.quickInsertEquipment
            COMMAND aimora_studio_julia_drafting_tests "${equipment_method}"
                -o -,txt -o "${CMAKE_BINARY_DIR}/${equipment_report}.xml,xml")
        set_tests_properties(aimora.julia-drafting.quickInsertEquipment PROPERTIES
            LABELS "equipment;integration;julia" RUN_SERIAL TRUE TIMEOUT 0
            ENVIRONMENT "AIMORA_NATIVE_JULIA_EXECUTABLE=${AIMORA_NATIVE_JULIA_EXECUTABLE};AIMORA_NATIVE_SERVICE_PROJECT=${AIMORA_NATIVE_SERVICE_PROJECT};JULIA_NUM_THREADS=1;OPENBLAS_NUM_THREADS=1;QTEST_FUNCTION_TIMEOUT=1800000")
    endif()
endif()
if(AIMORA_NATIVE_JULIA_EXECUTABLE AND AIMORA_NATIVE_SERVICE_PROJECT AND AIMORA_NATIVE_DRAWING_FIXTURE)
    file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/julia_drafting_integration_tests.cpp"
        native_test_declarations REGEX "^    void [A-Za-z][A-Za-z0-9_]*\\(\\)")
    set(native_test_functions)
    foreach(native_test_declaration IN LISTS native_test_declarations)
        string(REGEX REPLACE "^    void ([A-Za-z][A-Za-z0-9_]*)\\(\\).*" "\\1"
            native_test_function "${native_test_declaration}")
        if(NOT native_test_function MATCHES "^(initTestCase|cleanupTestCase|init|cleanup)$"
                AND NOT native_test_function MATCHES "_data$")
            list(APPEND native_test_functions "${native_test_function}")
        endif()
    endforeach()
    if(NOT native_test_functions)
        message(FATAL_ERROR "No connected native drafting journeys were discovered.")
    endif()
    set(native_integration_tests)
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/connected")
    if(AIMORA_NATIVE_INTEGRATION_CASE)
        if(NOT AIMORA_NATIVE_INTEGRATION_CASE IN_LIST native_test_functions)
            message(FATAL_ERROR "Unknown connected drafting journey: ${AIMORA_NATIVE_INTEGRATION_CASE}")
        endif()
        add_test(NAME aimora.julia-drafting COMMAND "${CMAKE_COMMAND}"
            "-DAIMORA_TEST_EXECUTABLE=$<TARGET_FILE:aimora_studio_julia_drafting_tests>"
            "-DAIMORA_TEST_FUNCTION=${AIMORA_NATIVE_INTEGRATION_CASE}"
            "-DAIMORA_TEST_LOG=${CMAKE_CURRENT_BINARY_DIR}/connected/${AIMORA_NATIVE_INTEGRATION_CASE}.txt"
            -P "${CMAKE_SOURCE_DIR}/cmake/RunConnectedTest.cmake")
        list(APPEND native_integration_tests aimora.julia-drafting)
    else()
        foreach(native_test_function IN LISTS native_test_functions)
            set(native_test_name "aimora.julia-drafting.${native_test_function}")
            add_test(NAME "${native_test_name}" COMMAND "${CMAKE_COMMAND}"
                "-DAIMORA_TEST_EXECUTABLE=$<TARGET_FILE:aimora_studio_julia_drafting_tests>"
                "-DAIMORA_TEST_FUNCTION=${native_test_function}"
                "-DAIMORA_TEST_LOG=${CMAKE_CURRENT_BINARY_DIR}/connected/${native_test_function}.txt"
                -P "${CMAKE_SOURCE_DIR}/cmake/RunConnectedTest.cmake")
            list(APPEND native_integration_tests "${native_test_name}")
        endforeach()
    endif()
    set_tests_properties(${native_integration_tests} PROPERTIES
        LABELS "integration;julia"
        PROCESSORS 1
        TIMEOUT 2400
        ENVIRONMENT "AIMORA_NATIVE_JULIA_EXECUTABLE=${AIMORA_NATIVE_JULIA_EXECUTABLE};AIMORA_NATIVE_SERVICE_PROJECT=${AIMORA_NATIVE_SERVICE_PROJECT};AIMORA_NATIVE_DRAWING_FIXTURE=${AIMORA_NATIVE_DRAWING_FIXTURE};JULIA_NUM_THREADS=1;OPENBLAS_NUM_THREADS=1;QTEST_FUNCTION_TIMEOUT=1800000")
endif()

target_link_libraries(aimora_studio_julia_drafting_tests PRIVATE aimora_studio_shell)
if(native_integration_tests)
    set_property(TEST ${native_integration_tests} APPEND PROPERTY ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

add_executable(aimora_studio_command_history_tests command_line_history_tests.cpp)
set_target_properties(aimora_studio_command_history_tests PROPERTIES AUTOMOC ON)
target_link_libraries(aimora_studio_command_history_tests PRIVATE aimora_studio_shell Qt6::Test)
aimora_target_defaults(aimora_studio_command_history_tests)
add_test(NAME aimora.command-history COMMAND aimora_studio_command_history_tests)
set_tests_properties(aimora.command-history PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Use a controlled installed font family, not arbitrary symbol-font fallback order.
# These local test copies stay in the build tree and are never packaged for distribution.
if(WIN32 AND EXISTS "$ENV{WINDIR}/Fonts/segoeui.ttf")
    set(native_test_font_directory "${CMAKE_CURRENT_BINARY_DIR}/offscreen-fonts")
    file(MAKE_DIRECTORY "${native_test_font_directory}")
    foreach(native_font_file IN ITEMS segoeui.ttf segoeuib.ttf segoeuii.ttf segoeuiz.ttf)
        if(EXISTS "$ENV{WINDIR}/Fonts/${native_font_file}")
            configure_file("$ENV{WINDIR}/Fonts/${native_font_file}"
                "${native_test_font_directory}/${native_font_file}" COPYONLY)
        endif()
    endforeach()
    foreach(native_widget_test IN ITEMS aimora.shell aimora.canvas aimora.renderer
            aimora.interaction aimora.inspector aimora.catalog aimora.command-history
            aimora.julia-drafting.quickInsertEquipment
            ${native_integration_tests})
        if(TEST ${native_widget_test})
            set_property(TEST ${native_widget_test} APPEND PROPERTY ENVIRONMENT
                "QT_QPA_FONTDIR=${native_test_font_directory}")
        endif()
    endforeach()
endif()

add_executable(aimora_studio_curve_tessellation_tests curve_tessellation_tests.cpp)
set_target_properties(aimora_studio_curve_tessellation_tests PROPERTIES AUTOMOC ON)
target_link_libraries(aimora_studio_curve_tessellation_tests PRIVATE aimora_studio_canvas Qt6::Test)
aimora_target_defaults(aimora_studio_curve_tessellation_tests)
add_test(NAME aimora.curve-tessellation COMMAND aimora_studio_curve_tessellation_tests)
# Bounded mutation coverage runs in the ordinary and sanitizer CTest suites.
add_executable(aimora_studio_segment_snap_tests segment_snap_tests.cpp)
target_link_libraries(aimora_studio_segment_snap_tests PRIVATE AIMORA::StudioShell Qt6::Test)
aimora_target_defaults(aimora_studio_segment_snap_tests)
add_test(NAME aimora.segment-snaps COMMAND aimora_studio_segment_snap_tests)
set_tests_properties(aimora.segment-snaps PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(aimora_studio_protocol_mutation_tests protocol_mutation_tests.cpp)
target_link_libraries(aimora_studio_protocol_mutation_tests PRIVATE AIMORA::StudioProtocol Qt6::Test)
aimora_target_defaults(aimora_studio_protocol_mutation_tests)
add_test(NAME aimora.protocol-mutations COMMAND aimora_studio_protocol_mutation_tests)
set_tests_properties(aimora.protocol-mutations PROPERTIES LABELS "protocol;mutation")

add_executable(aimora_studio_typography_tests typography_tests.cpp)
target_link_libraries(aimora_studio_typography_tests PRIVATE AIMORA::StudioShell Qt6::Test)
aimora_target_defaults(aimora_studio_typography_tests)
add_test(NAME aimora.typography COMMAND aimora_studio_typography_tests)
set_tests_properties(aimora.typography PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
if(WIN32 AND DEFINED native_test_font_directory)
    set_property(TEST aimora.typography APPEND PROPERTY ENVIRONMENT "QT_QPA_FONTDIR=${native_test_font_directory}")
endif()

if(WIN32)
    get_property(native_registered_tests DIRECTORY PROPERTY TESTS)
    foreach(native_registered_test IN LISTS native_registered_tests)
        set_property(TEST ${native_registered_test} APPEND PROPERTY ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
    endforeach()
endif()

add_executable(aimora_studio_curve_selection_tests curve_selection_tests.cpp)
add_executable(aimora_studio_accessibility_tests accessibility_tests.cpp)
target_link_libraries(aimora_studio_accessibility_tests PRIVATE aimora_studio_shell Qt6::Test)
set_target_properties(aimora_studio_accessibility_tests PROPERTIES AUTOMOC ON)
add_test(NAME aimora.accessibility COMMAND aimora_studio_accessibility_tests)
set_tests_properties(aimora.accessibility PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
)
target_link_libraries(aimora_studio_curve_selection_tests PRIVATE aimora_studio_shell Qt6::Test)
set_target_properties(aimora_studio_curve_selection_tests PROPERTIES AUTOMOC ON)
add_test(NAME aimora.curve-selection COMMAND aimora_studio_curve_selection_tests)
set_tests_properties(aimora.curve-selection PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
)

add_executable(aimora_studio_arc_point_preview_tests arc_point_preview_tests.cpp)
set_target_properties(aimora_studio_arc_point_preview_tests PROPERTIES AUTOMOC ON)
target_compile_features(aimora_studio_arc_point_preview_tests PRIVATE cxx_std_20)
target_link_libraries(aimora_studio_arc_point_preview_tests PRIVATE aimora_studio_commands Qt6::Test)
if(MSVC)
    target_compile_options(aimora_studio_arc_point_preview_tests PRIVATE /W4 /WX)
else()
    target_compile_options(aimora_studio_arc_point_preview_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME aimora.arc-point-preview COMMAND aimora_studio_arc_point_preview_tests)
set_tests_properties(aimora.arc-point-preview PROPERTIES LABELS "geometry;interaction")
foreach(property COMPILE_OPTIONS LINK_OPTIONS CXX_CLANG_TIDY)
    get_target_property(command_quality_property aimora_studio_commands ${property})
    if(command_quality_property)
        set_property(TARGET aimora_studio_arc_point_preview_tests PROPERTY ${property}
            "${command_quality_property}")
    endif()
endforeach()

add_executable(aimora_studio_native_resource_process_tests native_resource_process_tests.cpp)
set_target_properties(aimora_studio_native_resource_process_tests PROPERTIES AUTOMOC ON)
target_compile_features(aimora_studio_native_resource_process_tests PRIVATE cxx_std_20)
target_link_libraries(aimora_studio_native_resource_process_tests PRIVATE Qt6::Test)
if(WIN32)
    target_link_libraries(aimora_studio_native_resource_process_tests PRIVATE psapi)
endif()
foreach(property COMPILE_OPTIONS LINK_OPTIONS CXX_CLANG_TIDY)
    get_target_property(command_quality_property aimora_studio_commands ${property})
    if(command_quality_property)
        set_property(TARGET aimora_studio_native_resource_process_tests PROPERTY ${property}
            "${command_quality_property}")
    endif()
endforeach()
add_test(NAME aimora.native-resource-process COMMAND aimora_studio_native_resource_process_tests)
set_tests_properties(aimora.native-resource-process PROPERTIES LABELS "resource"
    ENVIRONMENT "AIMORA_NATIVE_RESOURCE_EXECUTABLE=$<TARGET_FILE:aimora_studio_resource_tests>;QT_QPA_PLATFORM=offscreen")

add_executable(aimora_studio_path_vertex_menu_tests path_vertex_menu_tests.cpp)
target_link_libraries(aimora_studio_path_vertex_menu_tests PRIVATE AIMORA::StudioShell Qt6::Test)
aimora_target_defaults(aimora_studio_path_vertex_menu_tests)
add_test(NAME aimora.path-vertex-menu COMMAND aimora_studio_path_vertex_menu_tests)
set_tests_properties(aimora.path-vertex-menu PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

if(AIMORA_NATIVE_JULIA_EXECUTABLE AND AIMORA_NATIVE_SERVICE_PROJECT)
    add_executable(aimora_studio_path_vertex_service_tests path_vertex_service_tests.cpp)
    target_link_libraries(aimora_studio_path_vertex_service_tests PRIVATE AIMORA::StudioShell Qt6::Test)
    aimora_target_defaults(aimora_studio_path_vertex_service_tests)
    add_test(NAME aimora.julia-path-vertex COMMAND aimora_studio_path_vertex_service_tests)
    set_tests_properties(aimora.julia-path-vertex PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;AIMORA_NATIVE_JULIA_EXECUTABLE=${AIMORA_NATIVE_JULIA_EXECUTABLE};AIMORA_NATIVE_SERVICE_PROJECT=${AIMORA_NATIVE_SERVICE_PROJECT};JULIA_NUM_THREADS=1;OPENBLAS_NUM_THREADS=1;QTEST_FUNCTION_TIMEOUT=1800000")
endif()

add_executable(aimora_studio_account_tests studio_account.cpp)
target_link_libraries(aimora_studio_account_tests PRIVATE Qt6::Widgets Qt6::Network)
if(WIN32)
    target_link_libraries(aimora_studio_account_tests PRIVATE advapi32)
elseif(APPLE)
    target_link_libraries(aimora_studio_account_tests PRIVATE "-framework Security" "-framework CoreFoundation")
endif()
aimora_target_defaults(aimora_studio_account_tests)
add_test(NAME studio_account_access COMMAND aimora_studio_account_tests)
set_tests_properties(studio_account_access PROPERTIES TIMEOUT 30 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
