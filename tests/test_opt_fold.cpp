#include "support.hpp"

#include <xiao/opt/pipeline.hpp>

using namespace xt;

namespace
{
    constexpr opt::Pass fold_only[] { { "constant folding", opt::fold_constants } };

    template < typename Body >
    void build_folded( ir::IRFunction& fn, const std::vector< Type >& params, Body&& body )
    {
        {
            ir::IRBuilder b { fn };
            b.switch_to_block( b.add_block( std::span< const Type > { params } ) );
            body( b );
            b.finalise( );
        }
        REQUIRE( opt::run_passes( fn, fold_only, true ).has_value( ) );
    }

    ValueRef returned( const ir::IRFunction& fn )
    {
        const auto& blk = fn.blocks.back( );
        const auto& ret = fn.insts[ blk.insts_offset + blk.insts_count - 1 ];
        return fn.operands[ ret.ops_offset ];
    }

    std::optional< uint64_t > returned_const( const ir::IRFunction& fn )
    {
        const auto def = fn.values[ returned( fn ).id ].inst.id;
        if ( def == ~0u || fn.insts[ def ].op != ir::IROp::iconst ) return std::nullopt;
        return fn.insts[ def ].imm;
    }

    template < typename Body >
    std::optional< uint64_t > fold_value( const Type ret, Body&& body )
    {
        ir::IRModule m;
        auto&        fn = *m.get( m.declare( "f", ret ) );
        build_folded( fn, { }, [ & ]( ir::IRBuilder& b ) { b.ret( body( b ) ); } );
        return returned_const( fn );
    }

    template < typename Body >
    bool folds_to_param( Body&& body )
    {
        ir::IRModule m;
        auto&        fn = *m.get( m.declare( "f", Type::i64, { Type::i64 } ) );
        build_folded( fn, { Type::i64 }, [ & ]( ir::IRBuilder& b ) { b.ret( body( b, b.param( 0 ) ) ); } );
        return returned( fn ) == fn.block_params[ 0 ];
    }
}

TEST_CASE( "folding computes integer arithmetic", "[opt][fold]" )
{
    CHECK( fold_value( Type::i64, []( ir::IRBuilder& b ) { return b.iadd( b.iconst( Type::i64, 69 ), b.iconst( Type::i64, 92 ) ); } ) == 161 );
    CHECK( fold_value( Type::i64,
                       []( ir::IRBuilder& b )
                       {
                           const auto sum = b.iadd( b.iconst( Type::i64, 1 ), b.iconst( Type::i64, 2 ) );
                           return b.imul( sum, b.iconst( Type::i64, 3 ) );
                       } )
           == 9 );
    CHECK( fold_value( Type::i64, []( ir::IRBuilder& b ) { return b.udiv( b.iconst( Type::i64, 7 ), b.iconst( Type::i64, 2 ) ); } ) == 3 );
    CHECK( fold_value( Type::i64, []( ir::IRBuilder& b ) { return b.ineg( b.iconst( Type::i64, 5 ) ); } ) == static_cast< uint64_t >( -5 ) );
}

