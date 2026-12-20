#include "support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

using namespace xt;
using codegen::CallConv;

namespace
{
    using SnprintfFn = int ( * )( char*, std::size_t, const char*, ... );

    double h_vsum( const int n, ... )
    {
        va_list ap;
        va_start( ap, n );
        double sum = 0;
        for ( int i { 0 }; i < n; ++i ) sum += ( i + 1 ) * va_arg( ap, double );
        va_end( ap );
        return sum;
    }

    struct Big
    {
        int64_t a, b, c;
    };

    Big h_make_big( const int64_t x )
    { return { x, x * 2, x * 3 }; }

    jit::JITBuilder ccalls_builder( )
    {
        jit::JITBuilder b { isa::lookup_host( ) };
        b.symbol( "snprintf", reinterpret_cast< const void* >( static_cast< SnprintfFn >( &std::snprintf ) ) );
        b.symbol( "h_vsum", reinterpret_cast< const void* >( &h_vsum ) );
        b.symbol( "h_make_big", reinterpret_cast< const void* >( &h_make_big ) );
        return b;
    }

    module::FuncId import_variadic( Jit& j, const std::string_view name, const Type ret, const std::vector< ir::AbiParam >& params )
    {
        const auto id = j.mod.declare_function( name, module::Linkage::Import,
                                                module::Signature { .params = params, .ret = ret, .variadic = true } );
        REQUIRE( id.has_value( ) );
        return *id;
    }

    bool has_error( const std::vector< std::string >& errs, const std::string_view text )
    { return std::ranges::any_of( errs, [ & ]( const std::string& e ) { return e.find( text ) != std::string::npos; } ); }
} // namespace

TEST_CASE( "call snprintf with int, double and string varargs", "[jit][ccalls]" )
{
    Jit        j { ccalls_builder( ) };
    const auto callee = import_variadic( j, "snprintf", Type::i32, { Type::ptr, Type::i64, Type::ptr } );
    const auto id     = j.define( "f", Type::i32, { Type::ptr, Type::ptr, Type::ptr },
                                  [ & ]( ir::IRBuilder& b, const Args& a )
                                  {
                                  const auto fr = j.mod.declare_func_in_func( callee, b );
                                  b.ret( b.call( fr, Args { a[ 0 ], b.iconst( Type::i64, 64 ), a[ 1 ], b.iconst( Type::i32, 42 ),
                                                            b.f64const( 1.5 ), a[ 2 ] } ) );
                              } );
    j.finalise( );

    char       buf[ 64 ] { };
    const auto n = j.get< int32_t( char*, const char*, const char* ) >( id )( buf, "%d %f %s", "x" );
    CHECK( std::string { buf } == "42 1.500000 x" );
    CHECK( n == 13 );
}

TEST_CASE( "call snprintf with a double in the last register slot", "[jit][ccalls]" )
{
    Jit        j { ccalls_builder( ) };
    const auto callee = import_variadic( j, "snprintf", Type::i32, { Type::ptr, Type::i64, Type::ptr } );
    const auto id     = j.define( "f", Type::i32, { Type::ptr, Type::ptr, Type::f64 },
                                  [ & ]( ir::IRBuilder& b, const Args& a )
                                  {
                                  const auto fr = j.mod.declare_func_in_func( callee, b );
                                  b.ret( b.call( fr, Args { a[ 0 ], b.iconst( Type::i64, 64 ), a[ 1 ], a[ 2 ], b.iconst( Type::i32, 7 ) } ) );
                              } );
    j.finalise( );

    char buf[ 64 ] { };
    ( void ) j.get< int32_t( char*, const char*, double ) >( id )( buf, "%.2f %d", 2.25 );
    CHECK( std::string { buf } == "2.25 7" );
}

TEST_CASE( "call a variadic function that reads doubles with va_arg", "[jit][ccalls]" )
{
    for ( const int n : { 1, 3, 4, 8, 9, 12 } )
    {
        CAPTURE( n );
        Jit        j { ccalls_builder( ) };
        const auto callee = import_variadic( j, "h_vsum", Type::f64, { Type::i32 } );
        const auto id     = j.define( "f", Type::f64, { Type::f64 },
                                      [ & ]( ir::IRBuilder& b, const Args& a )
                                      {
                                      const auto fr = j.mod.declare_func_in_func( callee, b );
                                      Args       args { b.iconst( Type::i32, static_cast< uint64_t >( n ) ) };
                                      for ( int i { 0 }; i < n; ++i ) args.push_back( b.fadd( a[ 0 ], b.f64const( i ) ) );
                                      b.ret( b.call( fr, args ) );
                                  } );
        j.finalise( );

        double want = 0;
        for ( int i { 0 }; i < n; ++i ) want += ( i + 1 ) * ( 0.5 + i );
        CHECK( j.get< double( double ) >( id )( 0.5 ) == want );
    }
}

TEST_CASE( "a jitted sret function writes through the pointer and returns it", "[jit][ccalls][sret]" )
{
    Jit        j;
    const auto id = j.define( "f", Type::unit, { ir::AbiParam::sret( ) },
                              [ & ]( ir::IRBuilder& b, const Args& a )
                              {
                                  b.store( b.iconst( Type::i64, 11 ), a[ 0 ] );
                                  b.store( b.iconst( Type::i64, 22 ), a[ 0 ], 8 );
                                  b.store( b.iconst( Type::i64, 33 ), a[ 0 ], 16 );
                                  b.ret( );
                              } );
    j.finalise( );

    int64_t out[ 3 ] { };
    CHECK( j.get< void*( void* ) >( id )( out ) == out );
    CHECK( out[ 0 ] == 11 );
    CHECK( out[ 1 ] == 22 );
    CHECK( out[ 2 ] == 33 );
}

