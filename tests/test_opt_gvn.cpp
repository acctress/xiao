#include "support.hpp"

#include <xiao/opt/pipeline.hpp>

using namespace xt;

namespace
{
    constexpr opt::Pass gvn_only[] { { "global value numbering", opt::number_values } };

    template < typename Body >
    ir::IRFunction& build( ir::IRModule& m, const std::vector< Type >& params, Body&& body )
    {
        std::vector< ir::AbiParam > abi;
        for ( const auto t : params ) abi.emplace_back( t );
        auto& fn = *m.get( m.declare( "f", Type::i64, std::span< const ir::AbiParam > { abi } ) );
        {
            ir::IRBuilder b { fn };
            b.switch_to_block( b.add_block( std::span< const Type > { params } ) );
            body( b );
            b.finalise( );
        }
        REQUIRE( opt::run_passes( fn, gvn_only, true ).has_value( ) );
        return fn;
    }

    std::size_t count( const ir::IRFunction& fn, const ir::IROp op )
    { return static_cast< std::size_t >( std::ranges::count( fn.insts, op, &ir::IRInst::op ) ); }
}

TEST_CASE( "gvn merges a repeated computation", "[opt][gvn]" )
{
    ir::IRModule m;
    const auto&  fn = build( m, { Type::i64, Type::i64 },
                             []( ir::IRBuilder& b )
                             {
                                const auto a = b.iadd( b.param( 0 ), b.param( 1 ) );
                                const auto c = b.iadd( b.param( 0 ), b.param( 1 ) );
                                b.ret( b.imul( a, c ) );
                            } );
    CHECK( count( fn, ir::IROp::iadd ) == 1 );
    const auto& mul = fn.insts[ fn.insts.size( ) - 2 ];
    CHECK( fn.operands[ mul.ops_offset ] == fn.operands[ mul.ops_offset + 1 ] );
}

TEST_CASE( "gvn matches commutative operands in either order", "[opt][gvn]" )
{
    ir::IRModule m;
    const auto&  fn = build( m, { Type::i64, Type::i64 },
                             []( ir::IRBuilder& b )
                             {
                                const auto x   = b.param( 0 );
                                const auto y   = b.param( 1 );
                                const auto sum = b.imul( b.iadd( x, y ), b.iadd( y, x ) );
                                const auto dif = b.imul( b.isub( x, y ), b.isub( y, x ) );
                                const auto eq  = b.iadd( b.uextend( Type::i64, b.icmp( ir::ICmpCC::eq, x, y ) ),
                                                         b.uextend( Type::i64, b.icmp( ir::ICmpCC::eq, y, x ) ) );
                                const auto lt  = b.iadd( b.uextend( Type::i64, b.icmp( ir::ICmpCC::slt, x, y ) ),
                                                         b.uextend( Type::i64, b.icmp( ir::ICmpCC::slt, y, x ) ) );
                                b.ret( b.iadd( b.iadd( sum, dif ), b.iadd( eq, lt ) ) );
                            } );
    CHECK( count( fn, ir::IROp::isub ) == 2 );
    CHECK( count( fn, ir::IROp::icmp ) == 3 );
}

TEST_CASE( "gvn reuses a value from a dominating block only", "[opt][gvn]" )
{
    ir::IRModule m;
    const auto&  fn = build( m, { Type::i64, Type::i64 },
                             []( ir::IRBuilder& b )
                             {
                                const auto x    = b.param( 0 );
                                const auto y    = b.param( 1 );
                                const auto t    = b.add_block( );
                                const auto e    = b.add_block( );
                                const auto join = b.add_block( );
                                const auto head = b.imul( x, y );
                                b.brif( head, t, { }, e, { } );
                                b.switch_to_block( t );
                                [[maybe_unused]] const auto again = b.imul( x, y );
                                [[maybe_unused]] const auto left  = b.isub( x, y );
                                b.br( join );
                                b.switch_to_block( e );
                                [[maybe_unused]] const auto right = b.isub( x, y );
                                b.br( join );
                                b.switch_to_block( join );
                                b.ret( b.isub( x, y ) );
                            } );
    CHECK( count( fn, ir::IROp::imul ) == 1 );
    CHECK( count( fn, ir::IROp::isub ) == 3 );
}

TEST_CASE( "gvn never merges loads", "[opt][gvn]" )
{
    ir::IRModule m;
    const auto&  fn = build( m, { Type::ptr },
                             []( ir::IRBuilder& b )
                             {
                                const auto a = b.load( Type::i64, b.param( 0 ) );
                                b.store( b.iconst( Type::i64, 1 ), b.param( 0 ) );
                                const auto c = b.load( Type::i64, b.param( 0 ) );
                                b.ret( b.iadd( a, c ) );
                            } );
    CHECK( count( fn, ir::IROp::load ) == 2 );
}

TEST_CASE( "gvn merges constants only within a block", "[opt][gvn]" )
{
    ir::IRModule m;
    const auto&  fn = build( m, { Type::i64 },
                             []( ir::IRBuilder& b )
                             {
                                const auto next = b.add_block( );
                                const auto a    = b.iadd( b.param( 0 ), b.iconst( Type::i64, 5 ) );
                                const auto c    = b.iadd( a, b.iconst( Type::i64, 5 ) );
                                [[maybe_unused]] const auto narrow = b.iconst( Type::i32, 5 );
                                b.br( next );
                                b.switch_to_block( next );
                                b.ret( b.iadd( c, b.iconst( Type::i64, 5 ) ) );
                            } );
    CHECK( count( fn, ir::IROp::iconst ) == 3 );
}

TEST_CASE( "jit agrees with gvn on a diamond", "[opt][gvn]" )
{
    Jit        j { jit::JITBuilder { isa::lookup_host( opt_flags( ) ) } };
    const auto id = j.define( "f", Type::i64, { Type::i64, Type::i64 },
                              []( ir::IRBuilder& b, const Args& a )
                              {
                                  const auto t    = b.add_block( );
                                  const auto e    = b.add_block( );
                                  const Type ps[] { Type::i64 };
                                  const auto join = b.add_block( ps );
                                  const auto prod = b.imul( a[ 0 ], a[ 1 ] );
                                  b.brif( b.icmp( ir::ICmpCC::slt, a[ 0 ], a[ 1 ] ), t, { }, e, { } );
                                  b.switch_to_block( t );
                                  const ValueRef ta[] { b.iadd( b.imul( a[ 0 ], a[ 1 ] ), prod ) };
                                  b.br( join, ta );
                                  b.switch_to_block( e );
                                  const ValueRef ea[] { b.isub( b.imul( a[ 1 ], a[ 0 ] ), prod ) };
                                  b.br( join, ea );
                                  b.switch_to_block( join );
                                  b.ret( b.block_params( join )[ 0 ] );
                              } );
    j.finalise( );
    const auto f = j.get< int64_t( int64_t, int64_t ) >( id );
    CHECK( f( 3, 4 ) == 24 );
    CHECK( f( 5, 2 ) == 0 );
    CHECK( count( *j.irm.get( ir::FunctionRef { 0 } ), ir::IROp::imul ) == 1 );
}
