#include "support.hpp"

#include <xiao-frontend/builder.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <vector>

using namespace xt;
using frontend::FunctionBuilder;
using CC = ir::ICmpCC;

namespace
{
    template < typename F >
    const ir::IRFunction& function_of( const Compiled< F >& c )
    { return *c.jit->irm.get( ir::FunctionRef { 0 } ); }

    template < typename F >
    uint16_t params_of( const Compiled< F >& c, const uint32_t block )
    { return function_of( c ).blocks[ block ].params_count; }

    ir::BlockRef entry_block( FunctionBuilder& f, const std::vector< Type >& params )
    {
        const auto entry = f.add_block( params );
        f.switch_to_block( entry );
        f.seal_block( entry );
        return entry;
    }

    Compiled< int64_t( int64_t ) > sum_below( const bool seal_as_you_go )
    {
        return compile< int64_t( int64_t ) >( Type::i64, { Type::i64 },
                                              [ & ]( ir::IRBuilder& b )
                                              {
                                                  FunctionBuilder f { b };
                                                  const auto      entry = entry_block( f, { Type::i64 } );
                                                  const auto      header = f.add_block( );
                                                  const auto      body   = f.add_block( );
                                                  const auto      exit   = f.add_block( );
                                                  const auto      n      = f.declare_var( Type::i64 );
                                                  const auto      i      = f.declare_var( Type::i64 );
                                                  const auto      s      = f.declare_var( Type::i64 );

                                                  f.def_var( n, b.block_param( entry, 0 ) );
                                                  f.def_var( i, b.iconst( Type::i64, 0 ) );
                                                  f.def_var( s, b.iconst( Type::i64, 0 ) );
                                                  f.br( header );

                                                  f.switch_to_block( header );
                                                  const auto cond = b.icmp( CC::slt, f.use_var( i ), f.use_var( n ) );
                                                  f.brif( cond, body, { }, exit, { } );
                                                  if ( seal_as_you_go )
                                                  {
                                                      f.seal_block( body );
                                                      f.seal_block( exit );
                                                  }

                                                  f.switch_to_block( body );
                                                  f.def_var( s, b.iadd( f.use_var( s ), f.use_var( i ) ) );
                                                  f.def_var( i, b.iadd( f.use_var( i ), b.iconst( Type::i64, 1 ) ) );
                                                  f.br( header );
                                                  if ( seal_as_you_go ) f.seal_block( header );

                                                  f.switch_to_block( exit );
                                                  b.ret( f.use_var( s ) );
                                                  if ( !seal_as_you_go ) f.seal_all_blocks( );
                                              } );
    }
}

TEST_CASE( "frontend straight line needs no block params", "[frontend]" )
{
    const auto c = compile< int64_t( ) >( Type::i64, { },
                                          [ & ]( ir::IRBuilder& b )
                                          {
                                              FunctionBuilder f { b };
                                              entry_block( f, { } );
                                              const auto x = f.declare_var( Type::i64 );
                                              f.def_var( x, b.iconst( Type::i64, 1 ) );
                                              f.def_var( x, b.iadd( f.use_var( x ), b.iconst( Type::i64, 2 ) ) );
                                              b.ret( f.use_var( x ) );
                                          } );
    CHECK( c( ) == 3 );
    CHECK( params_of( c, 0 ) == 0 );
}

TEST_CASE( "frontend diamond merges with one param", "[frontend]" )
{
    const auto c = compile< int64_t( int64_t ) >( Type::i64, { Type::i64 },
                                                  [ & ]( ir::IRBuilder& b )
                                                  {
                                                      FunctionBuilder f { b };
                                                      const auto      entry  = entry_block( f, { Type::i64 } );
                                                      const auto      then_b = f.add_block( );
                                                      const auto      else_b = f.add_block( );
                                                      const auto      merge  = f.add_block( );
                                                      const auto      x      = f.declare_var( Type::i64 );

                                                      f.brif( b.block_param( entry, 0 ), then_b, { }, else_b, { } );
                                                      f.seal_block( then_b );
                                                      f.seal_block( else_b );

                                                      f.switch_to_block( then_b );
                                                      f.def_var( x, b.iconst( Type::i64, 1 ) );
                                                      f.br( merge );

                                                      f.switch_to_block( else_b );
                                                      f.def_var( x, b.iconst( Type::i64, 2 ) );
                                                      f.br( merge );
                                                      f.seal_block( merge );

                                                      f.switch_to_block( merge );
                                                      b.ret( f.use_var( x ) );
                                                  } );
    CHECK( c( 5 ) == 1 );
    CHECK( c( 0 ) == 2 );
    CHECK( params_of( c, 3 ) == 1 );
}

