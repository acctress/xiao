#include "support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#if defined( __clang__ ) || defined( __GNUC__ )

using namespace xt;
using codegen::CallConv;

#define XT_SYSV __attribute__( ( sysv_abi ) )
#define XT_MS   __attribute__( ( ms_abi ) )

namespace
{
    XT_SYSV double sv_mix( const int64_t a, const double b, const float c, const int64_t d, const double e )
    { return static_cast< double >( a ) + 2 * b + 4 * static_cast< double >( c ) + 8 * static_cast< double >( d ) + 16 * e; }

    XT_MS double ms_mix( const int64_t a, const double b, const float c, const int64_t d, const double e )
    { return static_cast< double >( a ) + 2 * b + 4 * static_cast< double >( c ) + 8 * static_cast< double >( d ) + 16 * e; }

#define XT_MANY_PARAMS                                                                                                                     \
    const double a0, const int64_t a1, const float a2, const double a3, const int64_t a4, const float a5, const double a6, const double a7, \
        const double a8, const double a9, const double a10, const float a11

#define XT_MANY_BODY                                                                                                                       \
    return a0 + 2.0 * static_cast< double >( a1 ) + 3.0 * a2 + 4.0 * a3 + 5.0 * static_cast< double >( a4 ) + 6.0 * a5 + 7.0 * a6         \
         + 8.0 * a7 + 9.0 * a8 + 10.0 * a9 + 11.0 * a10 + 12.0 * a11;

    XT_SYSV double sv_many( XT_MANY_PARAMS ) { XT_MANY_BODY }

    XT_MS double ms_many( XT_MANY_PARAMS ) { XT_MANY_BODY }

    const std::vector< ir::AbiParam > many_types { Type::f64, Type::i64, Type::f32, Type::f64, Type::i64, Type::f32,
                                               Type::f64, Type::f64, Type::f64, Type::f64, Type::f64, Type::f32 };

    using SvMany = double ( XT_SYSV* )( double, int64_t, float, double, int64_t, float, double, double, double, double, double, float );
    using MsMany = double ( XT_MS* )( double, int64_t, float, double, int64_t, float, double, double, double, double, double, float );

    jit::JITBuilder float_builder( )
    {
        jit::JITBuilder b { isa::lookup_host( ) };
        b.symbol( "sv_mix", reinterpret_cast< const void* >( &sv_mix ) );
        b.symbol( "ms_mix", reinterpret_cast< const void* >( &ms_mix ) );
        b.symbol( "sv_many", reinterpret_cast< const void* >( &sv_many ) );
        b.symbol( "ms_many", reinterpret_cast< const void* >( &ms_many ) );
        return b;
    }

    ValueRef as_f64( ir::IRBuilder& b, const ValueRef v )
    {
        const auto ty = b.value_type( v );
        if ( ty == Type::f64 ) return v;
        if ( ty == Type::f32 ) return b.fpromote( v );
        return b.fcvt_from_sint( Type::f64, v );
    }

    bool moves_high_xmm( const codegen::CompiledCode& code, const uint8_t op, const uint8_t hw )
    {
        const auto& c = code.code;
        for ( std::size_t i { 0 }; i + 4 < c.size( ); ++i )
            if ( c[ i ] == 0xF3 && c[ i + 1 ] == 0x44 && c[ i + 2 ] == 0x0F && c[ i + 3 ] == op && ( ( c[ i + 4 ] >> 3 ) & 7 ) == ( hw & 7 ) )
                return true;
        return false;
    }

    std::size_t count_sse( const codegen::CompiledCode& code, const uint8_t prefix, const uint8_t op )
    {
        std::size_t n { 0 };
        const auto& c = code.code;
        for ( std::size_t i { 0 }; i + 2 < c.size( ); ++i )
        {
            if ( c[ i ] != prefix ) continue;
            auto j = i + 1;
            if ( ( c[ j ] & 0xF0 ) == 0x40 ) ++j;
            if ( j + 1 < c.size( ) && c[ j ] == 0x0F && c[ j + 1 ] == op ) ++n;
        }
        return n;
    }
} // namespace

TEST_CASE( "float abi jit f64 function called from C++", "[float][abi]" )
{
    const auto c = compile< double( double, double ) >( Type::f64, { Type::f64, Type::f64 },
                                                        []( ir::IRBuilder& b, const Args& a ) { b.ret( b.fsub( a[ 0 ], a[ 1 ] ) ); } );
    CHECK( c( 5.5, 2.25 ) == 3.25 );
    CHECK( std::bit_cast< uint64_t >( c( -0.0, 0.0 ) ) == std::bit_cast< uint64_t >( -0.0 ) );
    CHECK( std::isnan( c( std::numeric_limits< double >::quiet_NaN( ), 1.0 ) ) );
    CHECK( c( 1e308, -1e308 ) == std::numeric_limits< double >::infinity( ) );
}

