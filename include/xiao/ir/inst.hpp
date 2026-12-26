//
// Created by griffith on 17/10/2026.
//

#pragma once

#include <xiao/ir/value.hpp>

#include <iterator>
#include <string_view>
#include <utility>

namespace xiao::ir
{
    //! @brief An enum of all IR instruction opcodes.
    enum class IROp
    {
        iconst,
        iadd,
        isub,
        imul,
        idiv,
        icmp,
        br,
        brif,
        ret,
        call,
        store,
        load,
        band,
        bor,
        bxor,
        bnot,
        ineg,
        ishl,
        ushr,
        sshr,
        udiv,
        srem,
        urem,
        select,
        uextend,
        sextend,
        ireduce,
        symbol_value,
        func_addr,
        call_indirect,
        stack_addr,
        rotl,
        rotr,
        bswap,
        clz,
        ctz,
        popcnt,
        umulhi,
        smulhi,
        trap,
        trapz,
        trapnz,
        f32const,
        f64const,
        bitcast,
        fadd,
        fsub,
        fmul,
        fdiv,
        fneg,
        fabs,
        sqrt,
        ceil,
        floor,
        trunc,
        nearest,
        fmin,
        fmax,
        fcopysign,
        fcmp,
        fcvt_from_sint,
        fcvt_from_uint,
        fcvt_to_sint,
        fcvt_to_uint,
        fcvt_to_sint_sat,
        fcvt_to_uint_sat,
        fpromote,
        fdemote,
        br_table,
    };

    enum class TrapCode : uint16_t
    {
        unreachable,
        integer_overflow,
        integer_division_by_zero,
        bad_conversion_to_integer,
        user = 0x100,
    };

    [[nodiscard]] constexpr TrapCode user_trap( const uint8_t n ) noexcept
    { return static_cast< TrapCode >( static_cast< uint16_t >( TrapCode::user ) + n ); }

    //! @brief Condition kinds for icmp.
    enum class ICmpCC : uint8_t
    {
        eq,
        ne,
        slt,
        sle,
        sgt,
        sge,
        ult,
        ule,
        ugt,
        uge
    };

    enum class FloatCC : uint8_t
    {
        ord,
        uno,
        eq,
        ne,
        one,
        ueq,
        lt,
        le,
        gt,
        ge,
        ult,
        ule,
        ugt,
        uge
    };

    //! @brief A single IR instruction in SSA form.
    //! @note Operands are stored in a flat pool in an owning IRFunction,
    //! indexed by `ops_offset` and `ops_count`.
    struct IRInst
    {
        IROp     op { };
        ICmpCC   cc { };
        ValueRef result { };
        uint32_t ops_offset { };
        uint16_t ops_count { };
        uint64_t imm { };
    };

    //! @brief Read the offset out of `inst.imm`
    [[nodiscard]] constexpr int32_t mem_offset( const IRInst& inst ) noexcept
    { return static_cast< int32_t >( static_cast< int64_t >( inst.imm ) ); }

    [[nodiscard]] constexpr uint64_t slot_imm( const StackSlotRef ref, const int32_t offset ) noexcept
    { return static_cast< uint64_t >( ref.id ) | static_cast< uint64_t >( static_cast< uint32_t >( offset ) ) << 32; }

    [[nodiscard]] constexpr StackSlotRef slot_of( const IRInst& inst ) noexcept
    { return StackSlotRef { static_cast< uint32_t >( inst.imm ) }; }

    [[nodiscard]] constexpr int32_t slot_offset( const IRInst& inst ) noexcept
    { return static_cast< int32_t >( static_cast< uint32_t >( inst.imm >> 32 ) ); }

    [[nodiscard]] constexpr TrapCode trap_code( const IRInst& inst ) noexcept
    { return static_cast< TrapCode >( static_cast< uint16_t >( inst.imm ) ); }

    [[nodiscard]] constexpr FloatCC float_cc( const IRInst& inst ) noexcept
    { return static_cast< FloatCC >( inst.imm ); }

    [[nodiscard]] constexpr bool is_pure( const IROp op ) noexcept
    {
        using enum IROp;
        switch ( op )
        {
            case iconst:
            case f32const:
            case f64const:
            case iadd:
            case isub:
            case imul:
            case ineg:
            case umulhi:
            case smulhi:
            case band:
            case bor:
            case bxor:
            case bnot:
            case ishl:
            case ushr:
            case sshr:
            case rotl:
            case rotr:
            case bswap:
            case clz:
            case ctz:
            case popcnt:
            case icmp:
            case fcmp:
            case select:
            case uextend:
            case sextend:
            case ireduce:
            case bitcast:
            case fcvt_from_sint:
            case fcvt_from_uint:
            case fcvt_to_sint_sat:
            case fcvt_to_uint_sat:
            case fpromote:
            case fdemote:
            case fadd:
            case fsub:
            case fmul:
            case fdiv:
            case fneg:
            case fabs:
            case sqrt:
            case ceil:
            case floor:
            case trunc:
            case nearest:
            case fmin:
            case fmax:
            case fcopysign:
            case symbol_value:
            case func_addr:
            case stack_addr: return true;
            default: return false;
        }
    }
} // namespace xiao::ir