TEST_CASE( "folding wraps and masks at the operation's width", "[opt][fold]" )
{
    CHECK( fold_value( Type::i8, []( ir::IRBuilder& b ) { return b.iadd( b.iconst( Type::i8, 200 ), b.iconst( Type::i8, 100 ) ); } ) == 44 );
    CHECK( fold_value( Type::i8, []( ir::IRBuilder& b ) { return b.sshr( b.iconst( Type::i8, 0x80 ), b.iconst( Type::i8, 1 ) ); } ) == 0xC0 );
    CHECK( fold_value( Type::i32, []( ir::IRBuilder& b ) { return b.ishl( b.iconst( Type::i32, 1 ), b.iconst( Type::i32, 33 ) ); } ) == 2 );
    CHECK( fold_value( Type::i16, []( ir::IRBuilder& b ) { return b.clz( b.iconst( Type::i16, 1 ) ); } ) == 15 );
    CHECK( fold_value( Type::i8, []( ir::IRBuilder& b ) { return b.icmp( ir::ICmpCC::slt, b.iconst( Type::i8, 0xFF ), b.iconst( Type::i8, 0 ) ); } ) == 1 );
    CHECK( fold_value( Type::i64, []( ir::IRBuilder& b ) { return b.sextend( Type::i64, b.iconst( Type::i8, 0x80 ) ); } ) == 0xFFFF'FFFF'FFFF'FF80 );
    CHECK( fold_value( Type::i8, []( ir::IRBuilder& b ) { return b.ireduce( Type::i8, b.iconst( Type::i64, 0x1234 ) ); } ) == 0x34 );
}

TEST_CASE( "folding never removes a trap", "[opt][fold]" )
{
    CHECK_FALSE( fold_value( Type::i64, []( ir::IRBuilder& b ) { return b.idiv( b.iconst( Type::i64, 7 ), b.iconst( Type::i64, 0 ) ); } ) );
    CHECK_FALSE( fold_value( Type::i64, []( ir::IRBuilder& b ) { return b.urem( b.iconst( Type::i64, 7 ), b.iconst( Type::i64, 0 ) ); } ) );
    CHECK_FALSE( fold_value( Type::i32, []( ir::IRBuilder& b ) { return b.idiv( b.iconst( Type::i32, 0x8000'0000 ), b.iconst( Type::i32, ~0ull ) ); } ) );
    CHECK( fold_value( Type::i32, []( ir::IRBuilder& b ) { return b.srem( b.iconst( Type::i32, 0x8000'0000 ), b.iconst( Type::i32, ~0ull ) ); } ) == 0 );
}

TEST_CASE( "simplification forwards the operand of an identity", "[opt][fold]" )
{
    const auto c = []( ir::IRBuilder& b, const uint64_t v ) { return b.iconst( Type::i64, v ); };
    CHECK( folds_to_param( [ & ]( ir::IRBuilder& b, const ValueRef x ) { return b.iadd( x, c( b, 0 ) ); } ) );
    CHECK( folds_to_param( [ & ]( ir::IRBuilder& b, const ValueRef x ) { return b.iadd( c( b, 0 ), x ); } ) );
    CHECK( folds_to_param( [ & ]( ir::IRBuilder& b, const ValueRef x ) { return b.imul( c( b, 1 ), x ); } ) );
    CHECK( folds_to_param( [ & ]( ir::IRBuilder& b, const ValueRef x ) { return b.band( x, c( b, ~0ull ) ); } ) );
    CHECK( folds_to_param( [ & ]( ir::IRBuilder& b, const ValueRef x ) { return b.ishl( x, c( b, 64 ) ); } ) );
    CHECK( folds_to_param( [ & ]( ir::IRBuilder& b, const ValueRef x ) { return b.bor( x, x ); } ) );
    CHECK( folds_to_param( [ & ]( ir::IRBuilder& b, const ValueRef x ) { return b.bnot( b.bnot( x ) ); } ) );
    CHECK( folds_to_param( [ & ]( ir::IRBuilder& b, const ValueRef x ) { return b.select( c( b, 1 ), x, c( b, 9 ) ); } ) );
    CHECK_FALSE( folds_to_param( [ & ]( ir::IRBuilder& b, const ValueRef x ) { return b.isub( c( b, 0 ), x ); } ) );
}

TEST_CASE( "simplification knows results that do not depend on the operand", "[opt][fold]" )
{
    const auto run = []( auto body )
    {
        ir::IRModule m;
        auto&        fn = *m.get( m.declare( "f", Type::i64, { Type::i64 } ) );
        build_folded( fn, { Type::i64 }, [ & ]( ir::IRBuilder& b ) { b.ret( body( b, b.param( 0 ) ) ); } );
        return returned_const( fn );
    };
    CHECK( run( []( ir::IRBuilder& b, const ValueRef x ) { return b.isub( x, x ); } ) == 0 );
    CHECK( run( []( ir::IRBuilder& b, const ValueRef x ) { return b.bxor( x, x ); } ) == 0 );
    CHECK( run( []( ir::IRBuilder& b, const ValueRef x ) { return b.imul( x, b.iconst( Type::i64, 0 ) ); } ) == 0 );
    CHECK( run( []( ir::IRBuilder& b, const ValueRef x ) { return b.srem( x, b.iconst( Type::i64, ~0ull ) ); } ) == 0 );
    CHECK( run( []( ir::IRBuilder& b, const ValueRef x ) { return b.uextend( Type::i64, b.icmp( ir::ICmpCC::ule, x, x ) ); } ) == 1 );
}

TEST_CASE( "constant brif becomes a jump and drops the other arm", "[opt][fold]" )
{
    for ( const uint64_t cond : { 0, 1 } )
    {
        ir::IRModule m;
        auto&        fn = *m.get( m.declare( "f", Type::i64 ) );
        build_folded( fn, { },
                      [ & ]( ir::IRBuilder& b )
                      {
                          const Type     ps[] { Type::i64 };
                          const auto     t = b.add_block( ps );
                          const auto     e = b.add_block( ps );
                          const ValueRef ta[] { b.iconst( Type::i64, 10 ) };
                          const ValueRef ea[] { b.iconst( Type::i64, 20 ) };
                          b.brif( b.iconst( Type::i8, cond ), t, ta, e, ea );
                          b.switch_to_block( t );
                          b.ret( b.iadd( b.block_params( t )[ 0 ], b.iconst( Type::i64, 1 ) ) );
                          b.switch_to_block( e );
                          b.ret( b.iadd( b.block_params( e )[ 0 ], b.iconst( Type::i64, 2 ) ) );
                      } );
        CHECK( fn.blocks.size( ) == 2 );
        CHECK( fn.insts[ fn.blocks[ 0 ].insts_offset + fn.blocks[ 0 ].insts_count - 1 ].op == ir::IROp::br );
        CHECK( fn.insts[ fn.blocks[ 0 ].insts_offset + fn.blocks[ 0 ].insts_count - 1 ].ops_count == 1 );
    }
}

TEST_CASE( "constant br_table becomes a jump to its target", "[opt][fold]" )
{
    for ( const auto [ index, expect ] : { std::pair< uint64_t, uint64_t > { 1, 11 }, { 7, 12 } } )
    {
        ir::IRModule m;
        auto&        fn = *m.get( m.declare( "f", Type::i64 ) );
        build_folded( fn, { },
                      [ & ]( ir::IRBuilder& b )
                      {
                          const ir::BlockRef ts[] { b.add_block( ), b.add_block( ) };
                          const auto         d = b.add_block( );
                          b.br_table( b.iconst( Type::i32, index ), d, ts );
                          for ( uint64_t k { }; const auto blk : { ts[ 0 ], ts[ 1 ], d } )
                          {
                              b.switch_to_block( blk );
                              b.ret( b.iconst( Type::i64, 10 + k++ ) );
                          }
                      } );
        CHECK( fn.blocks.size( ) == 2 );
        CHECK( returned_const( fn ) == expect );
    }
}

TEST_CASE( "a trap whose condition never fires is removed", "[opt][fold]" )
{
    for ( const auto [ op, removed ] : { std::pair { ir::IROp::trapz, true }, { ir::IROp::trapnz, false } } )
    {
        ir::IRModule m;
        auto&        fn = *m.get( m.declare( "f", Type::i64 ) );
        build_folded( fn, { },
                      [ & ]( ir::IRBuilder& b )
                      {
                          const auto c = b.iconst( Type::i64, 1 );
                          if ( op == ir::IROp::trapz ) b.trapz( c, ir::TrapCode::user );
                          else b.trapnz( c, ir::TrapCode::user );
                          b.ret( c );
                      } );
        CHECK( std::ranges::none_of( fn.insts, [ & ]( const ir::IRInst& in ) { return in.op == op; } ) == removed );
    }
}

TEST_CASE( "jit returns the folded constant", "[opt][fold]" )
{
    Jit        j { jit::JITBuilder { isa::lookup_host( opt_flags( ) ) } };
    const auto id = j.define( "foo", Type::i64, { },
                              []( ir::IRBuilder& b, const Args& )
                              { b.ret( b.iadd( b.iconst( Type::i64, 69 ), b.iconst( Type::i64, 92 ) ) ); } );
    j.finalise( );
    CHECK( j.get< int64_t( ) >( id )( ) == 161 );
    CHECK( returned_const( *j.irm.get( ir::FunctionRef { 0 } ) ) == 161 );
}