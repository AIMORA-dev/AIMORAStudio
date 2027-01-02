# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
add_library(
    aimora_studio_shell STATIC
    include/aimora/studio/shell/studio_shell.hpp
    src/drawing_workspace.cpp
    src/path_vertex_menu.cpp
    src/drawing_scene_transport.cpp
    src/command_alias_preferences.cpp
    src/studio_dock_widget.cpp
    src/studio_main_window.cpp
    src/cable_calculator.cpp
    src/feeder_study.cpp
    src/assistant_review.cpp
    src/sheet_dialogs.cpp
    src/sheet_plot.cpp
    src/model_plot_dialog.cpp
    src/studio_menus.cpp
    src/studio_panels.cpp
    src/workspace_settings.cpp
)
add_library(AIMORA::StudioShell ALIAS aimora_studio_shell)

set_target_properties(aimora_studio_shell PROPERTIES EXPORT_NAME StudioShell)

target_include_directories(
    aimora_studio_shell
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_link_libraries(
    aimora_studio_shell
    PUBLIC
        AIMORA::StudioCore
        AIMORA::StudioCommands
        AIMORA::StudioCatalog
        AIMORA::StudioInspector
        AIMORA::StudioProtocol
        AIMORA::StudioRenderer
        AIMORA::StudioThemes
        Qt6::Core
        Qt6::Gui
        Qt6::PrintSupport
        Qt6::Widgets
)

aimora_target_defaults(aimora_studio_shell)

qt_add_resources(aimora_print_fonts resources/print_fonts.qrc)
target_sources(aimora_studio_shell PRIVATE ${aimora_print_fonts})
install(FILES resources/dejavu/LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/AIMORAStudio/DejaVu)
