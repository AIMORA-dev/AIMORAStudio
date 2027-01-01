# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
include(CMakePackageConfigHelpers)

if(EXISTS "${AIMORA_BRANDING_DIR}/aimora-mark.png")
    install(FILES "${AIMORA_BRANDING_DIR}/aimora-mark.png"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/1024x1024/apps"
        RENAME aimora-studio.png)
    if(EXISTS "${AIMORA_BRANDING_DIR}/aimora-mark.svg")
        install(FILES "${AIMORA_BRANDING_DIR}/aimora-mark.svg"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps"
            RENAME aimora-studio.svg)
    endif()
    if(EXISTS "${AIMORA_BRANDING_DIR}/aimora.icns")
        install(FILES "${AIMORA_BRANDING_DIR}/aimora.icns"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/aimora-studio/branding")
    endif()
    if(UNIX AND NOT APPLE AND EXISTS "${AIMORA_BRANDING_DIR}/aimora-studio.desktop")
        install(FILES "${AIMORA_BRANDING_DIR}/aimora-studio.desktop"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
    endif()
endif()

set(AIMORA_STUDIO_LIBRARY_TARGETS
    aimora_studio_core
    aimora_studio_protocol
    aimora_studio_canvas
    aimora_studio_renderer
    aimora_studio_inspector
    aimora_studio_catalog
    aimora_studio_commands
    aimora_studio_themes
    aimora_studio_shell
    ${AIMORA_STUDIO_RENDERER_RESOURCE_TARGETS}
)

if(APPLE)
    # The installed executable must resolve Qt without the developer SDK.
    set_property(TARGET aimora_studio_app PROPERTY
        INSTALL_RPATH "@executable_path/../Frameworks")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    file(RELATIVE_PATH aimora_install_lib_from_bin
        "${CMAKE_INSTALL_FULL_BINDIR}" "${CMAKE_INSTALL_FULL_LIBDIR}")
    set_property(TARGET aimora_studio_app APPEND PROPERTY
        INSTALL_RPATH "\$ORIGIN/${aimora_install_lib_from_bin}")
endif()

install(
    TARGETS
        ${AIMORA_STUDIO_LIBRARY_TARGETS}
        aimora_studio_app
    EXPORT AIMORAStudioTargets
    BUNDLE DESTINATION .
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
)

if(WIN32 OR UNIX)
    set(aimora_deploy_options)
    if(APPLE AND AIMORA_VERIFY_MACOS_STAGING)
        # CI signs nested bundles after all Qt deployment changes are complete.
        list(APPEND aimora_deploy_options DEPLOY_TOOL_OPTIONS "-no-codesign")
    endif()
    qt6_generate_deploy_app_script(
        TARGET aimora_studio_app
        OUTPUT_SCRIPT AIMORA_STUDIO_RUNTIME_DEPLOY_SCRIPT
        ${aimora_deploy_options}
    )
    install(SCRIPT "${AIMORA_STUDIO_RUNTIME_DEPLOY_SCRIPT}")
endif()

if(WIN32 AND MSVC AND AIMORA_ENABLE_SANITIZERS)
    get_filename_component(AIMORA_COMPILER_RUNTIME_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
    find_file(AIMORA_ADDRESS_SANITIZER_RUNTIME
        NAMES clang_rt.asan_dynamic-x86_64.dll
        PATHS "${AIMORA_COMPILER_RUNTIME_DIR}"
        NO_DEFAULT_PATH
        REQUIRED
    )
    install(FILES "${AIMORA_ADDRESS_SANITIZER_RUNTIME}"
        DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

foreach(package_name IN ITEMS core protocol canvas renderer inspector catalog commands themes shell)
    install(
        DIRECTORY "${PROJECT_SOURCE_DIR}/packages/${package_name}/include/"
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
        FILES_MATCHING PATTERN "*.hpp"
    )
endforeach()

install(
    FILES "${PROJECT_BINARY_DIR}/generated/aimora/studio/core/version.hpp"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/aimora/studio/core"
)

configure_package_config_file(
    "${PROJECT_SOURCE_DIR}/cmake/AIMORAStudioConfig.cmake.in"
    "${PROJECT_BINARY_DIR}/AIMORAStudioConfig.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/AIMORAStudio"
)

write_basic_package_version_file(
    "${PROJECT_BINARY_DIR}/AIMORAStudioConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

install(
    EXPORT AIMORAStudioTargets
    FILE AIMORAStudioTargets.cmake
    NAMESPACE AIMORA::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/AIMORAStudio"
)

install(
    FILES
        "${PROJECT_BINARY_DIR}/AIMORAStudioConfig.cmake"
        "${PROJECT_BINARY_DIR}/AIMORAStudioConfigVersion.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/AIMORAStudio"
)

set(CPACK_PACKAGE_NAME "AIMORAStudio")
set(CPACK_PACKAGE_VENDOR "AIMORA")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Native AIMORAStudio desktop shell")
set(CPACK_RESOURCE_FILE_LICENSE "${PROJECT_SOURCE_DIR}/LICENSE")
set(CPACK_GENERATOR "TGZ;ZIP")
include(CPack)