TEST_CASE( "frontend same value on both arms needs no param", "[frontend]" )
{
    const auto c = compile< int64_t( int64_t ) >( Type::i64, { Type::i64 },
                                                  [ & ]( ir::IRBuilder& b )
                                                  {
                                                      FunctionBuilder f { b };
                                                      const auto      entry  = entry_block( f, { Type::i64 } );
                                                      const auto      then_b = f.add_block( );
                                                      const auto      else_b = f.add_block( );
                                                      const auto      merge  = f.add_block( );
                                                      const auto      x      = f.declare_var( Type::i64 );

                                                      f.def_var( x, b.iconst( Type::i64, 5 ) );
                                                      f.brif( b.block_param( entry, 0 ), then_b, { }, else_b, { } );
                                                      f.seal_block( then_b );
                                                      f.seal_block( else_b );
                                                      f.switch_to_block( then_b );
                                                      f.br( merge );
                                                      f.switch_to_block( else_b );
                                                      f.br( merge );
                                                      f.seal_block( merge );
                                                      f.switch_to_block( merge );
                                                      b.ret( f.use_var( x ) );
                                                  } );
    CHECK( c( 1 ) == 5 );
    CHECK( c( 0 ) == 5 );
    CHECK( params_of( c, 3 ) == 0 );
}

TEST_CASE( "frontend loop places header params", "[frontend]" )
{
    const auto c = sum_below( true );
    CHECK( params_of( c, 1 ) == 2 );
    CHECK( params_of( c, 2 ) == 0 );
    CHECK( params_of( c, 3 ) == 0 );
    for ( int64_t n = -3; n <= 50; ++n ) CHECK( c( n ) == ( n > 0 ? n * ( n - 1 ) / 2 : 0 ) );
}

TEST_CASE( "frontend seal_all_blocks is correct but may keep extra params", "[frontend]" )
{
    const auto eager = sum_below( true );
    const auto lazy  = sum_below( false );
    const auto& a    = function_of( eager );
    const auto& b    = function_of( lazy );
    REQUIRE( a.blocks.size( ) == b.blocks.size( ) );
    for ( std::size_t k = 0; k < a.blocks.size( ); ++k ) CHECK( a.blocks[ k ].params_count <= b.blocks[ k ].params_count );
    CHECK( params_of( lazy, 1 ) == 3 );
    for ( int64_t n = -3; n <= 50; ++n ) CHECK( lazy( n ) == eager( n ) );
}

TEST_CASE( "frontend nested loops", "[frontend]" )
{
    const auto c = compile< int64_t( int64_t ) >(
        Type::i64, { Type::i64 },
        [ & ]( ir::IRBuilder& b )
        {
            FunctionBuilder f { b };
            const auto      entry  = entry_block( f, { Type::i64 } );
            const auto      outer  = f.add_block( );
            const auto      inner  = f.add_block( );
            const auto      body   = f.add_block( );
            const auto      latch  = f.add_block( );
            const auto      exit   = f.add_block( );
            const auto      n      = f.declare_var( Type::i64 );
            const auto      i      = f.declare_var( Type::i64 );
            const auto      j      = f.declare_var( Type::i64 );
            const auto      s      = f.declare_var( Type::i64 );
            const auto      one    = [ & ] { return b.iconst( Type::i64, 1 ); };

            f.def_var( n, b.block_param( entry, 0 ) );
            f.def_var( i, b.iconst( Type::i64, 0 ) );
            f.def_var( s, b.iconst( Type::i64, 0 ) );
            f.br( outer );

            f.switch_to_block( outer );
            f.def_var( j, b.iconst( Type::i64, 0 ) );
            f.brif( b.icmp( CC::slt, f.use_var( i ), f.use_var( n ) ), inner, { }, exit, { } );
            f.seal_block( exit );

            f.switch_to_block( inner );
            f.brif( b.icmp( CC::slt, f.use_var( j ), f.use_var( i ) ), body, { }, latch, { } );
            f.seal_block( body );
            f.seal_block( latch );

            f.switch_to_block( body );
            f.def_var( s, b.iadd( f.use_var( s ), b.imul( f.use_var( i ), f.use_var( j ) ) ) );
            f.def_var( j, b.iadd( f.use_var( j ), one( ) ) );
            f.br( inner );
            f.seal_block( inner );

            f.switch_to_block( latch );
            f.def_var( i, b.iadd( f.use_var( i ), one( ) ) );
            f.br( outer );
            f.seal_block( outer );

            f.switch_to_block( exit );
            b.ret( f.use_var( s ) );
        } );

    for ( int64_t n = 0; n <= 20; ++n )
    {
        int64_t s = 0;
        for ( int64_t i = 0; i < n; ++i )
            for ( int64_t j = 0; j < i; ++j ) s += i * j;
        CHECK( c( n ) == s );
    }
}

