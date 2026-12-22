#include "support.hpp"

#include <xiao/opt/pipeline.hpp>

using namespace xt;

namespace
{
    constexpr opt::Pass licm_only[] {
        { "loop invariant motion", opt::hoist_invariants }
    };

    std::size_t count_in( const ir::IRFunction& fn, const uint32_t block, const ir::IROp op )
    {
        const auto& b = fn.blocks[ block ];
        return static_cast< std::size_t >( std::ranges::count( fn.insts.subspan( b.insts_offset, b.insts_count ), op, &ir::IRInst::op ) );
    }

    template < typename Body >
    ir::IRFunction& self_loop( ir::IRModule& m, Body&& body )
    {
        auto& fn = *m.get( m.declare( "f", Type::i64, { Type::i64, Type::ptr } ) );
        {
            ir::IRBuilder b { fn };
            const auto    entry = b.add_block( { Type::i64, Type::ptr } );
            const Type    ps[] { Type::i64 };
            const auto    loop = b.add_block( ps );
            const auto    exit = b.add_block( );
            b.switch_to_block( entry );
            const ValueRef start[] { b.param( 0 ) };
            const auto     n = b.param( 0 ), p = b.param( 1 );
            b.br( loop, start );
            b.switch_to_block( loop );
            const auto     i = b.block_params( loop )[ 0 ];
            const ValueRef next[] { body( b, i, n, p ) };
            b.brif( b.icmp( ir::ICmpCC::ne, next[ 0 ], b.iconst( Type::i64, 0 ) ), loop, next, exit, { } );
            b.switch_to_block( exit );
            b.ret( n );
            b.finalise( );
        }
        REQUIRE( opt::run_passes( fn, licm_only, true ).has_value( ) );
        return fn;
    }
} // namespace

TEST_CASE( "licm hoists a chain of invariant instructions", "[opt][licm]" )
{
    ir::IRModule m;
    const auto&  fn = self_loop( m,
                                 []( ir::IRBuilder& b, const ValueRef i, const ValueRef n, ValueRef )
                                 {
                                    return b.isub( i, b.bxor( b.imul( n, n ), n ) );
                                } );
    CHECK( count_in( fn, 0, ir::IROp::imul ) == 1 );
    CHECK( count_in( fn, 0, ir::IROp::bxor ) == 1 );
    CHECK( count_in( fn, 1, ir::IROp::isub ) == 1 );
}

TEST_CASE( "licm copies a constant its instruction needs", "[opt][licm]" )
{
    ir::IRModule m;
    const auto&  fn = self_loop( m,
                                 []( ir::IRBuilder& b, const ValueRef i, const ValueRef n, ValueRef )
                                 {
                                    const auto seven = b.iconst( Type::i64, 7 );
                                    return b.isub( b.iadd( i, seven ), b.bxor( b.imul( n, seven ), seven ) );
                                } );
    CHECK( count_in( fn, 0, ir::IROp::iconst ) == 1 );
    CHECK( count_in( fn, 0, ir::IROp::imul ) == 1 );
    CHECK( count_in( fn, 1, ir::IROp::iconst ) == 2 );
}

TEST_CASE( "licm leaves loads, divisions and compares in the loop", "[opt][licm]" )
{
    ir::IRModule m;
    const auto&  fn = self_loop( m,
                                 []( ir::IRBuilder& b, const ValueRef i, const ValueRef n, const ValueRef p )
                                 {
                                    const auto less = b.uextend( Type::i64, b.icmp( ir::ICmpCC::slt, n, b.iconst( Type::i64, 3 ) ) );
                                    return b.isub( b.iadd( i, less ), b.iadd( b.load( Type::i64, p ), b.idiv( n, n ) ) );
                                } );
    CHECK( count_in( fn, 1, ir::IROp::load ) == 1 );
    CHECK( count_in( fn, 1, ir::IROp::idiv ) == 1 );
    CHECK( count_in( fn, 1, ir::IROp::icmp ) == 2 );
    CHECK( fn.blocks[ 0 ].insts_count == 1 );
}

