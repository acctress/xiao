#include "reader_support.hpp"

#include <cstdint>
#include <limits>
#include <vector>

using namespace xt;

namespace
{
    std::string error_of( const std::string_view text )
    {
        const auto r = reader::parse_module( text );
        REQUIRE_FALSE( r.has_value( ) );
        return r.error( ).to_string( );
    }

    std::vector< int64_t > opcodes_in_loop( const ir::IRFunction& fn )
    {
        const ir::DomTree      dom { fn };
        const ir::LoopTree     loops { fn, dom };
        std::vector< int64_t > ops;
        for ( uint32_t b { 0 }; b < fn.blocks.size( ); ++b )
            if ( loops.innermost( b ) != ir::LoopTree::NONE )
                for ( uint32_t i { 0 }; i < fn.blocks[ b ].insts_count; ++i )
                    ops.push_back( static_cast< int64_t >( fn.insts[ fn.blocks[ b ].insts_offset + i ].op ) );
        return ops;
    }
} // namespace

TEST_CASE( "a jit function returns two integers", "[jit][multi-return]" )
{
    Jit        j;
    const auto divmod = j.define( "divmod", { Type::i64, Type::i64 }, { Type::i64, Type::i64 },
                                  []( ir::IRBuilder& b, const Args& a )
                                  { b.ret( { b.idiv( a[ 0 ], a[ 1 ] ), b.srem( a[ 0 ], a[ 1 ] ) } ); } );
    const auto swapped = j.define( "swapped", Type::i64, { Type::i64, Type::i64 },
                                   [ & ]( ir::IRBuilder& b, const Args& a )
                                   {
                                       const auto q = b.call( j.mod.declare_func_in_func( divmod, b ), a );
                                       const auto r = b.call_result( q, 1 );
                                       b.ret( b.isub( b.imul( r, b.iconst( Type::i64, 1000 ) ), q ) );
                                   } );
    j.finalise( );
    const auto f = j.get< int64_t( int64_t, int64_t ) >( swapped );
    CHECK( f( 47, 10 ) == 7 * 1000 - 4 );
    CHECK( f( -47, 10 ) == -7 * 1000 + 4 );
}

TEST_CASE( "return values that swap the argument registers arrive in order", "[jit][multi-return]" )
{
    Jit        j;
    const auto swap = j.define( "swap", { Type::i64, Type::i64, Type::f64, Type::f64 }, { Type::i64, Type::i64, Type::f64, Type::f64 },
                                []( ir::IRBuilder& b, const Args& a ) { b.ret( { a[ 1 ], a[ 0 ], a[ 3 ], a[ 2 ] } ); } );
    const auto use  = j.define( "use", Type::f64, { Type::i64, Type::i64, Type::f64, Type::f64 },
                                [ & ]( ir::IRBuilder& b, const Args& a )
                                {
                                    const auto first = b.call( j.mod.declare_func_in_func( swap, b ), a );
                                    const auto again = b.call( j.mod.declare_func_in_func( swap, b ),
                                                               Args { first, b.call_result( first, 1 ), b.call_result( first, 2 ),
                                                                      b.call_result( first, 3 ) } );
                                    const auto ints
                                        = b.isub( b.imul( first, b.iconst( Type::i64, 100 ) ), b.call_result( again, 1 ) );
                                    const auto floats = b.fsub( b.fmul( b.call_result( first, 2 ), b.f64const( 0.5 ) ),
                                                                b.call_result( again, 2 ) );
                                    b.ret( b.fadd( b.fcvt_from_sint( Type::f64, ints ), floats ) );
                                } );
    j.finalise( );
    const auto f = j.get< double( int64_t, int64_t, double, double ) >( use );
    CHECK( f( 3, 5, 0.25, 8.0 ) == ( 5 * 100 - 5 ) + ( 8.0 * 0.5 - 0.25 ) );
}

