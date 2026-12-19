include(CMakePackageConfigHelpers)

set(XIAO_CMAKE_DIR "${CMAKE_INSTALL_DATADIR}/xiao/cmake")

install(TARGETS xiao_headers EXPORT xiaoTargets)

install(DIRECTORY "${PROJECT_SOURCE_DIR}/include/"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
        FILES_MATCHING
        PATTERN "*.hpp"
        PATTERN "xiao-disasm" EXCLUDE
        PATTERN "defs" EXCLUDE
)

install(EXPORT xiaoTargets
        NAMESPACE xiao::
        DESTINATION "${XIAO_CMAKE_DIR}"
)

configure_package_config_file(
        "${PROJECT_SOURCE_DIR}/cmake/xiaoConfig.cmake.in"
        "${PROJECT_BINARY_DIR}/xiaoConfig.cmake"
        INSTALL_DESTINATION "${XIAO_CMAKE_DIR}"
)

write_basic_package_version_file(
        "${PROJECT_BINARY_DIR}/xiaoConfigVersion.cmake"
        COMPATIBILITY SameMinorVersion
        ARCH_INDEPENDENT
)

install(FILES
        "${PROJECT_BINARY_DIR}/xiaoConfig.cmake"
        "${PROJECT_BINARY_DIR}/xiaoConfigVersion.cmake"
        DESTINATION "${XIAO_CMAKE_DIR}"
)
