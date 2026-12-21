//
// Created by griffith on 17/10/2026.
//

#pragma once

#include <format>
#include <cstdint>
#include <utility>

namespace xiao::ir
{
    //! @brief All of xiao's data types which are representable in the IR
    enum class Type : uint8_t
    {
        i8,
        i16,
        i32,
        i64,
        f32,
        f64,
        ptr,
        unit
    };

    enum class ParamPurpose : uint8_t
    {
        normal,
        sret,
        byval
    };

    struct AbiParam
    {
        Type         ty { };
        ParamPurpose purpose { ParamPurpose::normal };
        uint32_t     size { };

        constexpr AbiParam( ) = default;

        constexpr AbiParam( const Type t ) noexcept : ty { t } { }

        constexpr AbiParam( const Type t, const ParamPurpose p, const uint32_t bytes = 0 ) noexcept :
            ty { t },
            purpose { p },
            size { bytes }
        {
        }

        [[nodiscard]] static constexpr AbiParam sret( ) noexcept
        { return { Type::ptr, ParamPurpose::sret }; }

        [[nodiscard]] static constexpr AbiParam byval( const uint32_t bytes ) noexcept
        { return { Type::ptr, ParamPurpose::byval, bytes }; }

        [[nodiscard]] friend constexpr bool operator== ( const AbiParam&, const AbiParam& ) = default;
    };

    [[nodiscard]] constexpr bool is_int( const Type t ) noexcept
    { return t == Type::i8 || t == Type::i16 || t == Type::i32 || t == Type::i64 || t == Type::ptr; }

    [[nodiscard]] constexpr bool is_float( const Type t ) noexcept
    { return t == Type::f32 || t == Type::f64; }

    [[nodiscard]] constexpr uint8_t bit_width( const Type t ) noexcept
    {
        switch ( t )
        {
            case Type::i8: return 8;
            case Type::i16: return 16;
            case Type::i32: return 32;
            case Type::f32: return 32;
            case Type::i64:
            case Type::f64:
            case Type::ptr: return 64;
            case Type::unit: return 0;
        }
        return 0;
    }
} // namespace xiao::ir

//! @brief std::formatter specialisation for ir::Type for formatting.
template <>
struct std::formatter< xiao::ir::Type >
{
    constexpr auto parse( auto& ctx )
    { return ctx.begin( ); }

    auto format( xiao::ir::Type t, auto& ctx ) const
    {
        switch ( t )
        {
            case xiao::ir::Type::i8: return std::format_to( ctx.out( ), "i8" );
            case xiao::ir::Type::i16: return std::format_to( ctx.out( ), "i16" );
            case xiao::ir::Type::i32: return std::format_to( ctx.out( ), "i32" );
            case xiao::ir::Type::i64: return std::format_to( ctx.out( ), "i64" );
            case xiao::ir::Type::f32: return std::format_to( ctx.out( ), "f32" );
            case xiao::ir::Type::f64: return std::format_to( ctx.out( ), "f64" );
            case xiao::ir::Type::ptr: return std::format_to( ctx.out( ), "ptr" );
            case xiao::ir::Type::unit: return std::format_to( ctx.out( ), "unit" );
        }
        std::unreachable( );
    }
};

template <>
struct std::formatter< xiao::ir::AbiParam >
{
    constexpr auto parse( auto& ctx )
    { return ctx.begin( ); }

    auto format( const xiao::ir::AbiParam& p, auto& ctx ) const
    {
        switch ( p.purpose )
        {
            case xiao::ir::ParamPurpose::sret: return std::format_to( ctx.out( ), "sret {}", p.ty );
            case xiao::ir::ParamPurpose::byval: return std::format_to( ctx.out( ), "byval({}) {}", p.size, p.ty );
            default: return std::format_to( ctx.out( ), "{}", p.ty );
        }
    }
};
