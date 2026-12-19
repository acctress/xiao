file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/../include/xiao/version.hpp" xiao_version_lines
        REGEX "^#define[ \t]+XIAO_VERSION_(MAJOR|MINOR|PATCH)[ \t]+[0-9]+")

foreach (line IN LISTS xiao_version_lines)
    string(REGEX MATCH "XIAO_VERSION_([A-Z]+)[ \t]+([0-9]+)" _ "${line}")
    set(xiao_version_${CMAKE_MATCH_1} ${CMAKE_MATCH_2})
endforeach ()

if (NOT DEFINED xiao_version_MAJOR OR NOT DEFINED xiao_version_MINOR OR NOT DEFINED xiao_version_PATCH)
    message(FATAL_ERROR "xiao: could not read XIAO_VERSION_MAJOR, _MINOR and _PATCH from include/xiao/version.hpp")
endif ()

set(XIAO_VERSION "${xiao_version_MAJOR}.${xiao_version_MINOR}.${xiao_version_PATCH}")
