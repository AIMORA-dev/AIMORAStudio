# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# Run with cmake -P tools/export-branding.cmake from the Studio checkout.
find_program(IMAGEMAGICK_EXECUTABLE NAMES magick REQUIRED)
if(NOT DEFINED AIMORA_BRANDING_DIR)
    set(AIMORA_BRANDING_DIR "${CMAKE_CURRENT_LIST_DIR}/../../AIMORAResources/branding")
endif()
function(export_brand_asset)
    execute_process(COMMAND "${IMAGEMAGICK_EXECUTABLE}" ${ARGV}
        RESULT_VARIABLE export_result)
    if(NOT export_result EQUAL 0)
        message(FATAL_ERROR "AIMORA brand export failed: ${export_result}")
    endif()
endfunction()
export_brand_asset(-background none "${AIMORA_BRANDING_DIR}/aimora-mark.svg"
    -resize 1024x1024 "${AIMORA_BRANDING_DIR}/aimora-mark.png")
export_brand_asset(-background none "${AIMORA_BRANDING_DIR}/aimora-wordmark.svg"
    -resize 1520x512 "${AIMORA_BRANDING_DIR}/aimora-wordmark.png")
export_brand_asset("${AIMORA_BRANDING_DIR}/aimora-mark.png"
    -define icon:auto-resize=256,128,64,48,32,24,16 "${AIMORA_BRANDING_DIR}/aimora.ico")
export_brand_asset("${AIMORA_BRANDING_DIR}/aimora-mark.png" "${AIMORA_BRANDING_DIR}/aimora.icns")