TEST_CASE( "float abi f32 is returned in xmm0", "[float][abi]" )
{
    const auto c = compile< float( float, int64_t, float ) >( Type::f32, { Type::f32, Type::i64, Type::f32 },
                                                              []( ir::IRBuilder& b, const Args& a )
                                                              { b.ret( b.fadd( b.fmul( a[ 0 ], a[ 2 ] ), b.fcvt_from_sint( Type::f32, a[ 1 ] ) ) ); } );
    CHECK( c( 1.5f, 3, 2.0f ) == 6.0f );
    CHECK( c( -0.5f, -1, 0.25f ) == -1.125f );
}

TEST_CASE( "float abi reads every mixed parameter in both conventions", "[float][abi]" )
{
    const double  d[] = { 1.5, 0, 0, -2.25, 0, 0, 1e10, -3.0, 0.125, 7.0, -1e-3, 0 };
    const int64_t i1 = -42, i4 = 1'000'000'007;
    const float   f2 = 3.5f, f5 = -0.75f, f11 = 65536.0f;
    const double  want[] = { d[ 0 ], static_cast< double >( i1 ), f2, d[ 3 ], static_cast< double >( i4 ), f5, d[ 6 ], d[ 7 ], d[ 8 ], d[ 9 ], d[ 10 ], f11 };

    for ( const auto cc : { CallConv::SystemV, CallConv::WindowsFastcall } )
        for ( uint16_t k { 0 }; k < many_types.size( ); ++k )
        {
            Jit        j;
            const auto id = j.declare( "f", Type::f64, many_types, module::Linkage::Export, cc );
            j.build( id, [ & ]( ir::IRBuilder& b, const Args& a ) { b.ret( as_f64( b, a[ k ] ) ); } );
            j.finalise( );
            const auto raw = reinterpret_cast< void* >( j.get< void( ) >( id ) );
            const auto got = cc == CallConv::SystemV
                               ? reinterpret_cast< SvMany >( raw )( d[ 0 ], i1, f2, d[ 3 ], i4, f5, d[ 6 ], d[ 7 ], d[ 8 ], d[ 9 ], d[ 10 ], f11 )
                               : reinterpret_cast< MsMany >( raw )( d[ 0 ], i1, f2, d[ 3 ], i4, f5, d[ 6 ], d[ 7 ], d[ 8 ], d[ 9 ], d[ 10 ], f11 );
            CAPTURE( cc == CallConv::SystemV, k );
            CHECK( got == want[ k ] );
        }
}

TEST_CASE( "float abi passes float stack arguments to host functions in both conventions", "[float][abi]" )
{
    const double expect = sv_many( 1.5, -42, 3.5f, -2.25, 9, -0.75f, 1e10, -3.0, 0.125, 7.0, -1e-3, 65536.0f );
    for ( const auto [ name, cc ] : { std::pair { "sv_many", CallConv::SystemV }, std::pair { "ms_many", CallConv::WindowsFastcall } } )
    {
        Jit        j { float_builder( ) };
        const auto callee = j.import( name, Type::f64, many_types, cc );
        const auto id     = j.define( "f", Type::f64, { Type::f64, Type::i64 },
                                      [ & ]( ir::IRBuilder& b, const Args& a )
                                      {
                                          const auto fr   = j.mod.declare_func_in_func( callee, b );
                                          const Args args = { a[ 0 ],
                                                              a[ 1 ],
                                                              b.f32const( 3.5f ),
                                                              b.f64const( -2.25 ),
                                                              b.iconst( Type::i64, 9 ),
                                                              b.f32const( -0.75f ),
                                                              b.f64const( 1e10 ),
                                                              b.f64const( -3.0 ),
                                                              b.f64const( 0.125 ),
                                                              b.f64const( 7.0 ),
                                                              b.f64const( -1e-3 ),
                                                              b.f32const( 65536.0f ) };
                                          b.ret( b.call( fr, args ) );
                                      } );
        j.finalise( );
        CAPTURE( name );
        CHECK( j.get< double( double, int64_t ) >( id )( 1.5, -42 ) == expect );
    }
}