TEST_CASE( "frontend use before seal keeps or removes the param", "[frontend]" )
{
    const auto c = compile< int64_t( int64_t ) >( Type::i64, { Type::i64 },
                                                  [ & ]( ir::IRBuilder& b )
                                                  {
                                                      FunctionBuilder f { b };
                                                      const auto      entry  = entry_block( f, { Type::i64 } );
                                                      const auto      header = f.add_block( );
                                                      const auto      body   = f.add_block( );
                                                      const auto      exit   = f.add_block( );
                                                      const auto      k      = f.declare_var( Type::i64 );
                                                      const auto      i      = f.declare_var( Type::i64 );

                                                      f.def_var( k, b.iconst( Type::i64, 3 ) );
                                                      f.def_var( i, b.block_param( entry, 0 ) );
                                                      f.br( header );

                                                      f.switch_to_block( header );
                                                      const auto kv = f.use_var( k );
                                                      f.brif( b.icmp( CC::slt, f.use_var( i ), b.iconst( Type::i64, 100 ) ), body, { }, exit,
                                                              { } );
                                                      f.seal_block( body );
                                                      f.seal_block( exit );

                                                      f.switch_to_block( body );
                                                      f.def_var( i, b.iadd( f.use_var( i ), kv ) );
                                                      f.br( header );
                                                      f.seal_block( header );

                                                      f.switch_to_block( exit );
                                                      b.ret( b.iadd( f.use_var( i ), f.use_var( k ) ) );
                                                  } );
    CHECK( params_of( c, 1 ) == 1 );
    CHECK( c( 0 ) == 102 + 3 );
    CHECK( c( 200 ) == 203 );
}

TEST_CASE( "frontend unreachable block keeps its param", "[frontend]" )
{
    const auto c = compile< int64_t( ) >( Type::i64, { },
                                          [ & ]( ir::IRBuilder& b )
                                          {
                                              FunctionBuilder f { b };
                                              entry_block( f, { } );
                                              const auto dead = f.add_block( );
                                              const auto x    = f.declare_var( Type::i64 );
                                              f.def_var( x, b.iconst( Type::i64, 7 ) );
                                              b.ret( f.use_var( x ) );

                                              f.seal_block( dead );
                                              f.switch_to_block( dead );
                                              b.ret( f.use_var( x ) );
                                          } );
    CHECK( c( ) == 7 );
    CHECK( params_of( c, 1 ) == 1 );
}

TEST_CASE( "frontend brif with both edges to one block fills both", "[frontend]" )
{
    const auto c = compile< int64_t( int64_t ) >( Type::i64, { Type::i64 },
                                                  [ & ]( ir::IRBuilder& b )
                                                  {
                                                      FunctionBuilder f { b };
                                                      const auto      entry = entry_block( f, { Type::i64 } );
                                                      const auto      other = f.add_block( );
                                                      const auto      merge = f.add_block( );
                                                      const auto      x     = f.declare_var( Type::i64 );
                                                      const auto      a     = b.block_param( entry, 0 );

                                                      f.def_var( x, b.iconst( Type::i64, 1 ) );
                                                      f.brif( b.icmp( CC::sgt, a, b.iconst( Type::i64, 10 ) ), merge, { }, other, { } );
                                                      f.seal_block( other );

                                                      f.switch_to_block( other );
                                                      f.def_var( x, b.iconst( Type::i64, 2 ) );
                                                      f.brif( a, merge, { }, merge, { } );
                                                      f.seal_block( merge );

                                                      f.switch_to_block( merge );
                                                      b.ret( f.use_var( x ) );
                                                  } );
    CHECK( params_of( c, 2 ) == 1 );
    const auto& fn    = function_of( c );
    const auto& other = fn.blocks[ 1 ];
    const auto  args  = ir::branch_args( fn, other, fn.insts[ other.insts_offset + other.insts_count - 1 ] );
    CHECK( args.then_args.size( ) == 1 );
    CHECK( args.else_args.size( ) == 1 );
    CHECK( c( 11 ) == 1 );
    CHECK( c( 3 ) == 2 );
    CHECK( c( 0 ) == 2 );
}

TEST_CASE( "frontend long chain does not recurse", "[frontend]" )
{
    for ( const bool seal_as_you_go : { true, false } )
    {
        constexpr uint32_t blocks = 10'000;
        ir::IRModule       irm;
        auto&              fn = *irm.get( irm.declare( "chain", Type::i64, { Type::i64 } ) );
        ir::IRBuilder      b { fn };
        FunctionBuilder f { b };
        const auto      entry = entry_block( f, { Type::i64 } );
        const auto      x     = f.declare_var( Type::i64 );
        f.def_var( x, b.block_param( entry, 0 ) );

        auto prev = entry;
        for ( uint32_t k = 0; k < blocks; ++k )
        {
            const auto next = f.add_block( );
            f.br( next );
            if ( seal_as_you_go ) f.seal_block( next );
            f.switch_to_block( next );
            prev = next;
        }
        const auto v = f.use_var( x );
        b.ret( v );
        if ( !seal_as_you_go ) f.seal_all_blocks( );
        b.finalise( );

        CAPTURE( seal_as_you_go );
        CHECK( b.resolve_aliases( v ) == b.block_param( entry, 0 ) );
        uint32_t params = 0;
        for ( const auto& blk : fn.blocks ) params += blk.params_count;
        CHECK( params == 1 );
        for ( const auto& e : verify( fn ) ) UNSCOPED_INFO( e );
        CHECK( verify( fn ).empty( ) );
        CHECK( prev.id == blocks );
    }
}
