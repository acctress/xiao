#pragma once

#include <xiao-jit/module.hpp>
#include <xiao/codegen/context.hpp>
#include <xiao/ir/builder.hpp>
#include <xiao/ir/module.hpp>
#include <xiao/ir/verifier.hpp>
#include <xiao/isa/host.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace xt
{
    using namespace xiao;
    using ir::Type;
    using ir::ValueRef;
    using Args = std::vector< ValueRef >;

    [[nodiscard]] inline std::vector< std::string > verify( ir::IRFunction& fn )
    {
        ir::IRVerifier v;
        v.visit_function( fn );
        std::vector< std::string > out;
        for ( const auto& e : v.errs ) out.push_back( e.msg );
        return out;
    }

    [[nodiscard]] inline std::string print( const ir::IRModule& m )
    {
        std::string out;
        m.fmt( std::back_inserter( out ) );
        return out;
    }

    [[nodiscard]] inline uint64_t mask( const Type ty, const uint64_t v ) noexcept
    {
        const auto w = ir::bit_width( ty );
        if ( w == 0 || w >= 64 ) return v;
        return v & ( ( uint64_t { 1 } << w ) - 1 );
    }

    [[nodiscard]] inline uint64_t sext( const Type ty, const uint64_t v ) noexcept
    {
        const auto w = ir::bit_width( ty );
        if ( w == 0 || w >= 64 ) return v;
        const auto shift = 64 - w;
        return static_cast< uint64_t >( static_cast< int64_t >( v << shift ) >> shift );
    }

    [[nodiscard]] inline const std::vector< int64_t >& edge_values( )
    {
        static const std::vector< int64_t > values {
            0,
            1,
            -1,
            2,
            -2,
            3,
            7,
            -7,
            42,
            127,
            128,
            -128,
            -129,
            255,
            256,
            32767,
            32768,
            -32768,
            65535,
            65536,
            0x7fffffff,
            -0x7fffffffLL - 1,
            0x80000000LL,
            0xffffffffLL,
            0x100000000LL,
            -0x80000001LL,
            0x123456789abcdefLL,
            -0x123456789abcdefLL,
            std::numeric_limits< int64_t >::max( ),
            std::numeric_limits< int64_t >::min( ),
            std::numeric_limits< int64_t >::max( ) - 1,
            std::numeric_limits< int64_t >::min( ) + 1,
        };
        return values;
    }

    [[nodiscard]] inline ir::IRFunction& clone( ir::IRModule& into, const ir::IRFunction& fn )
    {
        auto&      out   = *into.get( into.declare( "clone", fn.sig.ret, std::span< const ir::AbiParam > { fn.sig.params }, fn.sig.cc ) );
        auto&      arena = *out.arena;
        const auto copy  = [ & ]< typename T >( const std::span< T > s )
        {
            return ir::copy_to_arena( arena, std::vector< std::remove_const_t< T > > { s.begin( ), s.end( ) } );
        };
        out.blocks          = copy( fn.blocks );
        out.insts           = copy( fn.insts );
        out.operands        = copy( fn.operands );
        out.succs           = copy( fn.succs );
        out.values          = copy( fn.values );
        out.block_params    = copy( fn.block_params );
        out.ext_funcs       = copy( fn.ext_funcs );
        out.ext_param_types = copy( fn.ext_param_types );
        out.global_values   = copy( fn.global_values );
        out.signatures      = copy( fn.signatures );
        out.stack_slots     = copy( fn.stack_slots );
        out.srclocs         = copy( fn.srclocs );
        return out;
    }

    [[nodiscard]] inline codegen::Flags opt_flags( )
    { return codegen::Flags { .opt_level = codegen::OptLevel::O1 }; }

    class Jit
    {
    public:
        Jit( ) : Jit( jit::JITBuilder { isa::lookup_host( ) } ) { }

        explicit Jit( jit::JITBuilder builder ) : mod { std::move( builder ) } { }

        ir::IRModule                   irm;
        jit::JITModule                 mod;
        ir::IRModule                   originals;
        std::vector< ir::IRFunction* > unoptimised;

        [[nodiscard]] module::FuncId import( const std::string_view name, const ir::RetTypes ret, const std::vector< ir::AbiParam >& params,
                                             const codegen::CallConv cc = codegen::host_call_conv( ) )
        {
            const auto id
                = mod.declare_function( name, module::Linkage::Import, module::Signature { .params = params, .ret = ret, .cc = cc } );
            REQUIRE( id.has_value( ) );
            return *id;
        }

        [[nodiscard]] module::FuncId declare( const std::string_view name, const ir::RetTypes ret, const std::vector< ir::AbiParam >& params,
                                              const module::Linkage   linkage = module::Linkage::Export,
                                              const codegen::CallConv cc      = codegen::host_call_conv( ) )
        {
            const auto id = mod.declare_function( name, linkage, module::Signature { .params = params, .ret = ret, .cc = cc } );
            REQUIRE( id.has_value( ) );
            return *id;
        }

        template < typename Body >
        void build( const module::FuncId id, Body&& body )
        {
            const auto& decl = mod.declarations( ).get( id );
            const auto  ref  = irm.declare( decl.name, decl.sig.ret, std::span< const ir::AbiParam > { decl.sig.params }, decl.sig.cc );
            auto&       fn   = *irm.get( ref );

            {
                ir::IRBuilder b { fn };
                if constexpr ( std::is_invocable_v< Body, ir::IRBuilder&, const Args& > )
                {
                    std::vector< Type > tys( decl.sig.params.size( ) );
                    std::ranges::transform( decl.sig.params, tys.begin( ), &ir::AbiParam::ty );
                    const auto entry = b.add_block( std::span< const Type > { tys } );
                    b.switch_to_block( entry );
                    Args args;
                    for ( uint16_t i { 0 }; i < decl.sig.params.size( ); ++i ) args.push_back( b.param( i ) );
                    body( b, args );
                }
                else
                    body( b );
                b.finalise( );
            }

            const auto errs = verify( fn );
            for ( const auto& e : errs ) UNSCOPED_INFO( e );
            REQUIRE( errs.empty( ) );

            unoptimised.push_back( &clone( originals, fn ) );

            codegen::Context ctx { fn };
            const auto       r = mod.define_function( id, ctx );
            REQUIRE( r.has_value( ) );
            last_code = ctx.compiled( ) ? *ctx.compiled( ) : codegen::CompiledCode { };
        }

        template < typename Body >
        module::FuncId define( const std::string_view name, const ir::RetTypes ret, const std::vector< ir::AbiParam >& params, Body&& body,
                               const module::Linkage linkage = module::Linkage::Export )
        {
            const auto id = declare( name, ret, params, linkage );
            build( id, std::forward< Body >( body ) );
            return id;
        }

        void finalise( )
        {
            const auto r = mod.finalise_definitions( );
            REQUIRE( r.has_value( ) );
        }

        template < typename F >
        [[nodiscard]] F* get( const module::FuncId id ) const
        { return mod.get_finalised_function< F >( id ); }

        codegen::CompiledCode last_code { };
    };

    template < typename F >
    struct Compiled;

    template < typename R, typename... A >
    struct Compiled< R( A... ) >
    {
        std::unique_ptr< Jit > jit;

        R ( *fn )( A... ) { };

        codegen::CompiledCode code { };

        R operator( ) ( A... a ) const
        { return fn( a... ); }
    };

    template < typename F, typename Body >
    [[nodiscard]] Compiled< F > compile( const ir::RetTypes ret, const std::vector< ir::AbiParam >& params, Body&& body )
    {
        Compiled< F > c;
        c.jit         = std::make_unique< Jit >( );
        const auto id = c.jit->define( "f", ret, params, std::forward< Body >( body ) );
        c.jit->finalise( );
        c.fn   = c.jit->template get< F >( id );
        c.code = c.jit->last_code;
        return c;
    }

    struct InterpError : std::runtime_error
    {
        using std::runtime_error::runtime_error;
    };

    struct FloatTrap : InterpError
    {
        ir::TrapCode code;

        FloatTrap( const ir::TrapCode c ) : InterpError { "float conversion trap" }, code { c } { }
    };

    template < typename F >
    [[nodiscard]] F as_float( const uint64_t bits ) noexcept
    {
        if constexpr ( sizeof( F ) == 4 ) return std::bit_cast< F >( static_cast< uint32_t >( bits ) );
        else
            return std::bit_cast< F >( bits );
    }

    template < typename F >
    [[nodiscard]] uint64_t float_bits( const F v ) noexcept
    {
        if constexpr ( sizeof( F ) == 4 ) return std::bit_cast< uint32_t >( v );
        else
            return std::bit_cast< uint64_t >( v );
    }

    template < typename F >
    [[nodiscard]] F float_min_max( const F a, const F b, const bool is_min ) noexcept
    {
        if ( std::isnan( a ) ) return a + b;
        if ( std::isnan( b ) ) return b + a;
        if ( a == b ) return std::signbit( a ) == is_min ? a : b;
        return ( a < b ) == is_min ? a : b;
    }

    template < typename F >
    [[nodiscard]] bool float_compare( const ir::FloatCC cc, const F a, const F b ) noexcept
    {
        const bool u = std::isnan( a ) || std::isnan( b );
        switch ( cc )
        {
            case ir::FloatCC::ord: return !u;
            case ir::FloatCC::uno: return u;
            case ir::FloatCC::eq: return !u && a == b;
            case ir::FloatCC::ne: return u || a != b;
            case ir::FloatCC::one: return !u && a != b;
            case ir::FloatCC::ueq: return u || a == b;
            case ir::FloatCC::lt: return !u && a < b;
            case ir::FloatCC::le: return !u && a <= b;
            case ir::FloatCC::gt: return !u && a > b;
            case ir::FloatCC::ge: return !u && a >= b;
            case ir::FloatCC::ult: return u || a < b;
            case ir::FloatCC::ule: return u || a <= b;
            case ir::FloatCC::ugt: return u || a > b;
            case ir::FloatCC::uge: return u || a >= b;
        }
        return false;
    }

    template < typename F >
    [[nodiscard]] uint64_t float_to_int( const F x, const Type to, const bool is_signed, const bool sat )
    {
        const auto   w       = ir::bit_width( to );
        const double lo      = is_signed ? -std::ldexp( 1.0, w - 1 ) : 0.0;
        const double hi_excl = std::ldexp( 1.0, is_signed ? w - 1 : w );
        if ( std::isnan( x ) )
        {
            if ( sat ) return 0;
            throw FloatTrap { ir::TrapCode::bad_conversion_to_integer };
        }
        const double t = std::trunc( static_cast< double >( x ) );
        if ( t < lo )
        {
            if ( !sat ) throw FloatTrap { ir::TrapCode::integer_overflow };
            return is_signed ? mask( to, uint64_t { 1 } << ( w - 1 ) ) : 0;
        }
        if ( t >= hi_excl )
        {
            if ( !sat ) throw FloatTrap { ir::TrapCode::integer_overflow };
            return is_signed ? mask( to, ( uint64_t { 1 } << ( w - 1 ) ) - 1 ) : mask( to, ~uint64_t { 0 } );
        }
        if ( is_signed ) return mask( to, static_cast< uint64_t >( static_cast< int64_t >( t ) ) );
        return mask( to, static_cast< uint64_t >( t ) );
    }

    template < typename F >
    [[nodiscard]] uint64_t int_to_float( const uint64_t v, const Type from, const bool is_signed ) noexcept
    {
        if ( is_signed ) return float_bits( static_cast< F >( static_cast< int64_t >( sext( from, v ) ) ) );
        return float_bits( static_cast< F >( mask( from, v ) ) );
    }

    struct Interp
    {
        std::function< uint64_t( uint32_t, std::span< const uint64_t > ) > call { };
        std::function< uint64_t( uint32_t ) >                              func_addr { };
        std::function< uint64_t( uint32_t ) >                              symbol_value { };
        uint64_t                                                           step_limit { 10'000'000 };

        [[nodiscard]] uint64_t run( const ir::IRFunction& fn, const std::span< const uint64_t > args ) const
        {
            std::vector< uint64_t > vals( fn.values.size( ), 0 );
            const auto              ty = [ & ]( const ValueRef v )
            {
                return fn.values[ v.id ].type;
            };
            const auto get = [ & ]( const ValueRef v )
            {
                return vals[ v.id ];
            };
            const auto op = [ & ]( const ir::IRInst& i, const uint16_t k )
            {
                return fn.operands[ i.ops_offset + k ];
            };

            const auto& entry = fn.blocks[ 0 ];
            if ( args.size( ) != entry.params_count ) throw InterpError { "argument count" };
            for ( uint16_t i { 0 }; i < entry.params_count; ++i )
            {
                const auto p = fn.block_params[ entry.params_offset + i ];
                vals[ p.id ] = mask( ty( p ), args[ i ] );
            }

            std::vector< uint64_t > slot_at( fn.stack_slots.size( ), 0 );
            uint64_t                frame_size { 0 };
            for ( auto s { 0uz }; s < fn.stack_slots.size( ); ++s )
            {
                const uint64_t align  = uint64_t { 1 } << fn.stack_slots[ s ].align_shift;
                frame_size            = ( frame_size + align - 1 ) & ~( align - 1 );
                slot_at[ s ]          = frame_size;
                frame_size           += fn.stack_slots[ s ].size;
            }
            std::vector< std::byte > frame( frame_size + 16 );
            const auto               frame_base = ( reinterpret_cast< uint64_t >( frame.data( ) ) + 15 ) & ~uint64_t { 15 };

            uint32_t block { 0 };
            uint64_t steps { 0 };
            for ( ;; )
            {
                const auto& b = fn.blocks[ block ];
                for ( uint32_t ii { 0 }; ii < b.insts_count; ++ii )
                {
                    if ( ++steps > step_limit ) throw InterpError { "step limit" };

                    const auto& i   = fn.insts[ b.insts_offset + ii ];
                    const auto  rty = fn.values[ i.result.id ].type;
                    auto        set = [ & ]( const uint64_t v )
                    {
                        vals[ i.result.id ] = mask( rty, v );
                    };

                    using enum ir::IROp;
                    switch ( i.op )
                    {
                        case iconst: set( i.imm ); break;
                        case iadd: set( get( op( i, 0 ) ) + get( op( i, 1 ) ) ); break;
                        case isub: set( get( op( i, 0 ) ) - get( op( i, 1 ) ) ); break;
                        case imul: set( get( op( i, 0 ) ) * get( op( i, 1 ) ) ); break;
                        case band: set( get( op( i, 0 ) ) & get( op( i, 1 ) ) ); break;
                        case bor: set( get( op( i, 0 ) ) | get( op( i, 1 ) ) ); break;
                        case bxor: set( get( op( i, 0 ) ) ^ get( op( i, 1 ) ) ); break;
                        case bnot: set( ~get( op( i, 0 ) ) ); break;
                        case ineg: set( uint64_t { 0 } - get( op( i, 0 ) ) ); break;
                        case ishl:
                        case ushr:
                        case sshr:
                        {
                            const auto vt = ty( op( i, 0 ) );
                            const auto n  = get( op( i, 1 ) ) & ( ir::bit_width( vt ) - 1 );
                            const auto v  = get( op( i, 0 ) );
                            if ( i.op == ishl ) set( v << n );
                            else if ( i.op == ushr )
                                set( v >> n );
                            else
                                set( static_cast< uint64_t >( static_cast< int64_t >( sext( vt, v ) ) >> n ) );
                            break;
                        }
                        case rotl:
                        case rotr:
                        {
                            const auto vt = ty( op( i, 0 ) );
                            const auto w  = ir::bit_width( vt );
                            const auto n  = get( op( i, 1 ) ) & ( w - 1 );
                            const auto v  = mask( vt, get( op( i, 0 ) ) );
                            if ( n == 0 ) set( v );
                            else if ( i.op == rotl )
                                set( ( v << n ) | ( v >> ( w - n ) ) );
                            else
                                set( ( v >> n ) | ( v << ( w - n ) ) );
                            break;
                        }
                        case bswap:
                        {
                            const auto vt = ty( op( i, 0 ) );
                            const auto v  = get( op( i, 0 ) );
                            uint64_t   r { };
                            for ( uint32_t k { }; k < ir::bit_width( vt ) / 8u; ++k ) r = ( r << 8 ) | ( ( v >> ( 8 * k ) ) & 0xFF );
                            set( r );
                            break;
                        }
                        case clz:
                        case ctz:
                        case popcnt:
                        {
                            const auto vt = ty( op( i, 0 ) );
                            const auto w  = static_cast< int >( ir::bit_width( vt ) );
                            const auto v  = mask( vt, get( op( i, 0 ) ) );
                            uint64_t   n { };
                            if ( i.op == popcnt ) n = static_cast< uint64_t >( std::popcount( v ) );
                            else if ( i.op == clz )
                                for ( int k { w - 1 }; k >= 0 && !( ( v >> k ) & 1 ); --k ) ++n;
                            else
                                for ( int k { }; k < w && !( ( v >> k ) & 1 ); ++k ) ++n;
                            set( n );
                            break;
                        }
                        case umulhi:
                        case smulhi:
                        {
                            const auto vt = ty( op( i, 0 ) );
                            const auto w  = ir::bit_width( vt );
                            const auto a  = get( op( i, 0 ) );
                            const auto c  = get( op( i, 1 ) );
                            if ( i.op == umulhi )
                                set(
                                    static_cast< uint64_t >( ( static_cast< unsigned __int128 >( mask( vt, a ) ) * mask( vt, c ) ) >> w ) );
                            else
                                set( static_cast< uint64_t >( ( static_cast< __int128 >( static_cast< int64_t >( sext( vt, a ) ) )
                                                                * static_cast< int64_t >( sext( vt, c ) ) )
                                                              >> w ) );
                            break;
                        }
                        case trap: throw InterpError { "trap" };
                        case trapz:
                            if ( get( op( i, 0 ) ) == 0 ) throw InterpError { "trap" };
                            break;
                        case trapnz:
                            if ( get( op( i, 0 ) ) != 0 ) throw InterpError { "trap" };
                            break;
                        case idiv:
                        case srem:
                        {
                            const auto t   = ty( op( i, 0 ) );
                            const auto a   = static_cast< int64_t >( sext( t, get( op( i, 0 ) ) ) );
                            const auto d   = static_cast< int64_t >( sext( t, get( op( i, 1 ) ) ) );
                            const auto min = static_cast< int64_t >( sext( t, uint64_t { 1 } << ( ir::bit_width( t ) - 1 ) ) );
                            if ( d == 0 ) throw InterpError { "division trap" };
                            if ( d == -1 )
                            {
                                if ( i.op == srem ) set( 0 );
                                else if ( a == min )
                                    throw InterpError { "division trap" };
                                else
                                    set( static_cast< uint64_t >( -a ) );
                                break;
                            }
                            set( static_cast< uint64_t >( i.op == idiv ? a / d : a % d ) );
                            break;
                        }
                        case udiv:
                        case urem:
                        {
                            const auto t = ty( op( i, 0 ) );
                            const auto a = mask( t, get( op( i, 0 ) ) );
                            const auto d = mask( t, get( op( i, 1 ) ) );
                            if ( d == 0 ) throw InterpError { "division trap" };
                            set( i.op == udiv ? a / d : a % d );
                            break;
                        }
                        case icmp:
                        {
                            const auto a  = get( op( i, 0 ) );
                            const auto c  = get( op( i, 1 ) );
                            const auto sa = static_cast< int64_t >( sext( ty( op( i, 0 ) ), a ) );
                            const auto sc = static_cast< int64_t >( sext( ty( op( i, 1 ) ), c ) );
                            bool       r { };
                            switch ( i.cc )
                            {
                                case ir::ICmpCC::eq: r = a == c; break;
                                case ir::ICmpCC::ne: r = a != c; break;
                                case ir::ICmpCC::slt: r = sa < sc; break;
                                case ir::ICmpCC::sle: r = sa <= sc; break;
                                case ir::ICmpCC::sgt: r = sa > sc; break;
                                case ir::ICmpCC::sge: r = sa >= sc; break;
                                case ir::ICmpCC::ult: r = a < c; break;
                                case ir::ICmpCC::ule: r = a <= c; break;
                                case ir::ICmpCC::ugt: r = a > c; break;
                                case ir::ICmpCC::uge: r = a >= c; break;
                            }
                            set( r ? 1 : 0 );
                            break;
                        }
                        case select: set( get( op( i, 0 ) ) != 0 ? get( op( i, 1 ) ) : get( op( i, 2 ) ) ); break;
                        case f32const:
                        case f64const: set( i.imm ); break;
                        case bitcast: set( get( op( i, 0 ) ) ); break;
                        case fadd:
                        case fsub:
                        case fmul:
                        case fdiv:
                        case fmin:
                        case fmax:
                        case fneg:
                        case fabs:
                        case sqrt:
                        case ceil:
                        case floor:
                        case trunc:
                        case nearest:
                        case fcopysign:
                        case fcmp:
                        case fcvt_to_sint:
                        case fcvt_to_uint:
                        case fcvt_to_sint_sat:
                        case fcvt_to_uint_sat:
                        case fdemote:
                        case fpromote:
                        {
                            const auto run_float = [ & ]< typename F >( F )
                            {
                                const auto a    = as_float< F >( get( op( i, 0 ) ) );
                                const auto c    = i.ops_count > 1 ? as_float< F >( get( op( i, 1 ) ) ) : F { };
                                const auto sign = uint64_t { 1 } << ( sizeof( F ) * 8 - 1 );
                                switch ( i.op )
                                {
                                    case fadd: return float_bits< F >( a + c );
                                    case fsub: return float_bits< F >( a - c );
                                    case fmul: return float_bits< F >( a * c );
                                    case fdiv: return float_bits< F >( a / c );
                                    case fmin: return float_bits< F >( float_min_max( a, c, true ) );
                                    case fmax: return float_bits< F >( float_min_max( a, c, false ) );
                                    case fneg: return get( op( i, 0 ) ) ^ sign;
                                    case fabs: return get( op( i, 0 ) ) & ( sign - 1 );
                                    case sqrt: return float_bits< F >( std::sqrt( a ) );
                                    case ceil: return float_bits< F >( std::ceil( a ) );
                                    case floor: return float_bits< F >( std::floor( a ) );
                                    case trunc: return float_bits< F >( std::trunc( a ) );
                                    case nearest: return float_bits< F >( std::nearbyint( a ) );
                                    case fcopysign: return ( get( op( i, 0 ) ) & ( sign - 1 ) ) | ( get( op( i, 1 ) ) & sign );
                                    case fcmp: return uint64_t { float_compare( ir::float_cc( i ), a, c ) };
                                    case fcvt_to_sint: return float_to_int( a, rty, true, false );
                                    case fcvt_to_uint: return float_to_int( a, rty, false, false );
                                    case fcvt_to_sint_sat: return float_to_int( a, rty, true, true );
                                    case fcvt_to_uint_sat: return float_to_int( a, rty, false, true );
                                    case fdemote: return float_bits( static_cast< float >( a ) );
                                    case fpromote: return float_bits( static_cast< double >( a ) );
                                    default: throw InterpError { "float op" };
                                }
                            };
                            if ( ty( op( i, 0 ) ) == Type::f32 ) set( run_float( float { } ) );
                            else
                                set( run_float( double { } ) );
                            break;
                        }
                        case fcvt_from_sint:
                        case fcvt_from_uint:
                        {
                            const auto v = get( op( i, 0 ) );
                            const bool s = i.op == fcvt_from_sint;
                            set( rty == Type::f32 ? int_to_float< float >( v, ty( op( i, 0 ) ), s )
                                                  : int_to_float< double >( v, ty( op( i, 0 ) ), s ) );
                            break;
                        }
                        case uextend: set( get( op( i, 0 ) ) ); break;
                        case sextend: set( sext( ty( op( i, 0 ) ), get( op( i, 0 ) ) ) ); break;
                        case ireduce: set( get( op( i, 0 ) ) ); break;
                        case load:
                        {
                            uint64_t   v { 0 };
                            const auto addr = get( op( i, 0 ) ) + static_cast< uint64_t >( static_cast< int64_t >( ir::mem_offset( i ) ) );
                            std::memcpy( &v, reinterpret_cast< const void* >( addr ), ir::bit_width( rty ) / 8 );
                            set( v );
                            break;
                        }
                        case store:
                        {
                            const auto v    = get( op( i, 0 ) );
                            const auto addr = get( op( i, 1 ) ) + static_cast< uint64_t >( static_cast< int64_t >( ir::mem_offset( i ) ) );
                            std::memcpy( reinterpret_cast< void* >( addr ), &v, ir::bit_width( ty( op( i, 0 ) ) ) / 8 );
                            break;
                        }
                        case call:
                        {
                            if ( !this->call ) throw InterpError { "no call handler" };
                            std::vector< uint64_t > a;
                            for ( uint16_t k { 0 }; k < i.ops_count; ++k ) a.push_back( get( op( i, k ) ) );
                            set( this->call( static_cast< uint32_t >( i.imm ), a ) );
                            break;
                        }
                        case call_indirect:
                        {
                            using Fn4 = uint64_t ( * )( uint64_t, uint64_t, uint64_t, uint64_t );
                            uint64_t a[ 4 ] { };
                            if ( i.ops_count > 5 ) throw InterpError { "too many indirect args" };
                            for ( uint16_t k { 1 }; k < i.ops_count; ++k ) a[ k - 1 ] = get( op( i, k ) );
                            const auto target = reinterpret_cast< Fn4 >( get( op( i, 0 ) ) );
                            set( target( a[ 0 ], a[ 1 ], a[ 2 ], a[ 3 ] ) );
                            break;
                        }
                        case func_addr:
                            if ( !this->func_addr ) throw InterpError { "no func_addr handler" };
                            set( this->func_addr( static_cast< uint32_t >( i.imm ) ) );
                            break;
                        case symbol_value:
                            if ( !this->symbol_value ) throw InterpError { "no symbol_value handler" };
                            set( this->symbol_value( static_cast< uint32_t >( i.imm ) )
                                 + static_cast< uint64_t >( fn.global_values[ i.imm ].offset ) );
                            break;
                        case stack_addr:
                            set( frame_base + slot_at[ ir::slot_of( i ).id ]
                                 + static_cast< uint64_t >( static_cast< int64_t >( ir::slot_offset( i ) ) ) );
                            break;
                        case ret: return i.ops_count ? get( op( i, 0 ) ) : 0;
                        case br_table:
                        {
                            const uint64_t last = b.succs_count - 1;
                            block               = fn.succs[ b.succs_offset + std::min( get( op( i, 0 ) ), last ) ].id;
                            goto next_block;
                        }
                        case br:
                        case brif:
                        {
                            uint32_t target { fn.succs[ b.succs_offset ].id };
                            auto [ then_args, else_args ] = ir::branch_args( fn, b, i );
                            auto chosen                   = then_args;
                            if ( i.op == brif && get( op( i, 0 ) ) == 0 )
                            {
                                target = fn.succs[ b.succs_offset + 1 ].id;
                                chosen = else_args;
                            }
                            const auto&             tb = fn.blocks[ target ];
                            std::vector< uint64_t > incoming;
                            for ( const auto a : chosen ) incoming.push_back( get( a ) );
                            for ( uint16_t k { 0 }; k < tb.params_count; ++k )
                            {
                                const auto p = fn.block_params[ tb.params_offset + k ];
                                vals[ p.id ] = mask( ty( p ), incoming[ k ] );
                            }
                            block = target;
                            goto next_block;
                        }
                    }
                }
                throw InterpError { "fell off a block" };
            next_block:;
            }
        }
    };
} // namespace xt