TEST_CASE( "float abi windows function calls system v and keeps values across the call", "[float][abi]" )
{
    for ( const auto [ name, cc ] : { std::pair { "sv_mix", CallConv::SystemV }, std::pair { "ms_mix", CallConv::WindowsFastcall } } )
    {
        Jit        j { float_builder( ) };
        const auto callee = j.import( name, Type::f64, { Type::i64, Type::f64, Type::f32, Type::i64, Type::f64 }, cc );
        const auto id     = j.declare( "f", Type::f64, { Type::i64, Type::f64 }, module::Linkage::Export, CallConv::WindowsFastcall );
        j.build( id,
                 [ & ]( ir::IRBuilder& b, const Args& a )
                 {
                     const auto fr = j.mod.declare_func_in_func( callee, b );
                     Args       ints, floats;
                     for ( int i { 1 }; i <= 8; ++i ) ints.push_back( b.imul( a[ 0 ], b.iconst( Type::i64, i ) ) );
                     for ( int i { 1 }; i <= 12; ++i ) floats.push_back( b.fmul( a[ 1 ], b.f64const( i ) ) );
                     auto r = b.call( fr, Args { a[ 0 ], a[ 1 ], b.fdemote( a[ 1 ] ), b.iconst( Type::i64, 3 ), b.f64const( 0.5 ) } );
                     for ( const auto v : ints ) r = b.fadd( r, b.fcvt_from_sint( Type::f64, v ) );
                     for ( const auto v : floats ) r = b.fadd( r, v );
                     b.ret( r );
                 } );
        j.finalise( );

        const auto f = reinterpret_cast< double ( XT_MS* )( int64_t, double ) >( reinterpret_cast< void* >( j.get< void( ) >( id ) ) );
        for ( const auto [ x, y ] : { std::pair { int64_t { 3 }, 0.5 }, std::pair { int64_t { -7 }, 2.0 }, std::pair { int64_t { 100 }, -1.25 } } )
        {
            double want = sv_mix( x, y, static_cast< float >( y ), 3, 0.5 );
            for ( int i { 1 }; i <= 8; ++i ) want += static_cast< double >( x * i );
            for ( int i { 1 }; i <= 12; ++i ) want += y * i;
            CAPTURE( name, x, y );
            CHECK( f( x, y ) == want );
        }

        if ( cc == CallConv::SystemV )
        {
            CHECK( count_sse( j.last_code, 0xF3, 0x7F ) == 10 );
            CHECK( count_sse( j.last_code, 0xF3, 0x6F ) == 10 );
        }
    }
}

TEST_CASE( "float abi windows callee saves xmm6 to xmm15 for its caller", "[float][abi]" )
{
    Jit        j;
    const auto inner = j.declare( "inner", Type::f64, { Type::f64 }, module::Linkage::Local, CallConv::WindowsFastcall );
    j.build( inner,
             []( ir::IRBuilder& b, const Args& a )
             {
                 Args vs;
                 for ( int i { 1 }; i <= 16; ++i ) vs.push_back( b.fmul( a[ 0 ], b.f64const( -i ) ) );
                 auto r = vs.back( );
                 for ( int i { 14 }; i >= 0; --i ) r = b.fadd( r, vs[ i ] );
                 b.ret( r );
             } );
    const auto inner_code = j.last_code;

    const auto outer = j.declare( "outer", Type::f64, { Type::f64 }, module::Linkage::Export, CallConv::WindowsFastcall );
    j.build( outer,
             [ & ]( ir::IRBuilder& b, const Args& a )
             {
                 const auto fr = j.mod.declare_func_in_func( inner, b );
                 Args       ws;
                 for ( int i { 1 }; i <= 12; ++i ) ws.push_back( b.fadd( a[ 0 ], b.f64const( i ) ) );
                 auto r = b.call( fr, Args { a[ 0 ] } );
                 for ( const auto w : ws ) r = b.fadd( r, w );
                 b.ret( r );
             } );
    j.finalise( );

    CHECK( count_sse( inner_code, 0xF3, 0x7F ) > 0 );
    for ( const uint8_t hw : { 14, 15 } )
    {
        CHECK( moves_high_xmm( inner_code, 0x7F, hw ) );
        CHECK( moves_high_xmm( inner_code, 0x6F, hw ) );
    }
    CHECK( count_sse( inner_code, 0xF3, 0x7F ) == count_sse( inner_code, 0xF3, 0x6F ) );

    const auto f = reinterpret_cast< double ( XT_MS* )( double ) >( reinterpret_cast< void* >( j.get< void( ) >( outer ) ) );
    for ( const double x : { 1.0, -2.5, 0.125 } )
    {
        double want = 0;
        for ( int i { 1 }; i <= 16; ++i ) want += x * -i;
        for ( int i { 1 }; i <= 12; ++i ) want += x + i;
        CAPTURE( x );
        CHECK( f( x ) == want );
    }
}