TEST_CASE( "call a host function that returns a 24-byte struct through sret", "[jit][ccalls][sret]" )
{
    Jit        j { ccalls_builder( ) };
    const auto callee = j.import( "h_make_big", Type::unit, { ir::AbiParam::sret( ), Type::i64 } );
    const auto id     = j.define( "f", Type::unit, { Type::ptr, Type::i64 },
                                  [ & ]( ir::IRBuilder& b, const Args& a )
                                  {
                                  const auto fr = j.mod.declare_func_in_func( callee, b );
                                  ( void ) b.call( fr, Args { a[ 0 ], a[ 1 ] } );
                                  b.ret( );
                              } );
    j.finalise( );

    Big out { };
    j.get< void( Big*, int64_t ) >( id )( &out, -7 );
    CHECK( out.a == -7 );
    CHECK( out.b == -14 );
    CHECK( out.c == -21 );
}

#if defined( __clang__ ) || defined( __GNUC__ )

namespace
{
    struct Quad
    {
        int64_t a, b, c, d;
    };

    __attribute__( ( sysv_abi ) ) int64_t h_quad( const int64_t k, const Quad q, const int64_t m )
    { return k + 2 * q.a + 3 * q.b + 5 * q.c + 7 * q.d + 11 * m; }
} // namespace

TEST_CASE( "pass a 32-byte struct by value to a system v function", "[jit][ccalls][byval]" )
{
    jit::JITBuilder builder { isa::lookup_host( ) };
    builder.symbol( "h_quad", reinterpret_cast< const void* >( &h_quad ) );
    Jit        j { std::move( builder ) };
    const auto callee = j.import( "h_quad", Type::i64, { Type::i64, ir::AbiParam::byval( 32 ), Type::i64 }, CallConv::SystemV );
    const auto id     = j.define( "f", Type::i64, { Type::ptr },
                                  [ & ]( ir::IRBuilder& b, const Args& a )
                                  {
                                  const auto fr = j.mod.declare_func_in_func( callee, b );
                                  b.ret( b.call( fr, Args { b.iconst( Type::i64, 1 ), a[ 0 ], b.iconst( Type::i64, 100 ) } ) );
                              } );
    j.finalise( );

    Quad q { 10, 20, 30, 40 };
    CHECK( j.get< int64_t( Quad* ) >( id )( &q ) == h_quad( 1, q, 100 ) );
}

#endif

TEST_CASE( "verifier rejects misplaced sret, byval off system v and unpromoted varargs", "[ir][verifier][ccalls]" )
{
    const auto errors_for = []( const std::vector< ir::AbiParam >& params, const Type ret, const CallConv cc, auto&& body )
    {
        ir::IRModule irm;
        auto&        fn = *irm.get( irm.declare( "f", ret, params, cc ) );
        {
            ir::IRBuilder     b { fn };
            std::vector< Type > tys( params.size( ) );
            std::ranges::transform( params, tys.begin( ), &ir::AbiParam::ty );
            b.switch_to_block( b.add_block( std::span< const Type > { tys } ) );
            body( b );
            b.finalise( );
        }
        return verify( fn );
    };

    SECTION( "byval on windows fastcall" )
    {
        const auto errs = errors_for( { ir::AbiParam::byval( 16 ) }, Type::unit, CallConv::WindowsFastcall, []( ir::IRBuilder& b ) { b.ret( ); } );
        CHECK( has_error( errs, "byval needs system_v and a size that is a multiple of 8" ) );
    }

    SECTION( "byval size not a multiple of 8" )
    {
        const auto errs = errors_for( { ir::AbiParam::byval( 20 ) }, Type::unit, CallConv::SystemV, []( ir::IRBuilder& b ) { b.ret( ); } );
        CHECK( has_error( errs, "byval needs system_v and a size that is a multiple of 8" ) );
    }

    SECTION( "sret as the second parameter" )
    {
        const auto errs = errors_for( { Type::i64, ir::AbiParam::sret( ) }, Type::unit, codegen::host_call_conv( ),
                                      []( ir::IRBuilder& b ) { b.ret( ); } );
        CHECK( has_error( errs, "sret must be the first parameter and a ptr" ) );
    }

    SECTION( "sret with a return value" )
    {
        const auto errs = errors_for( { ir::AbiParam::sret( ) }, Type::i64, codegen::host_call_conv( ),
                                      []( ir::IRBuilder& b ) { b.ret( b.iconst( Type::i64, 0 ) ); } );
        CHECK( has_error( errs, "a function with an sret parameter returns its result through it" ) );
    }

    SECTION( "f32 variadic argument" )
    {
        const auto errs = errors_for( { }, Type::unit, codegen::host_call_conv( ),
                                      []( ir::IRBuilder& b )
                                      {
                                          const auto fr = b.import_function( { ir::extns::function, 0 }, { Type::ptr }, Type::i32,
                                                                             codegen::host_call_conv( ), false, true );
                                          ( void ) b.call( fr, Args { b.iconst( Type::ptr, 0 ), b.f32const( 1.0f ) } );
                                          b.ret( );
                                      } );
        CHECK( has_error( errs, "variadic argument of type f32 must be promoted" ) );
    }

    SECTION( "variadic call with too few fixed arguments" )
    {
        const auto errs = errors_for( { }, Type::unit, codegen::host_call_conv( ),
                                      []( ir::IRBuilder& b )
                                      {
                                          const auto fr = b.import_function( { ir::extns::function, 0 }, { Type::ptr, Type::i64 }, Type::i32,
                                                                             codegen::host_call_conv( ), false, true );
                                          ( void ) b.call( fr, Args { b.iconst( Type::ptr, 0 ) } );
                                          b.ret( );
                                      } );
        CHECK( has_error( errs, "1 args, expected 2" ) );
    }
}