template <>
struct std::formatter< xiao::ir::IROp >
{
    constexpr auto parse( auto& ctx )
    { return ctx.begin( ); }

    auto format( xiao::ir::IROp op, auto& ctx ) const
    {
        using enum xiao::ir::IROp;
        switch ( op )
        {
            case iconst: return std::format_to( ctx.out( ), "iconst" );
            case iadd: return std::format_to( ctx.out( ), "iadd" );
            case isub: return std::format_to( ctx.out( ), "isub" );
            case imul: return std::format_to( ctx.out( ), "imul" );
            case idiv: return std::format_to( ctx.out( ), "idiv" );
            case icmp: return std::format_to( ctx.out( ), "icmp" );
            case br: return std::format_to( ctx.out( ), "br" );
            case brif: return std::format_to( ctx.out( ), "brif" );
            case ret: return std::format_to( ctx.out( ), "ret" );
            case call: return std::format_to( ctx.out( ), "call" );
            case store: return std::format_to( ctx.out( ), "store" );
            case load: return std::format_to( ctx.out( ), "load" );
            case band: return std::format_to( ctx.out( ), "band" );
            case bor: return std::format_to( ctx.out( ), "bor" );
            case bxor: return std::format_to( ctx.out( ), "bxor" );
            case bnot: return std::format_to( ctx.out( ), "bnot" );
            case ineg: return std::format_to( ctx.out( ), "ineg" );
            case ishl: return std::format_to( ctx.out( ), "ishl" );
            case ushr: return std::format_to( ctx.out( ), "ushr" );
            case sshr: return std::format_to( ctx.out( ), "sshr" );
            case udiv: return std::format_to( ctx.out( ), "udiv" );
            case srem: return std::format_to( ctx.out( ), "srem" );
            case urem: return std::format_to( ctx.out( ), "urem" );
            case select: return std::format_to( ctx.out( ), "select" );
            case uextend: return std::format_to( ctx.out( ), "uextend" );
            case sextend: return std::format_to( ctx.out( ), "sextend" );
            case ireduce: return std::format_to( ctx.out( ), "ireduce" );
            case symbol_value: return std::format_to( ctx.out( ), "symbol_value" );
            case func_addr: return std::format_to( ctx.out( ), "func_addr" );
            case call_indirect: return std::format_to( ctx.out( ), "call_indirect" );
            case stack_addr: return std::format_to( ctx.out( ), "stack_addr" );
            case rotl: return std::format_to( ctx.out( ), "rotl" );
            case rotr: return std::format_to( ctx.out( ), "rotr" );
            case bswap: return std::format_to( ctx.out( ), "bswap" );
            case clz: return std::format_to( ctx.out( ), "clz" );
            case ctz: return std::format_to( ctx.out( ), "ctz" );
            case popcnt: return std::format_to( ctx.out( ), "popcnt" );
            case umulhi: return std::format_to( ctx.out( ), "umulhi" );
            case smulhi: return std::format_to( ctx.out( ), "smulhi" );
            case trap: return std::format_to( ctx.out( ), "trap" );
            case trapz: return std::format_to( ctx.out( ), "trapz" );
            case trapnz: return std::format_to( ctx.out( ), "trapnz" );
            case f32const: return std::format_to( ctx.out( ), "f32const" );
            case f64const: return std::format_to( ctx.out( ), "f64const" );
            case bitcast: return std::format_to( ctx.out( ), "bitcast" );
            case fadd: return std::format_to( ctx.out( ), "fadd" );
            case fsub: return std::format_to( ctx.out( ), "fsub" );
            case fmul: return std::format_to( ctx.out( ), "fmul" );
            case fdiv: return std::format_to( ctx.out( ), "fdiv" );
            case fneg: return std::format_to( ctx.out( ), "fneg" );
            case fabs: return std::format_to( ctx.out( ), "fabs" );
            case sqrt: return std::format_to( ctx.out( ), "sqrt" );
            case ceil: return std::format_to( ctx.out( ), "ceil" );
            case floor: return std::format_to( ctx.out( ), "floor" );
            case trunc: return std::format_to( ctx.out( ), "trunc" );
            case nearest: return std::format_to( ctx.out( ), "nearest" );
            case fmin: return std::format_to( ctx.out( ), "fmin" );
            case fmax: return std::format_to( ctx.out( ), "fmax" );
            case fcopysign: return std::format_to( ctx.out( ), "fcopysign" );
            case fcmp: return std::format_to( ctx.out( ), "fcmp" );
            case fcvt_from_sint: return std::format_to( ctx.out( ), "fcvt_from_sint" );
            case fcvt_from_uint: return std::format_to( ctx.out( ), "fcvt_from_uint" );
            case fcvt_to_sint: return std::format_to( ctx.out( ), "fcvt_to_sint" );
            case fcvt_to_uint: return std::format_to( ctx.out( ), "fcvt_to_uint" );
            case fcvt_to_sint_sat: return std::format_to( ctx.out( ), "fcvt_to_sint_sat" );
            case fcvt_to_uint_sat: return std::format_to( ctx.out( ), "fcvt_to_uint_sat" );
            case fpromote: return std::format_to( ctx.out( ), "fpromote" );
            case fdemote: return std::format_to( ctx.out( ), "fdemote" );
            case br_table: return std::format_to( ctx.out( ), "br_table" );
        }
        return ctx.out( );
    }
};

