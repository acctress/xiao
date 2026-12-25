#pragma once

#include <string_view>

#define XIAO_VERSION_MAJOR  0
#define XIAO_VERSION_MINOR  4
#define XIAO_VERSION_PATCH  0
#define XIAO_STRINGIFY_( x ) #x
#define XIAO_STRINGIFY( x )  XIAO_STRINGIFY_( x )
#define XIAO_VERSION_STRING                                                                                      \
    XIAO_STRINGIFY( XIAO_VERSION_MAJOR ) "." XIAO_STRINGIFY( XIAO_VERSION_MINOR ) "." XIAO_STRINGIFY( XIAO_VERSION_PATCH )

namespace xiao
{
    inline constexpr int              version_major = XIAO_VERSION_MAJOR;
    inline constexpr int              version_minor = XIAO_VERSION_MINOR;
    inline constexpr int              version_patch = XIAO_VERSION_PATCH;
    inline constexpr std::string_view version       = XIAO_VERSION_STRING;
} // namespace xiao
