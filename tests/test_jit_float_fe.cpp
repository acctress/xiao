#include "support.hpp"

#include <xiao/isa/x86/inst/inst.hpp>
#include <xiao/isa/x86/inst/regs.hpp>

#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <cstdint>
#include <limits>
#include <vector>

using namespace xt;
using CC = ir::ICmpCC;

namespace
{
    uint64_t u( const int64_t v )
    { return static_cast< uint64_t >( v ); }

    std::vector< int64_t > bit_patterns( )
    {
        std::vector< int64_t > out { 0, 1, static_cast< int64_t >( 0x7FF8000000000000ull ), std::numeric_limits< int64_t >::min( ),
                                     static_cast< int64_t >( 0x7FF0000000000000ull ), static_cast< int64_t >( 0xFFF0000000000001ull ) };
        for ( const auto v : edge_values( ) ) out.push_back( v );
        return out;
    }

    bool has_sse( const codegen::CompiledCode& code, const uint8_t prefix, const uint8_t op )
    {
        const auto& b = code.code;
        for ( std::size_t i = 0; i + 2 < b.size( ); ++i )
        {
            if ( prefix && b[ i ] != prefix ) continue;
            auto j = prefix ? i + 1 : i;
            if ( ( b[ j ] & 0xF0 ) == 0x40 ) ++j;
            if ( j + 1 < b.size( ) && b[ j ] == 0x0F && b[ j + 1 ] == op ) return true;
        }
        return false;
    }
}

TEST_CASE( "float plumbing bitcast round-trips i64 through f64", "[float]" )
{
    const auto c = compile< int64_t( int64_t ) >( Type::i64, { Type::i64 },
                                                  [ & ]( ir::IRBuilder& b, const Args& a )
                                                  { b.ret( b.bitcast( Type::i64, b.bitcast( Type::f64, a[ 0 ] ) ) ); } );
    for ( const auto x : bit_patterns( ) )
    {
        CAPTURE( x );
        CHECK( c( x ) == x );
    }
}

