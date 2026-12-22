#include "support.hpp"

#include <xiao/ir/loops.hpp>

using namespace xt;

TEST_CASE( "loop tree nests an inner loop in its outer loop", "[ir][loops]" )
{
    ir::IRModule m;
    auto&        fn = *m.get( m.declare( "f", Type::i64, { Type::i64 } ) );
    {
        ir::IRBuilder b { fn };
        const auto    entry = b.add_block( { Type::i64 } );
        const auto    outer = b.add_block( );
        const auto    inner = b.add_block( );
        const auto    latch = b.add_block( );
        const auto    exit  = b.add_block( );
        b.switch_to_block( entry );
        b.br( outer );
        b.switch_to_block( outer );
        b.br( inner );
        b.switch_to_block( inner );
        b.brif( b.param( 0 ), inner, { }, latch, { } );
        b.switch_to_block( latch );
        b.brif( b.param( 0 ), outer, { }, exit, { } );
        b.switch_to_block( exit );
        b.ret( b.param( 0 ) );
        b.finalise( );
    }

    const ir::DomTree  dom { fn };
    const ir::LoopTree loops { fn, dom };
    REQUIRE( loops.size( ) == 2 );

    const auto in = loops.innermost( 2 ), out = loops.innermost( 1 );
    CHECK( loops.header( in ) == 2 );
    CHECK( loops.header( out ) == 1 );
    CHECK( loops.parent( in ) == out );
    CHECK( loops.parent( out ) == ir::LoopTree::NONE );
    CHECK( loops.innermost( 3 ) == out );
    CHECK( loops.innermost( 0 ) == ir::LoopTree::NONE );
    CHECK( loops.innermost( 4 ) == ir::LoopTree::NONE );
}

TEST_CASE( "loop tree ignores a cycle with two entries", "[ir][loops]" )
{
    ir::IRModule m;
    auto&        fn = *m.get( m.declare( "f", Type::i64, { Type::i64 } ) );
    {
        ir::IRBuilder b { fn };
        const auto    entry = b.add_block( { Type::i64 } );
        const auto    left  = b.add_block( );
        const auto    right = b.add_block( );
        const auto    exit  = b.add_block( );
        b.switch_to_block( entry );
        b.brif( b.param( 0 ), left, { }, right, { } );
        b.switch_to_block( left );
        b.br( right );
        b.switch_to_block( right );
        b.brif( b.param( 0 ), left, { }, exit, { } );
        b.switch_to_block( exit );
        b.ret( b.param( 0 ) );
        b.finalise( );
    }

    const ir::DomTree dom { fn };
    CHECK( ir::LoopTree { fn, dom }.size( ) == 0 );
}