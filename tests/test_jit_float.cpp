#include "support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <random>
#include <vector>

using namespace xt;

namespace
{
    using Fn2 = int64_t( int64_t, int64_t );
    using Fn1 = int64_t( int64_t );

    constexpr Type float_types[] = { Type::f32, Type::f64 };
    constexpr Type int_types[]   = { Type::i8, Type::i16, Type::i32, Type::i64 };

    const std::vector< double >& edge_doubles( )
    {
        constexpr auto  inf = std::numeric_limits< double >::infinity( );
        static const std::vector< double > values {
            0.0,  -0.0,  1.0,  -1.0, 0.5, -0.5, 1.5, -2.5, 3.0, 127.9, -128.9, 255.5, 32767.5, -32768.75, 65535.0, 65536.0,
            2147483647.0, 2147483647.5, 2147483648.0, -2147483648.0, -2147483648.5, -2147483649.0, 4294967295.5, 4294967296.0,
            9223372036854775807.0, -9223372036854775808.0, 18446744073709551615.0, 1.8446744073709552e19, -1.0e-300, 1.0e300,
            inf, -inf, std::numeric_limits< double >::quiet_NaN( ), -std::numeric_limits< double >::quiet_NaN( ),
            std::numeric_limits< double >::denorm_min( ), std::numeric_limits< double >::max( ), std::numeric_limits< double >::lowest( ),
            std::numeric_limits< double >::min( ), 0.1, 1.0 / 3.0,
        };
        return values;
    }