TEST_CASE( "narrow return values and an indirect call work together", "[jit][multi-return]" )
{
    Jit        j;
    const auto pair = j.define( "pair", { Type::i8, Type::f32 }, { Type::i32 },
                                []( ir::IRBuilder& b, const Args& a )
                                { b.ret( { b.ireduce( Type::i8, a[ 0 ] ), b.fcvt_from_sint( Type::f32, a[ 0 ] ) } ); } );
    const auto use  = j.define( "use", Type::f32, { Type::i32 },
                                [ & ]( ir::IRBuilder& b, const Args& a )
                                {
                                    const auto sig = b.import_signature( { Type::i32 }, { Type::i8, Type::f32 }, codegen::host_call_conv( ) );
                                    const auto fp  = b.func_addr( Type::ptr, j.mod.declare_func_in_func( pair, b ) );
                                    const auto n   = b.call_indirect( sig, fp, a );
                                    b.ret( b.fadd( b.fcvt_from_sint( Type::f32, b.sextend( Type::i32, n ) ), b.call_result( n, 1 ) ) );
                                } );
    j.finalise( );
    CHECK( j.get< float( int32_t ) >( use )( 300 ) == 344.0f );
    CHECK( j.get< float( int32_t ) >( use )( -1 ) == -2.0f );
}

#if !defined( _WIN32 )
TEST_CASE( "two return values match a two field C struct on System V", "[jit][multi-return]" )
{
    struct Ints
    {
        int64_t a, b;
    };
    struct Mixed
    {
        double  a;
        int64_t b;
    };

    Jit        j;
    const auto ints  = j.define( "ints", { Type::i64, Type::i64 }, { Type::i64 },
                                 []( ir::IRBuilder& b, const Args& a )
                                 { b.ret( { a[ 0 ], b.iadd( a[ 0 ], b.iconst( Type::i64, 1 ) ) } ); } );
    const auto mixed = j.define( "mixed", { Type::f64, Type::i64 }, { Type::i64 },
                                 []( ir::IRBuilder& b, const Args& a ) { b.ret( { b.fcvt_from_sint( Type::f64, a[ 0 ] ), a[ 0 ] } ); } );
    j.finalise( );
    const auto i = j.get< Ints( int64_t ) >( ints )( 41 );
    const auto m = j.get< Mixed( int64_t ) >( mixed )( 7 );
    CHECK( i.a == 41 );
    CHECK( i.b == 42 );
    CHECK( m.a == 7.0 );
    CHECK( m.b == 7 );
}
#endif

TEST_CASE( "licm keeps an expression that uses a later call result in the loop", "[opt][licm][multi-return]" )
{
    auto parsed = reader::parse_module( R"(
define @f(%n: i64) -> i64 {
    fn0 = @next(i64) -> i64, i64
block0:
    jump loop(0, 0)
loop(%i: i64, %sum: i64):
    %a, %b = call @next(%i)
    %c = imul %b, 3
    %d = iadd %sum, %c
    %more = icmp slt %a, %n
    brif %more, loop(%a, %d), done
done:
    return %d
}
)" );
    REQUIRE( parsed.has_value( ) );
    auto& fn = *parsed->ir.get( parsed->functions[ 0 ].second );
    REQUIRE( verify( fn ).empty( ) );
    REQUIRE( opt::optimise( fn, opt_flags( ) ).has_value( ) );
    CHECK( verify( fn ).empty( ) );
    CHECK( std::ranges::contains( opcodes_in_loop( fn ), static_cast< int64_t >( ir::IROp::imul ) ) );
}

TEST_CASE( "multiple returns survive the text form", "[reader][multi-return]" )
{
    check_round_trip( "define @f(%v0: i64, %v1: f64) -> i64, f64 {\n"
                      "    sig0 = (i64) -> f32, f32\n"
                      "    fn0 = @g(i64, f64) -> i64, f64, i64\n"
                      "\n"
                      "block0:\n"
                      "    %v2, %v3, %v4 = call @g(%v0, %v1)\n"
                      "    %v5, %v6 = call_indirect sig0, %v4(%v2)\n"
                      "    return %v4, %v3\n"
                      "}\n" );
}

