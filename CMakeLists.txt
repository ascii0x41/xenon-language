
cmake_minimum_required(VERSION 3.20)

project(
    XenonCompiler
    VERSION 0.1.3
    LANGUAGES CXX
)

include(GNUInstallDirs)

# ==================================================
# Options
# ==================================================

option(ENABLE_ASAN "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(XENON_BUILD_TOOLS "Build Xenon development tools and smoke tests" OFF)

set(XEC_VERSION "${PROJECT_VERSION}" CACHE STRING "Xenon compiler version")

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(FetchContent)

# ==================================================
# Dependencies
# ==================================================

FetchContent_Declare(
    tomlplusplus
    GIT_REPOSITORY https://github.com/marzer/tomlplusplus.git
    GIT_TAG v3.4.0
)

FetchContent_MakeAvailable(tomlplusplus)

# ==================================================
# Build configuration
# ==================================================

function(xenon_configure_target target)

    target_compile_features(${target} PRIVATE cxx_std_20)

    if(MSVC)
        target_compile_options(${target} PRIVATE
            /W4
            /permissive-
        )

        if(WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()

    elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        target_compile_options(${target} PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wshadow
            -Wconversion
            -Wnon-virtual-dtor
            -Wold-style-cast
        )

        if(WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()

    # Sanitizers
    if(ENABLE_ASAN AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        target_compile_options(${target} PRIVATE
            -fsanitize=address,undefined
            -fno-omit-frame-pointer
        )

        target_link_options(${target} PRIVATE
            -fsanitize=address,undefined
        )
    endif()

endfunction()

# ==================================================
# Shared sources
# ==================================================

add_library(xenon_common STATIC
    xec/src/common/source/source_file.cpp
    xec/src/common/source/source_file_manager.cpp
    xec/src/common/diagnostics/diagnostic_collector.cpp
)

target_include_directories(xenon_common PUBLIC
    "${PROJECT_SOURCE_DIR}/xec/src"
)

target_link_libraries(xenon_common PUBLIC
    tomlplusplus::tomlplusplus
)

xenon_configure_target(xenon_common)

# ==================================================
# Main compiler
# ==================================================

file(GLOB_RECURSE XEC_SOURCES CONFIGURE_DEPENDS
    "${PROJECT_SOURCE_DIR}/xec/src/*.cpp"
)

list(REMOVE_ITEM XEC_SOURCES
    "${PROJECT_SOURCE_DIR}/xec/src/main.cpp"
    "${PROJECT_SOURCE_DIR}/xec/src/common/source/source_file.cpp"
    "${PROJECT_SOURCE_DIR}/xec/src/common/source/source_file_manager.cpp"
    "${PROJECT_SOURCE_DIR}/xec/src/common/diagnostics/diagnostic_collector.cpp"
)

add_executable(xec
    xec/main.cpp
    ${XEC_SOURCES}
)

install(
    TARGETS xec
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)

target_include_directories(xec PRIVATE
    "${PROJECT_SOURCE_DIR}/xec/src"
)

target_compile_definitions(xec PRIVATE
    XEC_VERSION="${XEC_VERSION}"
)

target_link_libraries(xec PRIVATE
    xenon_common
    tomlplusplus::tomlplusplus
)

xenon_configure_target(xec)

# ==================================================
# Development tools
# ==================================================

if(XENON_BUILD_TOOLS)

    add_executable(xenon-parse
        xec/tools/xenon-parse.cpp
        xec/src/lexer/lexer.cpp
        xec/src/lexer/token.cpp
        xec/src/parser/parser.cpp
    )

    target_include_directories(xenon-parse PRIVATE
        "${PROJECT_SOURCE_DIR}/xec/src"
    )
    target_link_libraries(xenon-parse PRIVATE xenon_common)
    xenon_configure_target(xenon-parse)

    add_executable(xenon-verify
        xec/tools/xenon-verify.cpp
        xec/src/common/diagnostics/diagnostic_formatter.cpp
        xec/src/lexer/lexer.cpp
        xec/src/lexer/token.cpp
        xec/src/parser/parser.cpp
    )
    target_include_directories(xenon-verify PRIVATE
        "${PROJECT_SOURCE_DIR}/xec/src"
    )
    target_compile_definitions(xenon-verify PRIVATE
        XENON_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    )
    target_link_libraries(xenon-verify PRIVATE xenon_common)
    xenon_configure_target(xenon-verify)

    # Lexer CLI
    add_executable(xenon-lex
        xec/tools/xenon-lex.cpp
        xec/src/lexer/lexer.cpp
        xec/src/lexer/token.cpp
    )

    target_include_directories(xenon-lex PRIVATE
        "${PROJECT_SOURCE_DIR}/xec/src"
    )

    target_link_libraries(xenon-lex PRIVATE
        xenon_common
    )

    xenon_configure_target(xenon-lex)


    # AST smoke test
    add_executable(xenon-ast
        xec/tools/xenon-ast.cpp
    )

    target_link_libraries(xenon-ast PRIVATE
        xenon_common
    )

    xenon_configure_target(xenon-ast)

    
    # ==================================================
    # Testing
    # ==================================================
    
    enable_testing()

    add_executable(xec-config-tests
        xec/tests/config_tests.cpp
        xec/src/common/config/config_resolver.cpp
        xec/src/common/config/environment.cpp
        xec/src/common/config/project_config.cpp
        xec/src/common/config/toolchain_config.cpp
        xec/src/common/installation/installation_paths.cpp
    )
    target_include_directories(xec-config-tests PRIVATE
        "${PROJECT_SOURCE_DIR}/xec/src"
    )
    target_link_libraries(xec-config-tests PRIVATE
        tomlplusplus::tomlplusplus
    )
    xenon_configure_target(xec-config-tests)
    add_test(NAME xec-config-tests COMMAND xec-config-tests)

    add_executable(xec-types-tests
        xec/tools/xec-types-tests.cpp
    )
    target_include_directories(xec-types-tests PRIVATE
        "${PROJECT_SOURCE_DIR}/xec/src"
    )
    xenon_configure_target(xec-types-tests)
    add_test(NAME xec-types-tests COMMAND xec-types-tests)

    add_executable(xec-typed-ast-tests
        xec/tools/xec-typed-ast-tests.cpp
    )
    target_include_directories(xec-typed-ast-tests PRIVATE
        "${PROJECT_SOURCE_DIR}/xec/src"
    )
    xenon_configure_target(xec-typed-ast-tests)
    add_test(NAME xec-typed-ast-tests COMMAND xec-typed-ast-tests)

    add_executable(xec-analyser-collection-test
        xec/tools/xec-analyser-collection-test.cpp
    )
    target_include_directories(xec-analyser-collection-test PRIVATE
        "${PROJECT_SOURCE_DIR}/xec/src"
    )
    target_link_libraries(xec-analyser-collection-test PRIVATE xenon_common)
    xenon_configure_target(xec-analyser-collection-test)
    add_test(NAME xec-analyser-collection-test COMMAND xec-analyser-collection-test)

    add_executable(xec-body-checker-test
        xec/tools/xec-body-checker-test.cpp
    )
    target_include_directories(xec-body-checker-test PRIVATE
        "${PROJECT_SOURCE_DIR}/xec/src"
    )
    target_link_libraries(xec-body-checker-test PRIVATE xenon_common)
    xenon_configure_target(xec-body-checker-test)
    add_test(NAME xec-body-checker-test COMMAND xec-body-checker-test)

    add_executable(xec-const-eval-test
        xec/tools/xec-const-eval-test.cpp
    )
    target_include_directories(xec-const-eval-test PRIVATE
        "${PROJECT_SOURCE_DIR}/xec/src"
    )
    target_link_libraries(xec-const-eval-test PRIVATE xenon_common)
    xenon_configure_target(xec-const-eval-test)
    add_test(NAME xec-const-eval-test COMMAND xec-const-eval-test)

    add_executable(xec-const-folder-test
        xec/tools/xec-const-folder-test.cpp
    )
    target_include_directories(xec-const-folder-test PRIVATE
        "${PROJECT_SOURCE_DIR}/xec/src"
    )
    xenon_configure_target(xec-const-folder-test)
    add_test(NAME xec-const-folder-test COMMAND xec-const-folder-test)

    add_executable(xec-intrinsics-test
        xec/tools/xec-intrinsics-test.cpp
    )
    target_include_directories(xec-intrinsics-test PRIVATE
        "${PROJECT_SOURCE_DIR}/xec/src"
    )
    xenon_configure_target(xec-intrinsics-test)
    add_test(NAME xec-intrinsics-test COMMAND xec-intrinsics-test)

    add_test(
        NAME xenon-verify-sample-particles
        COMMAND xenon-verify "${PROJECT_SOURCE_DIR}/tests/parser/sample_particles.xe"
    )
endif()

# ==================================================
# Configuration summary
# ==================================================

message(STATUS "")
message(STATUS "========== Xenon Configuration ==========")
message(STATUS "Version:          ${XEC_VERSION}")
message(STATUS "C++ standard:     C++20")
message(STATUS "Sanitizers:       ${ENABLE_ASAN}")
message(STATUS "Warnings as errors: ${WARNINGS_AS_ERRORS}")

if (XENON_BUILD_TOOLS)
    message(STATUS "Build tools:       ON")
endif()

message(STATUS "=========================================")
message(STATUS "")