    std::vector< uint64_t > float_bits_of( const Type ty )
    {
        std::vector< uint64_t > out;
        for ( const auto d : edge_doubles( ) )
            out.push_back( ty == Type::f64 ? std::bit_cast< uint64_t >( d ) : std::bit_cast< uint32_t >( static_cast< float >( d ) ) );
        std::mt19937_64 rng { 0xF10A7 };
        for ( int i { 0 }; i < 24; ++i ) out.push_back( ty == Type::f64 ? rng( ) : rng( ) & 0xFFFF'FFFFull );
        out.push_back( ty == Type::f64 ? 0x7FF4000000000001ull : 0x7FA00001ull );
        return out;
    }

    ValueRef to_float( ir::IRBuilder& b, const Type ty, const ValueRef v )
    { return ty == Type::f64 ? b.bitcast( Type::f64, v ) : b.bitcast( Type::f32, b.ireduce( Type::i32, v ) ); }

    ValueRef from_float( ir::IRBuilder& b, const ValueRef v )
    {
        if ( b.value_type( v ) == Type::f64 ) return b.bitcast( Type::i64, v );
        return b.uextend( Type::i64, b.bitcast( Type::i32, v ) );
    }

    ValueRef widen( ir::IRBuilder& b, const ValueRef v )
    { return b.value_type( v ) == Type::i64 ? v : b.uextend( Type::i64, v ); }

    bool is_nan_bits( const Type ty, const uint64_t x )
    {
        if ( ty == Type::f64 ) return std::isnan( std::bit_cast< double >( x ) );
        return std::isnan( std::bit_cast< float >( static_cast< uint32_t >( x ) ) );
    }

    bool same_float( const Type ty, const uint64_t got, const uint64_t want )
    { return got == want || ( is_nan_bits( ty, got ) && is_nan_bits( ty, want ) ); }

    template < typename F >
    std::optional< uint64_t > oracle( const Compiled< F >& c, const std::vector< uint64_t >& args )
    {
        try
        {
            return Interp { }.run( *c.jit->irm.get( ir::FunctionRef { 0 } ), args );
        }
        catch ( const FloatTrap& )
        {
            return std::nullopt;
        }
    }

    using Bin = ValueRef ( ir::IRBuilder::* )( ValueRef, ValueRef );
    using Un  = ValueRef ( ir::IRBuilder::* )( ValueRef );
} // namespace

TEST_CASE( "float binary ops match the interpreter", "[float][jit]" )
{
    const std::pair< const char*, Bin > ops[] = {
        { "fadd", &ir::IRBuilder::fadd }, { "fsub", &ir::IRBuilder::fsub }, { "fmul", &ir::IRBuilder::fmul },
        { "fdiv", &ir::IRBuilder::fdiv }, { "fmin", &ir::IRBuilder::fmin }, { "fmax", &ir::IRBuilder::fmax },
    };

    for ( const auto ty : float_types )
        for ( const auto& [ name, op ] : ops )
        {
            const auto c = compile< Fn2 >( Type::i64, { Type::i64, Type::i64 },
                                           [ & ]( ir::IRBuilder& b, const Args& a )
                                           { b.ret( from_float( b, ( b.*op )( to_float( b, ty, a[ 0 ] ), to_float( b, ty, a[ 1 ] ) ) ) ); } );
            const auto vals = float_bits_of( ty );
            for ( const auto x : vals )
                for ( const auto y : vals )
                {
                    const auto got  = static_cast< uint64_t >( c( static_cast< int64_t >( x ), static_cast< int64_t >( y ) ) );
                    const auto want = *oracle( c, { x, y } );
                    INFO( std::format( "{}.{} 0x{:X} 0x{:X} got 0x{:X} want 0x{:X}", name, ty, x, y, got, want ) );
                    CHECK( same_float( ty, got, want ) );
                }
        }
}

TEST_CASE( "fmin and fmax order signed zeros and propagate NaN", "[float][jit]" )
{
    const auto c = compile< Fn2 >( Type::i64, { Type::i64, Type::i64 },
                                   [ & ]( ir::IRBuilder& b, const Args& a )
                                   { b.ret( from_float( b, b.fmin( to_float( b, Type::f64, a[ 0 ] ), to_float( b, Type::f64, a[ 1 ] ) ) ) ); } );
    const auto bits = []( const double d ) { return std::bit_cast< int64_t >( d ); };
    CHECK( c( bits( 0.0 ), bits( -0.0 ) ) == bits( -0.0 ) );
    CHECK( c( bits( -0.0 ), bits( 0.0 ) ) == bits( -0.0 ) );
    CHECK( std::isnan( std::bit_cast< double >( c( bits( 1.0 ), bits( NAN ) ) ) ) );
    CHECK( std::isnan( std::bit_cast< double >( c( bits( NAN ), bits( 1.0 ) ) ) ) );
    CHECK( c( bits( 2.0 ), bits( -3.0 ) ) == bits( -3.0 ) );
}

TEST_CASE( "float unary ops and width changes match the interpreter", "[float][jit]" )
{
    const std::pair< const char*, Un > ops[] = {
        { "fneg", &ir::IRBuilder::fneg }, { "fabs", &ir::IRBuilder::fabs }, { "sqrt", &ir::IRBuilder::sqrt },
        { "fpromote", &ir::IRBuilder::fpromote }, { "fdemote", &ir::IRBuilder::fdemote },
    };

    for ( const auto& [ name, op ] : ops )
        for ( const auto ty : float_types )
        {
            const std::string_view n { name };
            if ( ( n == "fpromote" && ty != Type::f32 ) || ( n == "fdemote" && ty != Type::f64 ) ) continue;
            const auto rty = n == "fpromote" ? Type::f64 : n == "fdemote" ? Type::f32 : ty;
            const auto c   = compile< Fn1 >( Type::i64, { Type::i64 },
                                             [ & ]( ir::IRBuilder& b, const Args& a )
                                             { b.ret( from_float( b, ( b.*op )( to_float( b, ty, a[ 0 ] ) ) ) ); } );
            for ( const auto x : float_bits_of( ty ) )
            {
                const auto got  = static_cast< uint64_t >( c( static_cast< int64_t >( x ) ) );
                const auto want = *oracle( c, { x } );
                INFO( std::format( "{}.{} 0x{:X} got 0x{:X} want 0x{:X}", name, ty, x, got, want ) );
                CHECK( same_float( rty, got, want ) );
            }
        }
}

TEST_CASE( "fneg and fabs only touch the sign bit of NaN", "[float][jit]" )
{
    const auto c = compile< Fn1 >( Type::i64, { Type::i64 },
                                   [ & ]( ir::IRBuilder& b, const Args& a )
                                   { b.ret( from_float( b, b.fneg( b.fabs( to_float( b, Type::f64, a[ 0 ] ) ) ) ) ); } );
    CHECK( static_cast< uint64_t >( c( static_cast< int64_t >( 0x7FF4000000000001ull ) ) ) == 0xFFF4000000000001ull );
}

TEST_CASE( "fcmp matches the interpreter for every condition", "[float][jit]" )
{
    for ( const auto ty : float_types )
        for ( uint8_t k { 0 }; k <= static_cast< uint8_t >( ir::FloatCC::uge ); ++k )
        {
            const auto cc = static_cast< ir::FloatCC >( k );
            const auto c  = compile< Fn2 >( Type::i64, { Type::i64, Type::i64 },
                                            [ & ]( ir::IRBuilder& b, const Args& a )
                                            { b.ret( widen( b, b.fcmp( cc, to_float( b, ty, a[ 0 ] ), to_float( b, ty, a[ 1 ] ) ) ) ); } );
            const auto vals = float_bits_of( ty );
            for ( const auto x : vals )
                for ( const auto y : vals )
                {
                    INFO( std::format( "fcmp {} {} 0x{:X} 0x{:X}", cc, ty, x, y ) );
                    CHECK( static_cast< uint64_t >( c( static_cast< int64_t >( x ), static_cast< int64_t >( y ) ) ) == *oracle( c, { x, y } ) );
                }
        }
}

TEST_CASE( "select picks between float values", "[float][jit]" )
{
    for ( const auto ty : float_types )
    {
        const auto c = compile< int64_t( int64_t, int64_t, int64_t ) >(
            Type::i64, { Type::i64, Type::i64, Type::i64 },
            [ & ]( ir::IRBuilder& b, const Args& a )
            { b.ret( from_float( b, b.select( a[ 0 ], to_float( b, ty, a[ 1 ] ), to_float( b, ty, a[ 2 ] ) ) ) ); } );
        const auto mask_ty = ty == Type::f64 ? ~0ull : 0xFFFF'FFFFull;
        CHECK( static_cast< uint64_t >( c( 1, 0x1234, 0x5678 ) ) == ( 0x1234 & mask_ty ) );
        CHECK( static_cast< uint64_t >( c( 0, 0x1234, 0x5678 ) ) == ( 0x5678 & mask_ty ) );
    }
}

TEST_CASE( "int to float conversions match the interpreter", "[float][jit]" )
{
    for ( const bool is_signed : { true, false } )
        for ( const auto ity : int_types )
            for ( const auto fty : float_types )
            {
                const auto c = compile< Fn1 >( Type::i64, { Type::i64 },
                                               [ & ]( ir::IRBuilder& b, const Args& a )
                                               {
                                                   const auto v = ity == Type::i64 ? a[ 0 ] : b.ireduce( ity, a[ 0 ] );
                                                   b.ret( from_float( b, is_signed ? b.fcvt_from_sint( fty, v ) : b.fcvt_from_uint( fty, v ) ) );
                                               } );
                std::vector< uint64_t > inputs;
                for ( const auto v : edge_values( ) ) inputs.push_back( static_cast< uint64_t >( v ) );
                for ( const auto v : { 0x8000000000000000ull, 0xFFFFFFFFFFFFFFFFull, 0x8000000000000001ull, 0xFFFFFFFFFFFFF801ull,
                                       0x20000000000001ull, 0x8000000000000401ull, 0x7FFFFFFFFFFFFDFFull } )
                    inputs.push_back( v );
                std::mt19937_64 rng { 7 };
                for ( int i { 0 }; i < 64; ++i ) inputs.push_back( rng( ) );

                for ( const auto x : inputs )
                {
                    const auto got  = static_cast< uint64_t >( c( static_cast< int64_t >( x ) ) );
                    const auto want = *oracle( c, { x } );
                    INFO( std::format( "fcvt_from_{}int {} to {} 0x{:X} got 0x{:X} want 0x{:X}", is_signed ? "s" : "u", ity, fty, x, got, want ) );
                    CHECK( got == want );
                }
            }
}

TEST_CASE( "float to int conversions match the interpreter", "[float][jit]" )
{
    using enum ir::IROp;
    for ( const auto op : { fcvt_to_sint, fcvt_to_uint, fcvt_to_sint_sat, fcvt_to_uint_sat } )
        for ( const auto fty : float_types )
            for ( const auto ity : int_types )
            {
                const auto c = compile< Fn1 >( Type::i64, { Type::i64 },
                                               [ & ]( ir::IRBuilder& b, const Args& a )
                                               {
                                                   const auto f = to_float( b, fty, a[ 0 ] );
                                                   ValueRef   r;
                                                   switch ( op )
                                                   {
                                                       case fcvt_to_sint: r = b.fcvt_to_sint( ity, f ); break;
                                                       case fcvt_to_uint: r = b.fcvt_to_uint( ity, f ); break;
                                                       case fcvt_to_sint_sat: r = b.fcvt_to_sint_sat( ity, f ); break;
                                                       default: r = b.fcvt_to_uint_sat( ity, f ); break;
                                                   }
                                                   b.ret( widen( b, r ) );
                                               } );

                const bool sat = op == fcvt_to_sint_sat || op == fcvt_to_uint_sat;
                if ( !sat )
                {
                    const auto has = [ & ]( const ir::TrapCode code )
                    { return std::ranges::any_of( c.code.traps, [ & ]( const auto& t ) { return t.code == code; } ); };
                    CHECK( has( ir::TrapCode::bad_conversion_to_integer ) );
                    CHECK( has( ir::TrapCode::integer_overflow ) );
                }

                std::size_t ran { 0 };
                for ( const auto x : float_bits_of( fty ) )
                {
                    const auto want = oracle( c, { x } );
                    if ( !want )
                    {
                        CHECK_FALSE( sat );
                        continue;
                    }
                    ++ran;
                    const auto got = static_cast< uint64_t >( c( static_cast< int64_t >( x ) ) );
                    INFO( std::format( "{}.{} from {} 0x{:X} got 0x{:X} want 0x{:X}", op, ity, fty, x, got, *want ) );
                    CHECK( got == *want );
                }
                CHECK( ran > 4 );
            }
}

TEST_CASE( "float to int conversion traps are reported by the interpreter", "[float][interp]" )
{
    const auto c = compile< Fn1 >( Type::i64, { Type::i64 },
                                   [ & ]( ir::IRBuilder& b, const Args& a )
                                   { b.ret( widen( b, b.fcvt_to_sint( Type::i32, to_float( b, Type::f64, a[ 0 ] ) ) ) ); } );
    const auto code_for = [ & ]( const double d ) -> std::optional< ir::TrapCode >
    {
        try
        {
            ( void ) Interp { }.run( *c.jit->irm.get( ir::FunctionRef { 0 } ), std::vector { std::bit_cast< uint64_t >( d ) } );
            return std::nullopt;
        }
        catch ( const FloatTrap& t )
        {
            return t.code;
        }
    };
    CHECK( code_for( NAN ) == ir::TrapCode::bad_conversion_to_integer );
    CHECK( code_for( 2147483648.0 ) == ir::TrapCode::integer_overflow );
    CHECK( code_for( -2147483649.0 ) == ir::TrapCode::integer_overflow );
    CHECK_FALSE( code_for( -2147483648.9 ).has_value( ) );
}
