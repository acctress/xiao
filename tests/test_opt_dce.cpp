#include "support.hpp"

#include <xiao/opt/pipeline.hpp>

using namespace xt;

namespace
{
    constexpr opt::Pass dce_only[] { { "dead code elimination", opt::eliminate_dead_code } };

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
        return fn;
    }

    std::vector< ir::IROp > ops_of( const ir::IRFunction& fn )
    {
        std::vector< ir::IROp > out;
        for ( const auto& in : fn.insts ) out.push_back( in.op );
        return out;
    }
}

TEST_CASE( "dce removes an unused chain in one run", "[opt][dce]" )
{
    ir::IRModule m;
    auto&        fn = build( m, { Type::i64 },
                             []( ir::IRBuilder& b )
                             {
                          const auto a   = b.iconst( Type::i64, 3 );
                          const auto sum = b.iadd( a, b.param( 0 ) );
                          [[maybe_unused]] const auto product = b.imul( sum, sum );
                          b.ret( b.param( 0 ) );
                      } );
    REQUIRE( opt::run_passes( fn, dce_only, true ).has_value( ) );
    CHECK( ops_of( fn ) == std::vector { ir::IROp::ret } );
}

TEST_CASE( "dce keeps instructions that can trap or touch memory", "[opt][dce]" )
{
    ir::IRModule m;
    auto&        fn = build( m, { Type::i64, Type::i64, Type::ptr },
                             []( ir::IRBuilder& b )
                             {
                          [[maybe_unused]] const auto q = b.idiv( b.param( 0 ), b.param( 1 ) );
                          [[maybe_unused]] const auto r = b.urem( b.param( 0 ), b.param( 1 ) );
                          [[maybe_unused]] const auto l = b.load( Type::i64, b.param( 2 ) );
                          b.store( b.param( 0 ), b.param( 2 ) );
                          b.ret( b.param( 0 ) );
                      } );
    REQUIRE( opt::run_passes( fn, dce_only, true ).has_value( ) );
    CHECK( ops_of( fn ) == std::vector { ir::IROp::idiv, ir::IROp::urem, ir::IROp::load, ir::IROp::store, ir::IROp::ret } );
}

TEST_CASE( "dce keeps values passed as branch arguments", "[opt][dce]" )
{
    ir::IRModule m;
    auto&        fn = build( m, { Type::i64 },
                             []( ir::IRBuilder& b )
                             {
                          const Type     ps[] { Type::i64 };
                          const auto     exit = b.add_block( ps );
                          const ValueRef args[] { b.iadd( b.param( 0 ), b.param( 0 ) ) };
                          b.br( exit, args );
                          b.switch_to_block( exit );
                          b.ret( b.block_params( exit )[ 0 ] );
                      } );
    REQUIRE( opt::run_passes( fn, dce_only, true ).has_value( ) );
    CHECK( ops_of( fn ) == std::vector { ir::IROp::iadd, ir::IROp::br, ir::IROp::ret } );
}

TEST_CASE( "dce removes what folding leaves behind", "[opt][dce]" )
{
    ir::IRModule m;
    auto&        fn = build( m, { Type::i64 },
                             []( ir::IRBuilder& b )
                             {
                          const auto unit   = b.iadd( b.iconst( Type::i64, 20 ), b.iconst( Type::i64, 5 ) );
                          const auto fee    = b.imul( unit, b.iconst( Type::i64, 0 ) );
                          const auto base   = b.imul( b.param( 0 ), unit );
                          const auto total  = b.iadd( base, fee );
                          b.ret( b.imul( total, b.iconst( Type::i64, 1 ) ) );
                      } );
    REQUIRE( opt::optimise( fn, opt_flags( ) ).has_value( ) );
    CHECK( ops_of( fn ) == std::vector { ir::IROp::iconst, ir::IROp::imul, ir::IROp::ret } );
}
