#include "support.hpp"

#include <xiao/opt/pipeline.hpp>

using namespace xt;

namespace
{
    std::string print_fn( const ir::IRModule& m, const ir::IRFunction& fn )
    {
        std::string out;
        m.fmt_function( std::back_inserter( out ), fn, []( const ir::ExternalName n ) { return std::format( "u{}:{}", n.ns, n.index ); } );
        return out;
    }

    uint32_t def_of( const ir::IRFunction& fn, const ValueRef v )
    { return fn.values[ v.id ].inst.id; }
}

TEST_CASE( "editor replaces uses in operands and branch arguments", "[opt][editor]" )
{
    ir::IRModule m;
    auto&        fn = *m.get( m.declare( "f", Type::i64, { Type::i64 } ) );
    ValueRef     sum { }, product { };
    {
        ir::IRBuilder b { fn };
        const auto    entry = b.add_block( { Type::i64 } );
        const Type    exit_params[] { Type::i64 };
        const auto    exit = b.add_block( exit_params );
        b.switch_to_block( entry );
        sum     = b.iadd( b.param( 0 ), b.param( 0 ) );
        product = b.imul( sum, b.param( 0 ) );
        const ValueRef args[] { product };
        b.br( exit, args );
        b.switch_to_block( exit );
        b.ret( b.block_params( exit )[ 0 ] );
        b.finalise( );
    }

    opt::FuncEditor ed { fn };
    ed.replace_uses( product, sum );
    ed.remove( def_of( fn, product ) );
    REQUIRE( ed.changed( ) );
    ed.commit( );

    CHECK_FALSE( ed.changed( ) );
    CHECK( verify( fn ).empty( ) );
    CHECK( print_fn( m, fn ) == "define @f(%v0: i64) -> i64 {\nblock0:\n    %v2 = iadd %v0, %v0\n    jump block1(%v2)\n\nblock1(%v1: i64):\n    return %v1\n}\n" );
}

TEST_CASE( "editor drops unreachable blocks and renumbers successors", "[opt][editor]" )
{
    ir::IRModule m;
    auto&        fn = *m.get( m.declare( "f", Type::i64 ) );
    {
        ir::IRBuilder b { fn };
        const auto    entry = b.add_block( );
        const auto    dead  = b.add_block( );
        const auto    live  = b.add_block( );
        b.switch_to_block( entry );
        b.br( live );
        b.switch_to_block( dead );
        b.ret( b.iconst( Type::i64, 1 ) );
        b.switch_to_block( live );
        b.ret( b.iconst( Type::i64, 2 ) );
        b.finalise( );
    }

    opt::FuncEditor ed { fn };
    ed.commit( );

    CHECK( fn.blocks.size( ) == 2 );
    CHECK( verify( fn ).empty( ) );
    CHECK( print_fn( m, fn ) == "define @f() -> i64 {\nblock0:\n    jump block1\n\nblock1:\n    return 2\n}\n" );
}

TEST_CASE( "editor keeps source locations and definitions in step with instructions", "[opt][editor]" )
{
    ir::IRModule m;
    auto&        fn = *m.get( m.declare( "f", Type::i64, { Type::i64 } ) );
    ValueRef     unused { }, kept { };
    {
        ir::IRBuilder b { fn };
        b.switch_to_block( b.add_block( { Type::i64 } ) );
        b.set_srcloc( 10 );
        unused = b.iadd( b.param( 0 ), b.param( 0 ) );
        b.set_srcloc( 20 );
        kept = b.imul( b.param( 0 ), b.param( 0 ) );
        b.set_srcloc( 30 );
        b.ret( kept );
        b.finalise( );
    }

    opt::FuncEditor ed { fn };
    ed.remove( def_of( fn, unused ) );
    ed.commit( );

    REQUIRE( fn.insts.size( ) == 2 );
    CHECK( fn.srclocs.size( ) == 2 );
    CHECK( fn.srclocs[ def_of( fn, kept ) ] == 20 );
    CHECK( fn.insts[ def_of( fn, kept ) ].result == kept );
    CHECK( def_of( fn, unused ) == ~0u );
    CHECK( verify( fn ).empty( ) );
}