template <>
struct std::formatter< xiao::ir::FloatCC >
{
    constexpr auto parse( auto& ctx )
    { return ctx.begin( ); }

    auto format( xiao::ir::FloatCC cc, auto& ctx ) const
    {
        constexpr std::string_view names[] = { "ord", "uno", "eq", "ne", "one", "ueq", "lt", "le", "gt", "ge", "ult", "ule", "ugt", "uge" };
        const auto                 i       = static_cast< std::size_t >( cc );
        return std::format_to( ctx.out( ), "{}", i < std::size( names ) ? names[ i ] : std::string_view { "?" } );
    }
};

template <>
struct std::formatter< xiao::ir::ICmpCC >
{
    constexpr auto parse( auto& ctx )
    { return ctx.begin( ); }

    auto format( xiao::ir::ICmpCC cc, auto& ctx ) const
    {
        using enum xiao::ir::ICmpCC;
        switch ( cc )
        {
            case eq: return std::format_to( ctx.out( ), "eq" );
            case ne: return std::format_to( ctx.out( ), "ne" );
            case slt: return std::format_to( ctx.out( ), "slt" );
            case sle: return std::format_to( ctx.out( ), "sle" );
            case sgt: return std::format_to( ctx.out( ), "sgt" );
            case sge: return std::format_to( ctx.out( ), "sge" );
            case ult: return std::format_to( ctx.out( ), "ult" );
            case ule: return std::format_to( ctx.out( ), "ule" );
            case ugt: return std::format_to( ctx.out( ), "ugt" );
            case uge: return std::format_to( ctx.out( ), "uge" );
        }
        std::unreachable( );
    }
};

template <>
struct std::formatter< xiao::ir::IRInst >
{
    constexpr auto parse( auto& ctx )
    { return ctx.begin( ); }

    auto format( const xiao::ir::IRInst& inst, auto& ctx ) const
    {
        if ( inst.op == xiao::ir::IROp::iconst )
            return std::format_to( ctx.out( ), "v{} = {} {} #{}", inst.result.id, inst.op, xiao::ir::Type::i64, inst.imm );
        if ( inst.op == xiao::ir::IROp::icmp )
            return std::format_to( ctx.out( ), "v{} = {} {} v{} v{}", inst.result.id, inst.op, inst.cc, inst.ops_offset,
                                   inst.ops_offset + 1 );
        return std::format_to( ctx.out( ), "v{} = {} [ops {}..{}]", inst.result.id, inst.op, inst.ops_offset,
                               inst.ops_offset + inst.ops_count );
    }
};

template <>
struct std::formatter< xiao::ir::TrapCode >
{
    constexpr auto parse( auto& ctx )
    { return ctx.begin( ); }

    auto format( xiao::ir::TrapCode code, auto& ctx ) const
    {
        using enum xiao::ir::TrapCode;
        switch ( code )
        {
            case unreachable: return std::format_to( ctx.out( ), "unreachable" );
            case integer_overflow: return std::format_to( ctx.out( ), "integer_overflow" );
            case integer_division_by_zero: return std::format_to( ctx.out( ), "integer_division_by_zero" );
            case bad_conversion_to_integer: return std::format_to( ctx.out( ), "bad_conversion_to_integer" );
            default: break;
        }

        const auto raw = static_cast< uint16_t >( code );
        if ( raw >= static_cast< uint16_t >( user ) ) return std::format_to( ctx.out( ), "user{}", raw - static_cast< uint16_t >( user ) );
        return std::format_to( ctx.out( ), "code{}", raw );
    }
};