TEST_CASE( "licm moves out of every loop the value does not change in", "[opt][licm]" )
{
    ir::IRModule m;
    auto&        fn = *m.get( m.declare( "f", Type::i64, { Type::i64 } ) );
    {
        ir::IRBuilder b { fn };
        const Type    ps[] { Type::i64 };
        const auto    entry = b.add_block( ps ), outer = b.add_block( ps ), inner = b.add_block( ps ), latch = b.add_block( ),
                   exit = b.add_block( );
        b.switch_to_block( entry );
        const auto     n = b.param( 0 );
        const ValueRef start[] { n };
        b.br( outer, start );
        b.switch_to_block( outer );
        const auto i = b.block_params( outer )[ 0 ];
        b.br( inner, start );
        b.switch_to_block( inner );
        const auto     j = b.block_params( inner )[ 0 ];
        const ValueRef next_j[] { b.isub( j, b.iadd( b.imul( n, n ), b.bxor( i, n ) ) ) };
        b.brif( next_j[ 0 ], inner, next_j, latch, { } );
        b.switch_to_block( latch );
        const ValueRef next_i[] { b.isub( i, b.iconst( Type::i64, 1 ) ) };
        b.brif( next_i[ 0 ], outer, next_i, exit, { } );
        b.switch_to_block( exit );
        b.ret( n );
        b.finalise( );
    }
    REQUIRE( opt::run_passes( fn, licm_only, true ).has_value( ) );
    CHECK( count_in( fn, 0, ir::IROp::imul ) == 1 );
    CHECK( count_in( fn, 1, ir::IROp::bxor ) == 1 );
    CHECK( count_in( fn, 1, ir::IROp::iadd ) == 1 );
    CHECK( count_in( fn, 2, ir::IROp::isub ) == 1 );
}

TEST_CASE( "licm does not move code into another loop", "[opt][licm]" )
{
    ir::IRModule m;
    auto&        fn = *m.get( m.declare( "f", Type::i64, { Type::i64 } ) );
    {
        ir::IRBuilder b { fn };
        const Type    ps[] { Type::i64 };
        const auto    entry = b.add_block( ps ), first = b.add_block( ps ), second = b.add_block( ps ), exit = b.add_block( );
        b.switch_to_block( entry );
        const auto     n = b.param( 0 );
        const ValueRef start[] { n };
        b.br( first, start );
        b.switch_to_block( first );
        const ValueRef a[] { b.isub( b.block_params( first )[ 0 ], b.iconst( Type::i64, 1 ) ) };
        b.brif( a[ 0 ], first, a, second, start );
        b.switch_to_block( second );
        const ValueRef c[] { b.isub( b.block_params( second )[ 0 ], b.imul( n, n ) ) };
        b.brif( c[ 0 ], second, c, exit, { } );
        b.switch_to_block( exit );
        b.ret( n );
        b.finalise( );
    }
    REQUIRE( opt::run_passes( fn, licm_only, true ).has_value( ) );
    CHECK( count_in( fn, 1, ir::IROp::imul ) == 0 );
    CHECK( count_in( fn, 2, ir::IROp::imul ) == 1 );
}

TEST_CASE( "jit agrees with licm when the loop body never runs", "[opt][licm]" )
{
    Jit        j { jit::JITBuilder { isa::lookup_host( opt_flags( ) ) } };
    const auto id = j.define( "f", Type::i64, { Type::i64, Type::i64 },
                              []( ir::IRBuilder& b, const Args& a )
                              {
                                  const Type     ps[] { Type::i64, Type::i64 };
                                  const auto     head = b.add_block( ps ), body = b.add_block( ), exit = b.add_block( );
                                  const auto     zero = b.iconst( Type::i64, 0 );
                                  const ValueRef start[] { zero, zero };
                                  b.br( head, start );
                                  b.switch_to_block( head );
                                  const auto i = b.block_params( head )[ 0 ], s = b.block_params( head )[ 1 ];
                                  b.brif( b.icmp( ir::ICmpCC::slt, i, a[ 0 ] ), body, { }, exit, { } );
                                  b.switch_to_block( body );
                                  const auto     scaled = b.iadd( b.imul( a[ 1 ], b.iconst( Type::i64, 13 ) ), b.iconst( Type::i64, 5 ) );
                                  const ValueRef next[] { b.iadd( i, b.iconst( Type::i64, 1 ) ), b.iadd( s, b.bxor( scaled, i ) ) };
                                  b.br( head, next );
                                  b.switch_to_block( exit );
                                  b.ret( s );
                              } );
    j.finalise( );
    const auto f = j.get< int64_t( int64_t, int64_t ) >( id );
    CHECK( f( 0, 3 ) == 0 );
    CHECK( f( 1, 3 ) == 44 );
    CHECK( f( 3, 3 ) == 44 + 45 + 46 );
    CHECK( count_in( *j.irm.get( ir::FunctionRef { 0 } ), 2, ir::IROp::imul ) == 0 );
}