TEST_CASE( "reader reports wrong result names", "[reader][multi-return]" )
{
    CHECK( error_of( "define @f() {\n  fn0 = @g() -> i64, i64\nblock0:\n  %a, %b, %c = call @g()\n  return\n}\n" )
           == "4:3: 3 names for 2 result(s)" );
    CHECK( error_of( "define @f(%x: i64) {\nblock0:\n  %a, %b = iadd %x, 1\n  return\n}\n" ) == "3:3: 2 names for 1 result(s)" );
    CHECK( error_of( "define @f() -> i8, i8, i8, i8, i8, i8, i8, i8, i8 {\n  return\n}\n" )
           == "1:48: a function returns at most 8 values" );
}

TEST_CASE( "the verifier checks every return value", "[verifier][multi-return]" )
{
    const auto errors = []( const ir::RetTypes ret, const auto& body )
    {
        ir::IRModule m;
        auto&        fn = *m.get( m.declare( "f", ret, { Type::i64, Type::f64 } ) );
        {
            ir::IRBuilder b { fn };
            b.switch_to_block( b.add_block( { Type::i64, Type::f64 } ) );
            body( b );
            b.finalise( );
        }
        std::vector< std::string > out;
        for ( const auto& e : verify( fn ) ) out.push_back( e );
        return out;
    };
    using Errors = std::vector< std::string >;
    CHECK( errors( { Type::i64, Type::f64 }, []( auto& b ) { b.ret( { b.param( 0 ), b.param( 1 ) } ); } ) == Errors { } );
    CHECK( errors( { Type::i64, Type::i64 }, []( auto& b ) { b.ret( { b.param( 0 ), b.param( 1 ) } ); } )
           == Errors { "ret: value 1 is f64, the function's signature wants i64" } );
    CHECK( errors( { Type::i64, Type::f64 }, []( auto& b ) { b.ret( b.param( 0 ) ); } ) == Errors { "ret: 1 operands, expected 2" } );
}

TEST_CASE( "more return values than registers is an error", "[isa][multi-return]" )
{
    const auto messages = []( const std::string_view text )
    {
        auto parsed = reader::parse_module( text );
        REQUIRE( parsed.has_value( ) );
        codegen::Context ctx { *parsed->ir.get( parsed->functions[ 0 ].second ) };
        const auto       isa = isa::lookup_host( );
        const auto       r   = ctx.compile( *isa );
        if ( r ) return std::vector< std::string > { };
        CHECK( r.error( ).kind == codegen::CodegenError::Kind::Unsupported );
        return r.error( ).messages;
    };
    using Messages = std::vector< std::string >;
    const std::string advice = " returns more than two integers or two floats; return the rest through an sret pointer";

    CHECK( messages( "define @f(%a: i64, %x: f64) -> i64, f64, i64, f64 {\n  return %a, %x, %a, %x\n}\n" ) == Messages { } );
    CHECK( messages( "define @f(%a: i64) -> i64, i64, i64 {\n  return %a, %a, %a\n}\n" ) == Messages { "the function" + advice } );
    CHECK( messages( "define @f(%x: f64) -> f64, f64, f64 {\n  return %x, %x, %x\n}\n" ) == Messages { "the function" + advice } );
    CHECK( messages( "define @f() {\n  fn0 = @g() -> i64, i64, i64\nblock0:\n  call @g()\n  return\n}\n" ) == Messages { "fn0" + advice } );
    CHECK( messages( "define @f(%p: ptr) {\n  sig0 = () -> f32, f32, f32\nblock0:\n  call_indirect sig0, %p()\n  return\n}\n" )
           == Messages { "sig0" + advice } );
}
