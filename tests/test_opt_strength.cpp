#include "support.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <xiao/opt/pipeline.hpp>

using namespace xt;

namespace
{
    constexpr opt::Pass strength_only[] {
        { "strength reduction", opt::reduce_strength }
    };

    std::size_t count( const ir::IRFunction& fn, const ir::IROp op )
    { return static_cast< std::size_t >( std::ranges::count( fn.insts, op, &ir::IRInst::op ) ); }

    ir::IRFunction& build( ir::IRModule& m, const Type ty, const ir::IROp op, const uint64_t k )
    {
        auto& fn = *m.get( m.declare( "f", ty, { ty } ) );
        {
            ir::IRBuilder b { fn };
            const Type    params[] { ty };
            b.switch_to_block( b.add_block( params ) );
            const auto x = b.param( 0 );
            const auto c = b.iconst( ty, k );
            switch ( op )
            {
                case ir::IROp::imul: b.ret( b.imul( c, x ) ); break;
                case ir::IROp::udiv: b.ret( b.udiv( x, c ) ); break;
                case ir::IROp::urem: b.ret( b.urem( x, c ) ); break;
                case ir::IROp::idiv: b.ret( b.idiv( x, c ) ); break;
                default: b.ret( b.srem( x, c ) ); break;
            }
            b.finalise( );
        }
        REQUIRE( opt::run_passes( fn, strength_only, true ).has_value( ) );
        return fn;
    }

    template < typename T >
    void check_all( const Type ty, const ir::IROp op )
    {
        using U          = std::make_unsigned_t< T >;
        constexpr auto w = static_cast< int >( sizeof( T ) * 8 );
        const bool     s = op == ir::IROp::idiv || op == ir::IROp::srem;

        for ( int shift { 0 }; shift < w; ++shift )
        {
            const auto d = static_cast< U >( U { 1 } << shift );
            Jit        j { jit::JITBuilder { isa::lookup_host( opt_flags( ) ) } };
            const auto id = j.define( "f", ty, { ty },
                                      [ & ]( ir::IRBuilder& b, const Args& a )
                                      {
                                          const auto c = b.iconst( ty, d );
                                          switch ( op )
                                          {
                                              case ir::IROp::imul: b.ret( b.imul( a[ 0 ], c ) ); break;
                                              case ir::IROp::udiv: b.ret( b.udiv( a[ 0 ], c ) ); break;
                                              case ir::IROp::urem: b.ret( b.urem( a[ 0 ], c ) ); break;
                                              case ir::IROp::idiv: b.ret( b.idiv( a[ 0 ], c ) ); break;
                                              default: b.ret( b.srem( a[ 0 ], c ) ); break;
                                          }
                                      } );
            j.finalise( );
            const auto f = j.get< T( T ) >( id );

            std::vector< U > inputs;
            for ( int p { 0 }; p < w; ++p )
                for ( const int by : { -1, 0, 1 } )
                {
                    const auto v = static_cast< U >( ( uint64_t { 1 } << p ) + static_cast< uint64_t >( int64_t { by } ) );
                    inputs.push_back( v );
                    inputs.push_back( static_cast< U >( uint64_t { 0 } - v ) );
                }

            for ( const auto u : inputs )
            {
                const auto x = static_cast< T >( u ), sd = static_cast< T >( d );
                T          want { };
                switch ( op )
                {
                    case ir::IROp::imul: want = static_cast< T >( static_cast< U >( uint64_t { u } * d ) ); break;
                    case ir::IROp::udiv: want = static_cast< T >( u / d ); break;
                    case ir::IROp::urem: want = static_cast< T >( u % d ); break;
                    case ir::IROp::idiv: want = static_cast< T >( x / sd ); break;
                    default: want = static_cast< T >( x % sd ); break;
                }
                INFO( "signed " << s << " width " << w << " shift " << shift << " input " << int64_t { x } );
                REQUIRE( f( x ) == want );
            }
        }
    }
}

TEST_CASE( "strength reduction rewrites powers of two", "[opt][strength]" )
{
    ir::IRModule m;
    const auto&  mul = build( m, Type::i64, ir::IROp::imul, 8 );
    CHECK( count( mul, ir::IROp::imul ) == 0 );
    CHECK( count( mul, ir::IROp::ishl ) == 1 );

    const auto& div = build( m, Type::i32, ir::IROp::udiv, 16 );
    CHECK( count( div, ir::IROp::udiv ) == 0 );
    CHECK( count( div, ir::IROp::ushr ) == 1 );

    const auto& rem = build( m, Type::i32, ir::IROp::urem, 16 );
    CHECK( count( rem, ir::IROp::urem ) == 0 );
    CHECK( count( rem, ir::IROp::band ) == 1 );

    CHECK( count( build( m, Type::i64, ir::IROp::idiv, 4 ), ir::IROp::idiv ) == 0 );
    CHECK( count( build( m, Type::i64, ir::IROp::srem, 4 ), ir::IROp::srem ) == 0 );
}

TEST_CASE( "strength reduction leaves other constants alone", "[opt][strength]" )
{
    ir::IRModule m;
    CHECK( count( build( m, Type::i64, ir::IROp::imul, 6 ), ir::IROp::imul ) == 1 );
    CHECK( count( build( m, Type::i64, ir::IROp::udiv, 10 ), ir::IROp::udiv ) == 1 );
    CHECK( count( build( m, Type::i64, ir::IROp::udiv, 0 ), ir::IROp::udiv ) == 1 );
    CHECK( count( build( m, Type::i32, ir::IROp::idiv, 0x80000000 ), ir::IROp::idiv ) == 1 );
}

TEST_CASE( "jit agrees with strength reduction at every power of two", "[opt][strength]" )
{
    const auto op = GENERATE( ir::IROp::imul, ir::IROp::udiv, ir::IROp::urem, ir::IROp::idiv, ir::IROp::srem );
    check_all< int8_t >( Type::i8, op );
    check_all< int16_t >( Type::i16, op );
    check_all< int32_t >( Type::i32, op );
    check_all< int64_t >( Type::i64, op );
}