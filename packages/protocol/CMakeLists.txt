# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
add_library(
    aimora_studio_protocol
    STATIC
        include/aimora/studio/protocol/client_configuration.hpp
        include/aimora/studio/protocol/frame_codec.hpp
        include/aimora/studio/protocol/generated/service_protocol.hpp
        include/aimora/studio/protocol/service_client.hpp
        include/aimora/studio/protocol/service_message.hpp
        include/aimora/studio/protocol/service_process.hpp
        src/client_configuration.cpp
        src/frame_codec.cpp
        src/generated/service_protocol.cpp
        src/service_client.cpp
        src/service_message.cpp
        src/service_process.cpp
)
add_library(AIMORA::StudioProtocol ALIAS aimora_studio_protocol)

set_target_properties(aimora_studio_protocol PROPERTIES EXPORT_NAME StudioProtocol)

target_include_directories(
    aimora_studio_protocol
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_link_libraries(aimora_studio_protocol PUBLIC Qt6::Core Qt6::Network)
aimora_target_defaults(aimora_studio_protocol)

if(BUILD_TESTING)
    add_executable(aimora_protocol_boundary_corpus
        fuzz/protocol_fuzzer.cpp
        fuzz/protocol_boundary_corpus.cpp
    )
    target_link_libraries(aimora_protocol_boundary_corpus PRIVATE AIMORA::StudioProtocol)
    aimora_target_defaults(aimora_protocol_boundary_corpus)
    add_test(NAME aimora.protocol-boundary-corpus COMMAND aimora_protocol_boundary_corpus)
    set_tests_properties(aimora.protocol-boundary-corpus PROPERTIES LABELS "protocol;sanitizer")
endif()

if(AIMORA_ENABLE_PROTOCOL_FUZZING)
    if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR MSVC)
        message(FATAL_ERROR "Protocol fuzzing requires a Clang toolchain with libFuzzer support.")
    endif()
    target_compile_options(aimora_studio_protocol PRIVATE -fsanitize=fuzzer-no-link)
    target_link_options(aimora_studio_protocol INTERFACE -fsanitize=fuzzer-no-link)
    add_executable(aimora_protocol_fuzzer fuzz/protocol_fuzzer.cpp)
    target_link_libraries(aimora_protocol_fuzzer PRIVATE AIMORA::StudioProtocol)
    aimora_target_defaults(aimora_protocol_fuzzer)
    target_compile_options(aimora_protocol_fuzzer PRIVATE -fsanitize=fuzzer)
    target_link_options(aimora_protocol_fuzzer PRIVATE -fsanitize=fuzzer)
endif()