TEST_CASE( "float plumbing bitcast round-trips i32 through f32", "[float]" )
{
    const auto c = compile< int64_t( int64_t ) >( Type::i64, { Type::i64 },
                                                  [ & ]( ir::IRBuilder& b, const Args& a )
                                                  {
                                                      const auto f = b.bitcast( Type::f32, b.ireduce( Type::i32, a[ 0 ] ) );
                                                      b.ret( b.uextend( Type::i64, b.bitcast( Type::i32, f ) ) );
                                                  } );
    for ( const auto x : bit_patterns( ) )
    {
        CAPTURE( x );
        CHECK( u( c( x ) ) == ( u( x ) & 0xFFFF'FFFFull ) );
    }
}

TEST_CASE( "float plumbing constants are bit-exact", "[float]" )
{
    for ( const double d : { 0.0, -0.0, 1.5, std::numeric_limits< double >::quiet_NaN( ), std::numeric_limits< double >::denorm_min( ),
                             -std::numeric_limits< double >::infinity( ) } )
    {
        const auto c = compile< int64_t( ) >( Type::i64, { },
                                              [ & ]( ir::IRBuilder& b, const Args& )
                                              { b.ret( b.bitcast( Type::i64, b.f64const( d ) ) ); } );
        CAPTURE( d );
        CHECK( u( c( ) ) == std::bit_cast< uint64_t >( d ) );
    }

    for ( const float f : { 0.0f, -0.0f, 1.5f, std::numeric_limits< float >::quiet_NaN( ), std::numeric_limits< float >::denorm_min( ) } )
    {
        const auto c = compile< int64_t( ) >( Type::i64, { },
                                              [ & ]( ir::IRBuilder& b, const Args& )
                                              { b.ret( b.uextend( Type::i64, b.bitcast( Type::i32, b.f32const( f ) ) ) ); } );
        CAPTURE( f );
        CHECK( u( c( ) ) == std::bit_cast< uint32_t >( f ) );
    }
}

TEST_CASE( "float plumbing stores and loads through a stack slot", "[float]" )
{
    const auto c64 = compile< int64_t( int64_t ) >( Type::i64, { Type::i64 },
                                                    [ & ]( ir::IRBuilder& b, const Args& a )
                                                    {
                                                        const auto p = b.stack_addr( Type::ptr, b.create_stack_slot( 8, 8 ) );
                                                        b.store( b.bitcast( Type::f64, a[ 0 ] ), p );
                                                        b.ret( b.bitcast( Type::i64, b.load( Type::f64, p ) ) );
                                                    } );
    const auto c32 = compile< int64_t( int64_t ) >( Type::i64, { Type::i64 },
                                                    [ & ]( ir::IRBuilder& b, const Args& a )
                                                    {
                                                        const auto p = b.stack_addr( Type::ptr, b.create_stack_slot( 8, 8 ) );
                                                        b.store( a[ 0 ], p );
                                                        b.store( b.bitcast( Type::f32, b.ireduce( Type::i32, a[ 0 ] ) ), p, 4 );
                                                        b.ret( b.load( Type::i64, p ) );
                                                    } );
    for ( const auto x : bit_patterns( ) )
    {
        CAPTURE( x );
        CHECK( c64( x ) == x );
        CHECK( u( c32( x ) ) == ( ( u( x ) << 32 ) | ( u( x ) & 0xFFFF'FFFFull ) ) );
    }
}

TEST_CASE( "float plumbing keeps many live f64 values across a loop", "[float]" )
{
    constexpr int live = 20;
    const auto    c    = compile< int64_t( int64_t, int64_t ) >(
        Type::i64, { Type::i64, Type::i64 },
        [ & ]( ir::IRBuilder& b )
        {
            const auto entry  = b.add_block( { Type::i64, Type::i64 } );
            const auto header = b.add_block( { Type::i64 } );
            const auto body   = b.add_block( );
            const auto exit   = b.add_block( );
            b.switch_to_block( entry );
            const auto x = b.block_param( entry, 0 );
            const auto n = b.block_param( entry, 1 );

            std::vector< ValueRef > fs;
            for ( int k = 0; k < live; ++k ) fs.push_back( b.bitcast( Type::f64, b.iadd( x, b.iconst( Type::i64, u( k ) ) ) ) );
            const ValueRef zero[] = { b.iconst( Type::i64, 0 ) };
            b.br( header, zero );

            b.switch_to_block( header );
            const auto i = b.block_param( header, 0 );
            b.brif( b.icmp( CC::slt, i, n ), body, { }, exit, { } );

            b.switch_to_block( body );
            const ValueRef next[] = { b.iadd( i, b.iconst( Type::i64, 1 ) ) };
            b.br( header, next );

            b.switch_to_block( exit );
            auto sum = b.iconst( Type::i64, 0 );
            for ( int k = 0; k < live; ++k ) sum = b.iadd( b.imul( sum, b.iconst( Type::i64, 3 ) ), b.bitcast( Type::i64, fs[ k ] ) );
            b.ret( sum );
        } );

    CHECK( has_sse( c.code, 0xF2, 0x11 ) );
    CHECK( has_sse( c.code, 0xF2, 0x10 ) );
    for ( const int64_t x : { 0ll, 1ll, -7ll, 0x7FF8000000000000ll, 0x123456789ABCll } )
        for ( const int64_t n : { 0ll, 1ll, 5ll } )
        {
            uint64_t want = 0;
            for ( int k = 0; k < live; ++k ) want = want * 3 + ( u( x ) + u( k ) );
            CAPTURE( x, n );
            CHECK( u( c( x, n ) ) == want );
        }
}

TEST_CASE( "float plumbing swaps two f64 block params in a loop", "[float]" )
{
    const auto c = compile< int64_t( int64_t, int64_t, int64_t ) >(
        Type::i64, { Type::i64, Type::i64, Type::i64 },
        [ & ]( ir::IRBuilder& b )
        {
            const auto entry  = b.add_block( { Type::i64, Type::i64, Type::i64 } );
            const auto header = b.add_block( { Type::f64, Type::f64, Type::i64 } );
            const auto body   = b.add_block( );
            const auto exit   = b.add_block( );
            b.switch_to_block( entry );
            const ValueRef init[] = { b.bitcast( Type::f64, b.block_param( entry, 0 ) ), b.bitcast( Type::f64, b.block_param( entry, 1 ) ),
                                      b.iconst( Type::i64, 0 ) };
            b.br( header, init );

            b.switch_to_block( header );
            const auto fa = b.block_param( header, 0 );
            const auto fb = b.block_param( header, 1 );
            const auto i  = b.block_param( header, 2 );
            b.brif( b.icmp( CC::slt, i, b.block_param( entry, 2 ) ), body, { }, exit, { } );

            b.switch_to_block( body );
            const ValueRef swapped[] = { fb, fa, b.iadd( i, b.iconst( Type::i64, 1 ) ) };
            b.br( header, swapped );

            b.switch_to_block( exit );
            b.ret( b.isub( b.bitcast( Type::i64, fa ), b.bitcast( Type::i64, fb ) ) );
        } );

    CHECK( has_sse( c.code, 0, 0x28 ) );
    for ( const int64_t n : { 0ll, 1ll, 2ll, 7ll, 10ll } )
    {
        CAPTURE( n );
        CHECK( c( 100, 3, n ) == ( n % 2 == 0 ? 97 : -97 ) );
    }
}

TEST_CASE( "float plumbing instructions print xmm registers", "[float]" )
{
    using namespace xiao::x86_64;
    const auto xmm9 = Reg::from_preg( XMM9 );
    const auto rsp8 = AddressMode { .base = Reg::from_preg( RSP ), .disp = 8 };
    CHECK( inst::movsd_rm { xmm9, rsp8 }.to_string( ) == "movsd xmm9, qword ptr [rsp+0x8]" );
    CHECK( inst::movss_mr { rsp8, xmm9 }.to_string( ) == "movss dword ptr [rsp+0x8], xmm9" );
    CHECK( inst::movaps_rm { Reg::from_preg( XMM1 ), XmmMem { xmm9 } }.to_string( ) == "movaps xmm1, xmm9" );
    CHECK( inst::movq_a { xmm9, GprMem { Reg::from_preg( R12 ) } }.to_string( ) == "movq xmm9, r12" );
    CHECK( inst::movd_b { GprMem { Reg::from_preg( RAX ) }, xmm9 }.to_string( ) == "movd eax, xmm9" );
}
