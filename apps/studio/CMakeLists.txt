# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
add_executable(aimora_studio_app main.cpp)
add_executable(AIMORA::Studio ALIAS aimora_studio_app)

set_target_properties(
    aimora_studio_app
    PROPERTIES
        EXPORT_NAME Studio
        OUTPUT_NAME aimora-studio
)

target_link_libraries(
    aimora_studio_app
    PRIVATE
        AIMORA::StudioCore
        AIMORA::StudioProtocol
        AIMORA::StudioShell
        AIMORA::StudioThemes
        Qt6::Core
        Qt6::Gui
        Qt6::Network
        Qt6::Widgets
)

if(WIN32)
    target_link_libraries(aimora_studio_app PRIVATE advapi32)
elseif(APPLE)
    target_link_libraries(aimora_studio_app PRIVATE "-framework Security" "-framework CoreFoundation")
endif()

aimora_target_defaults(aimora_studio_app)

set(AIMORA_BRANDING_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../AIMORAResources/branding"
    CACHE PATH "Canonical AIMORA brand asset directory")
if(APPLE)
        set_target_properties(aimora_studio_app PROPERTIES
            MACOSX_BUNDLE TRUE
            MACOSX_BUNDLE_BUNDLE_NAME "AIMORA Studio"
            MACOSX_BUNDLE_GUI_IDENTIFIER "org.aimora.studio"
            MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
            MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}")
        if(EXISTS "${AIMORA_BRANDING_DIR}/aimora.icns")
            set_source_files_properties("${AIMORA_BRANDING_DIR}/aimora.icns" PROPERTIES
                MACOSX_PACKAGE_LOCATION Resources)
            target_sources(aimora_studio_app PRIVATE "${AIMORA_BRANDING_DIR}/aimora.icns")
            set_target_properties(aimora_studio_app PROPERTIES MACOSX_BUNDLE_ICON_FILE aimora.icns)
        endif()
        add_custom_command(TARGET aimora_studio_app POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E create_symlink
                "$<TARGET_FILE:aimora_studio_app>" "${CMAKE_CURRENT_BINARY_DIR}/aimora-studio"
            COMMENT "Preserving the portable Julia launcher's build-tree executable path"
            VERBATIM)
endif()

if(EXISTS "${AIMORA_BRANDING_DIR}/aimora-mark.png")
    qt_add_resources(aimora_studio_app aimora_branding
        PREFIX "/aimora/branding"
        BASE "${AIMORA_BRANDING_DIR}"
        FILES "${AIMORA_BRANDING_DIR}/aimora-mark.png")
    if(WIN32 AND EXISTS "${AIMORA_BRANDING_DIR}/aimora.ico")
        enable_language(RC)
        file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/aimora-branding.rc"
            CONTENT "IDI_ICON1 ICON \"${AIMORA_BRANDING_DIR}/aimora.ico\"\n")
        target_sources(aimora_studio_app PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/aimora-branding.rc")
    endif()
endif()

add_custom_target(
    aimora_studio_smoke
    COMMAND
        ${CMAKE_COMMAND} -E env
        QT_QPA_PLATFORM=offscreen
        $<TARGET_FILE:aimora_studio_app>
        --shell-smoke
        --reset-workspace
        --theme
        light
    COMMAND
        ${CMAKE_COMMAND} -E env
        QT_QPA_PLATFORM=offscreen
        $<TARGET_FILE:aimora_studio_app>
        --shell-smoke
        --reset-workspace
        --theme
        dark
    DEPENDS aimora_studio_app
    COMMENT "Running AIMORAStudio light and dark native shell smoke commands"
    VERBATIM
)