TEST_CASE( "O0 leaves the function untouched", "[opt][pipeline]" )
{
    ir::IRModule m;
    auto&        fn = *m.get( m.declare( "f", Type::i64 ) );
    {
        ir::IRBuilder b { fn };
        const auto    entry = b.add_block( );
        const auto    dead  = b.add_block( );
        b.switch_to_block( entry );
        b.ret( b.iconst( Type::i64, 7 ) );
        b.switch_to_block( dead );
        b.ret( b.iconst( Type::i64, 8 ) );
        b.finalise( );
    }
    const auto* insts = fn.insts.data( );

    REQUIRE( opt::optimise( fn, codegen::Flags { } ).has_value( ) );
    CHECK( fn.insts.data( ) == insts );
    CHECK( fn.blocks.size( ) == 2 );

    REQUIRE( opt::optimise( fn, opt_flags( ) ).has_value( ) );
    CHECK( fn.blocks.size( ) == 1 );
}

TEST_CASE( "pipeline names the pass that broke the function", "[opt][pipeline]" )
{
    ir::IRModule m;
    auto&        fn = *m.get( m.declare( "f", Type::i64 ) );
    {
        ir::IRBuilder b { fn };
        b.switch_to_block( b.add_block( ) );
        b.ret( b.iconst( Type::i64, 7 ) );
        b.finalise( );
    }

    const opt::Pass passes[] { { "drop return", +[]( opt::FuncEditor& ed ) { ed.remove( static_cast< uint32_t >( ed.func( ).insts.size( ) ) - 1 ); } } };
    const auto      r = opt::run_passes( fn, passes, true );
    REQUIRE_FALSE( r.has_value( ) );
    CHECK( r.error( ).front( ).starts_with( "after drop return: " ) );
}

TEST_CASE( "jit runs optimised code", "[opt][pipeline]" )
{
    Jit        j { jit::JITBuilder { isa::lookup_host( opt_flags( ) ) } };
    const auto id = j.define( "f", Type::i64, { Type::i64 },
                              []( ir::IRBuilder& b, const Args& a )
                              {
                                  const auto t = b.add_block( );
                                  const auto e = b.add_block( );
                                  const auto u = b.add_block( );
                                  b.brif( a[ 0 ], t, { }, e, { } );
                                  b.switch_to_block( t );
                                  b.ret( b.iconst( Type::i64, 1 ) );
                                  b.switch_to_block( e );
                                  b.ret( b.iconst( Type::i64, 2 ) );
                                  b.switch_to_block( u );
                                  b.ret( b.iconst( Type::i64, 3 ) );
                              } );
    j.finalise( );
    const auto f = j.get< int64_t( int64_t ) >( id );
    CHECK( f( 1 ) == 1 );
    CHECK( f( 0 ) == 2 );
    CHECK( j.irm.get( ir::FunctionRef { 0 } )->blocks.size( ) == 3 );
    CHECK( j.unoptimised[ 0 ]->blocks.size( ) == 4 );
}

TEST_CASE( "editor inserts and moves instructions", "[opt][editor]" )
{
    ir::IRModule m;
    auto&        fn = *m.get( m.declare( "f", Type::i64, { Type::i64 } ) );
    ValueRef     product { };
    {
        ir::IRBuilder b { fn };
        const auto    entry = b.add_block( { Type::i64 } );
        const auto    exit  = b.add_block( );
        b.switch_to_block( entry );
        b.br( exit );
        b.switch_to_block( exit );
        product = b.imul( b.param( 0 ), b.param( 0 ) );
        b.ret( product );
        b.finalise( );
    }

    opt::FuncEditor ed { fn };
    const auto      jump = fn.blocks[ 0 ].insts_offset;
    const auto      mul  = def_of( fn, product );
    const auto      five = ed.insert_before( jump, { .op = ir::IROp::iconst, .imm = 5 }, Type::i64 );
    const auto      sum  = ed.insert_before( jump, { .op = ir::IROp::iadd }, Type::i64, { fn.block_params[ 0 ], five } );
    CHECK( ed.constant( five ) == 5 );
    ed.move_before( mul, jump );
    fn.operands[ fn.insts[ mul ].ops_offset + 1 ] = sum;
    ed.commit( );

    CHECK( verify( fn ).empty( ) );
    CHECK( fn.values[ product.id ].inst.id == 2 );
    CHECK( print_fn( m, fn ) == "define @f(%v0: i64) -> i64 {\nblock0:\n    %v5 = iadd %v0, 5\n    %v2 = imul %v0, %v5\n    jump block1\n\nblock1:\n    return %v2\n}\n" );
}
