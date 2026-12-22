cmake_minimum_required(VERSION 3.25)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/Version.cmake")

project(xiao
        VERSION ${XIAO_VERSION}
        LANGUAGES C CXX)

message(STATUS "xiao version: ${PROJECT_VERSION}")

option(XIAO_TESTS "build the xiao test suite (fetches Catch2)" ${PROJECT_IS_TOP_LEVEL})
option(XIAO_DISASM "fetch Zydis for xiao-disasm and the encoding round-trip tests" ${PROJECT_IS_TOP_LEVEL})
option(XIAO_ISAGEN "build xiao-isagen and regenerate the x86 instruction tables" ${PROJECT_IS_TOP_LEVEL})
option(XIAO_EXAMPLES "build the examples and run them as tests" ${PROJECT_IS_TOP_LEVEL})
option(XIAO_BENCH "build the optimiser benchmarks (xiao_bench, fetches Catch2)" OFF)
option(XIAO_INSTALL "generate install rules and the xiao CMake package" ${PROJECT_IS_TOP_LEVEL})

if (POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif ()

if (PROJECT_IS_TOP_LEVEL)
    set(CMAKE_CXX_STANDARD 23)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set_property(GLOBAL PROPERTY USE_FOLDERS ON)
    if (MSVC)
        add_compile_options(/MP)
    endif ()
endif ()

include(GNUInstallDirs)

add_library(xiao_headers INTERFACE)
add_library(xiao::xiao ALIAS xiao_headers)
set_target_properties(xiao_headers PROPERTIES EXPORT_NAME xiao)

target_include_directories(xiao_headers INTERFACE
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_compile_features(xiao_headers INTERFACE cxx_std_23)
target_link_libraries(xiao_headers INTERFACE ${CMAKE_DL_LIBS})

if (XIAO_ISAGEN)
    include("${PROJECT_SOURCE_DIR}/cmake/ISAGen.cmake")
    add_subdirectory(tools/xiao-isagen)

    file(GLOB XIAO_X86_ISA CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/include/xiao/isa/x86/inst/defs/*.isa")
    set(XIAO_X86_GEN_TESTS "${PROJECT_BINARY_DIR}/generated/tests/x86_insts_test.cpp")

    xiao_isagen(xiao_x86_gen
            HEADER "${PROJECT_SOURCE_DIR}/include/xiao/isa/x86/inst/gen/insts.hpp"
            TESTS "${XIAO_X86_GEN_TESTS}"
            INPUTS ${XIAO_X86_ISA}
    )
    add_dependencies(xiao_headers xiao_x86_gen)
endif ()

if (XIAO_DISASM)
    include("${PROJECT_SOURCE_DIR}/cmake/Zydis.cmake")
endif ()

if (XIAO_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif ()

if (XIAO_EXAMPLES)
    enable_testing()
    add_subdirectory(examples)
endif ()

if (XIAO_BENCH)
    add_subdirectory(bench)
endif ()

if (XIAO_INSTALL)
    include("${PROJECT_SOURCE_DIR}/cmake/Install.cmake")
endif ()