namespace
{
    XT_SYSV double sv_eight( const double a, const double b, const double c, const double d, const double e, const double f, const double g,
                             const double h )
    { return a + 2 * b + 4 * c + 8 * d + 16 * e + 32 * f + 64 * g + 128 * h; }
} // namespace

TEST_CASE( "float abi windows to system v call with eight float arguments under register pressure", "[float][abi][pressure]" )
{
    jit::JITBuilder builder { isa::lookup_host( ) };
    builder.symbol( "sv_eight", reinterpret_cast< const void* >( &sv_eight ) );
    Jit        j { std::move( builder ) };
    const auto callee = j.import( "sv_eight", Type::f64, std::vector< ir::AbiParam >( 8, Type::f64 ), CallConv::SystemV );
    const auto id     = j.declare( "f", Type::f64, { Type::f64 }, module::Linkage::Export, CallConv::WindowsFastcall );
    constexpr int live = 40;
    j.build( id,
             [ & ]( ir::IRBuilder& b, const Args& a )
             {
                 const auto fr = j.mod.declare_func_in_func( callee, b );
                 Args       vs;
                 for ( int i { 0 }; i < live; ++i ) vs.push_back( b.fadd( a[ 0 ], b.f64const( i ) ) );
                 Args args;
                 for ( int i { 0 }; i < 8; ++i ) args.push_back( vs[ ( i * 7 ) % live ] );
                 auto r = b.call( fr, args );
                 for ( int i { live - 1 }; i >= 0; --i ) r = b.fadd( r, vs[ i ] );
                 b.ret( r );
             } );
    j.finalise( );
    const auto saves = [ & ]( const uint8_t op, const uint8_t hw ) { return moves_high_xmm( j.last_code, op, hw ); };
    CHECK( saves( 0x7F, 14 ) );
    CHECK( saves( 0x7F, 15 ) );
    CHECK( saves( 0x6F, 14 ) );
    CHECK( saves( 0x6F, 15 ) );
    const auto f = reinterpret_cast< double ( XT_MS* )( double ) >( reinterpret_cast< void* >( j.get< void( ) >( id ) ) );
    for ( const double x : { 0.0, 1.5, -3.25 } )
    {
        double want = sv_eight( x + 0, x + 7, x + 14, x + 21, x + 28, x + 35, x + 2, x + 9 );
        for ( int i { live - 1 }; i >= 0; --i ) want += x + i;
        CAPTURE( x );
        CHECK( f( x ) == want );
    }
}

TEST_CASE( "float conversions stay correct under register pressure", "[float][pressure]" )
{
    constexpr int live = 40;
    const auto    c    = compile< int64_t( double, int64_t ) >(
        Type::i64, { Type::f64, Type::i64 },
        [ & ]( ir::IRBuilder& b, const Args& a )
        {
            Args fs, is;
            for ( int i { 0 }; i < live; ++i ) fs.push_back( b.fadd( a[ 0 ], b.f64const( i ) ) );
            for ( int i { 0 }; i < live; ++i ) is.push_back( b.iadd( a[ 1 ], b.iconst( Type::i64, i ) ) );
            auto r = b.iconst( Type::i64, 0 );
            for ( int i { 0 }; i < live; ++i )
            {
                r = b.iadd( r, b.fcvt_to_uint_sat( Type::i64, fs[ i ] ) );
                r = b.iadd( r, b.fcvt_to_uint( Type::i64, b.fcvt_from_uint( Type::f64, is[ i ] ) ) );
            }
            for ( int i { live - 1 }; i >= 0; --i ) r = b.iadd( r, b.iadd( is[ i ], b.fcvt_to_sint( Type::i64, fs[ i ] ) ) );
            b.ret( r );
        } );
    for ( const auto [ x, y ] : { std::pair { 1.5, int64_t { 10 } }, std::pair { 1e19, int64_t { 1 } << 40 } } )
    {
        uint64_t want { 0 };
        for ( int i { 0 }; i < live; ++i )
        {
            want += static_cast< uint64_t >( x + i );
            want += static_cast< uint64_t >( y + i );
        }
        for ( int i { live - 1 }; i >= 0; --i )
            want += static_cast< uint64_t >( y + i ) + ( x + i < 9.2e18 ? static_cast< uint64_t >( static_cast< int64_t >( x + i ) ) : 0 );
        if ( x > 9.2e18 ) continue;
        CAPTURE( x, y );
        CHECK( static_cast< uint64_t >( c( x, y ) ) == want );
    }
}

#endif
