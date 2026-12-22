#include "support.hpp"

#include <xiao/opt/pipeline.hpp>

using namespace xt;

namespace
{
    constexpr opt::Pass loads_only[] {
        { "redundant load elimination", opt::eliminate_redundant_loads }
    };

    template < typename Body >
    std::size_t loads_left( Body&& body )
    {
        ir::IRModule m;
        auto&        fn = *m.get( m.declare( "f", Type::i64, { Type::ptr, Type::ptr } ) );
        {
            ir::IRBuilder b { fn };
            b.switch_to_block( b.add_block( { Type::ptr, Type::ptr } ) );
            body( b, b.param( 0 ), b.param( 1 ) );
            b.finalise( );
        }
        REQUIRE( opt::run_passes( fn, loads_only, true ).has_value( ) );
        return static_cast< std::size_t >( std::ranges::count( fn.insts, ir::IROp::load, &ir::IRInst::op ) );
    }
} // namespace

TEST_CASE( "a repeated load reuses the first", "[opt][loads]" )
{
    CHECK( loads_left(
               []( ir::IRBuilder& b, const ValueRef p, ValueRef )
               {
                   b.ret( b.iadd( b.load( Type::i64, p, 8 ), b.load( Type::i64, p, 8 ) ) );
               } )
           == 1 );
}

TEST_CASE( "a load after a store uses the stored value", "[opt][loads]" )
{
    CHECK( loads_left(
               []( ir::IRBuilder& b, const ValueRef p, ValueRef )
               {
                   b.store( b.iconst( Type::i64, 7 ), p );
                   b.ret( b.load( Type::i64, p ) );
               } )
           == 0 );
}

TEST_CASE( "a store forgets memory it may overwrite", "[opt][loads]" )
{
    const auto across = []( const int32_t offset, const bool other )
    {
        return loads_left(
            [ & ]( ir::IRBuilder& b, const ValueRef p, const ValueRef q )
            {
                const auto a = b.load( Type::i64, p, 8 );
                b.store( b.iconst( Type::i32, 7 ), other ? q : p, offset );
                b.ret( b.iadd( a, b.load( Type::i64, p, 8 ) ) );
            } );
    };
    CHECK( across( 4, false ) == 1 );
    CHECK( across( 16, false ) == 1 );
    CHECK( across( 5, false ) == 2 );
    CHECK( across( 8, false ) == 2 );
    CHECK( across( 15, false ) == 2 );
    CHECK( across( 100, true ) == 2 );
}

TEST_CASE( "a load of another type or block is kept", "[opt][loads]" )
{
    CHECK( loads_left(
               []( ir::IRBuilder& b, const ValueRef p, ValueRef )
               {
                   const auto wide = b.load( Type::i64, p );
                   b.ret( b.iadd( wide, b.uextend( Type::i64, b.load( Type::i32, p ) ) ) );
               } )
           == 2 );
    CHECK( loads_left(
               []( ir::IRBuilder& b, const ValueRef p, ValueRef )
               {
                   const auto next = b.add_block( );
                   const auto a    = b.load( Type::i64, p );
                   b.br( next );
                   b.switch_to_block( next );
                   b.ret( b.iadd( a, b.load( Type::i64, p ) ) );
               } )
           == 2 );
}

TEST_CASE( "a call forgets all memory", "[opt][loads]" )
{
    CHECK( loads_left(
               []( ir::IRBuilder& b, const ValueRef p, const ValueRef q )
               {
                   const auto a = b.load( Type::i64, p );
                   b.call_indirect( b.import_signature( std::span< const ir::AbiParam > { }, Type::unit, codegen::host_call_conv( ) ), q,
                                    { } );
                   b.ret( b.iadd( a, b.load( Type::i64, p ) ) );
               } )
           == 2 );
}

TEST_CASE( "jit agrees with load elimination when pointers alias", "[opt][loads]" )
{
    Jit        j { jit::JITBuilder { isa::lookup_host( opt_flags( ) ) } };
    const auto id = j.define( "f", Type::i64, { Type::ptr, Type::ptr },
                              []( ir::IRBuilder& b, const Args& a )
                              {
                                  const auto x = b.load( Type::i64, a[ 0 ] );
                                  b.store( b.iadd( x, b.iconst( Type::i64, 1 ) ), a[ 1 ] );
                                  const auto y = b.load( Type::i64, a[ 0 ] );
                                  b.ret( b.iadd( b.imul( x, b.iconst( Type::i64, 100 ) ), b.iadd( y, b.load( Type::i64, a[ 1 ] ) ) ) );
                              } );
    j.finalise( );
    const auto f = j.get< int64_t( int64_t*, int64_t* ) >( id );
    int64_t    p { 5 }, q { 9 };
    CHECK( f( &p, &q ) == 511 );
    CHECK( f( &p, &p ) == 512 );
}