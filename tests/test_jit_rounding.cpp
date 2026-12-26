#include "reader_support.hpp"

#include <xiao/opt/pipeline.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <vector>

using namespace xt;

namespace
{
    using Build = ValueRef ( ir::IRBuilder::* )( ValueRef );

    struct RoundOp
    {
        const char* name;
        Build       build;
        double ( *ref64 )( double );
        float ( *ref32 )( float );
    };

    const RoundOp round_ops[] {
        { "ceil", &ir::IRBuilder::ceil, []( double x ) { return std::ceil( x ); }, []( float x ) { return std::ceil( x ); } },
        { "floor", &ir::IRBuilder::floor, []( double x ) { return std::floor( x ); }, []( float x ) { return std::floor( x ); } },
        { "trunc", &ir::IRBuilder::trunc, []( double x ) { return std::trunc( x ); }, []( float x ) { return std::trunc( x ); } },
        { "nearest", &ir::IRBuilder::nearest, []( double x ) { return std::nearbyint( x ); }, []( float x ) { return std::nearbyint( x ); } },
    };

    std::vector< codegen::Flags > flag_sets( )
    {
        std::vector< codegen::Flags > sets { codegen::Flags { } };
        if ( isa::host_flags( ).has_sse41 ) sets.push_back( codegen::Flags { .has_sse41 = true } );
        return sets;
    }

    template < typename F >
    std::vector< F > inputs( )
    {
        using L = std::numeric_limits< F >;
        std::vector< F > out { F { 0 }, L::denorm_min( ), L::min( ), L::max( ), L::infinity( ), L::quiet_NaN( ), L::signaling_NaN( ) };
        for ( int p { -3 }; p < 66; ++p )
        {
            const auto at = std::ldexp( F { 1 }, p );
            for ( const auto v : { at, at + F { 0.5 }, at - F { 0.5 }, at + F { 1.5 }, std::nextafter( at, F { 0 } ), std::nextafter( at, L::max( ) ) } )
                out.push_back( v );
        }
        std::mt19937_64 rng { 0x0F10A7 };
        for ( int i { 0 }; i < 200; ++i )
        {
            const auto bits = rng( );
            out.push_back( sizeof( F ) == 8 ? static_cast< F >( std::bit_cast< double >( bits ) )
                                            : static_cast< F >( std::bit_cast< float >( static_cast< uint32_t >( bits ) ) ) );
            out.push_back( static_cast< F >( static_cast< double >( static_cast< int64_t >( bits ) >> ( i % 60 ) ) / 4.0 ) );
        }
        const auto positive = out.size( );
        for ( std::size_t i { 0 }; i < positive; ++i ) out.push_back( std::copysign( out[ i ], std::signbit( out[ i ] ) ? F { 1 } : F { -1 } ) );
        return out;
    }

    template < typename F >
    void check_rounding( const Type ty, const codegen::Flags& flags )
    {
        for ( const auto& op : round_ops )
        {
            Jit        j { jit::JITBuilder { isa::lookup_host( flags ) } };
            const auto id = j.define( "f", ty, { ty }, [ & ]( ir::IRBuilder& b, const Args& a ) { b.ret( ( b.*op.build )( a[ 0 ] ) ); } );
            j.finalise( );
            const auto f = j.get< F( F ) >( id );

            for ( const auto x : inputs< F >( ) )
            {
                F want;
                if constexpr ( sizeof( F ) == 8 ) want = op.ref64( x );
                else
                    want = op.ref32( x );
                const auto got = f( x );
                INFO( op.name << " sse4.1 " << flags.has_sse41 << " bits " << float_bits( x ) << " value " << x );
                if ( std::isnan( x ) )
                {
                    const auto quiet = uint64_t { 1 } << ( std::numeric_limits< F >::digits - 2 );
                    REQUIRE( float_bits( got ) == ( float_bits( x ) | quiet ) );
                }
                else
                    REQUIRE( float_bits( got ) == float_bits( want ) );
            }
        }
    }

    template < typename F >
    void check_copysign( const Type ty )
    {
        Jit        j;
        const auto id
            = j.define( "f", ty, { ty, ty }, [ & ]( ir::IRBuilder& b, const Args& a ) { b.ret( b.fcopysign( a[ 0 ], a[ 1 ] ) ); } );
        j.finalise( );
        const auto f = j.get< F( F, F ) >( id );
        for ( const auto x : inputs< F >( ) )
            for ( const auto s : { F { 1 }, F { -1 }, F { 0 }, -F { 0 }, std::numeric_limits< F >::quiet_NaN( ), -std::numeric_limits< F >::quiet_NaN( ) } )
                REQUIRE( float_bits( f( x, s ) ) == float_bits( std::copysign( x, s ) ) );
    }
} // namespace

TEST_CASE( "rounding matches the C library with and without SSE4.1", "[jit][float][rounding]" )
{
    for ( const auto& flags : flag_sets( ) )
    {
        check_rounding< double >( Type::f64, flags );
        check_rounding< float >( Type::f32, flags );
    }
}

TEST_CASE( "rounding uses roundss and roundsd only with SSE4.1", "[jit][float][rounding]" )
{
    const auto uses_round = []( auto isa, const Type ty )
    {
        Jit j { jit::JITBuilder { std::move( isa ) } };
        ( void ) j.define( "f", ty, { ty }, [ & ]( ir::IRBuilder& b, const Args& a ) { b.ret( b.floor( a[ 0 ] ) ); } );
        const std::array< uint8_t, 3 > opcode { 0x0F, 0x3A, static_cast< uint8_t >( ty == Type::f64 ? 0x0B : 0x0A ) };
        return !std::ranges::search( j.last_code.code, opcode ).empty( );
    };
    for ( const auto ty : { Type::f32, Type::f64 } )
    {
        CHECK( uses_round( isa::lookup_host( codegen::Flags { .has_sse41 = true } ), ty ) );
        CHECK_FALSE( uses_round( isa::lookup_host( codegen::Flags { } ), ty ) );
        CHECK_FALSE( uses_round( isa::lookup_host( ), ty ) );
    }
}

TEST_CASE( "nearest rounds halves to even and small negatives keep their sign", "[jit][float][rounding]" )
{
    struct Row
    {
        double x, ceil, floor, trunc, nearest;
    };

    const Row rows[] {
        {  0.5,  1.0,  0.0,  0.0,  0.0 },
        {  1.5,  2.0,  1.0,  1.0,  2.0 },
        {  2.5,  3.0,  2.0,  2.0,  2.0 },
        { -0.5, -0.0, -1.0, -0.0, -0.0 },
        { -1.5, -1.0, -2.0, -1.0, -2.0 },
        { -2.5, -2.0, -3.0, -2.0, -2.0 },
    };

    for ( const auto& flags : flag_sets( ) )
        for ( std::size_t k { 0 }; k < std::size( round_ops ); ++k )
        {
            Jit        j { jit::JITBuilder { isa::lookup_host( flags ) } };
            const auto id = j.define( "f", Type::f64, { Type::f64 },
                                      [ & ]( ir::IRBuilder& b, const Args& a ) { b.ret( ( b.*round_ops[ k ].build )( a[ 0 ] ) ); } );
            j.finalise( );
            const auto f = j.get< double( double ) >( id );
            for ( const auto& row : rows )
            {
                const double want[] { row.ceil, row.floor, row.trunc, row.nearest };
                INFO( round_ops[ k ].name << " sse4.1 " << flags.has_sse41 << " value " << row.x );
                CHECK( float_bits( f( row.x ) ) == float_bits( want[ k ] ) );
            }
        }
}

TEST_CASE( "the optimiser removes, merges and hoists rounding and fcopysign", "[opt][rounding]" )
{
    using enum ir::IROp;
    for ( const auto op : { ceil, floor, trunc, nearest, fcopysign } )
    {
        ir::IRModule m;
        auto&        fn = *m.get( m.declare( "f", Type::f64, { Type::i64, Type::f64, Type::f64 } ) );
        {
            ir::IRBuilder b { fn };
            const auto    entry = b.add_block( { Type::i64, Type::f64, Type::f64 } );
            const auto    loop  = b.add_block( { Type::i64, Type::f64 } );
            const auto    exit  = b.add_block( );
            const auto    emit  = [ & ]( const ValueRef x, const ValueRef y )
            {
                switch ( op )
                {
                    case ceil: return b.ceil( x );
                    case floor: return b.floor( x );
                    case trunc: return b.trunc( x );
                    case nearest: return b.nearest( x );
                    default: return b.fcopysign( x, y );
                }
            };
            b.switch_to_block( entry );
            const auto     n = b.param( 0 ), x = b.param( 1 ), y = b.param( 2 );
            const ValueRef start[] { n, x };
            b.br( loop, start );
            b.switch_to_block( loop );
            const auto i = b.block_params( loop )[ 0 ], sum = b.block_params( loop )[ 1 ];
            ( void ) emit( sum, y );
            const auto     twice = b.fadd( emit( x, y ), emit( x, y ) );
            const ValueRef next[] { b.isub( i, b.iconst( Type::i64, 1 ) ), b.fadd( sum, twice ) };
            b.brif( b.icmp( ir::ICmpCC::ne, next[ 0 ], b.iconst( Type::i64, 0 ) ), loop, next, exit, { } );
            b.switch_to_block( exit );
            b.ret( next[ 1 ] );
            b.finalise( );
        }
        REQUIRE( opt::optimise( fn, opt_flags( ) ).has_value( ) );

        const auto count = [ & ]( const uint32_t block )
        {
            const auto& b = fn.blocks[ block ];
            return std::ranges::count( fn.insts.subspan( b.insts_offset, b.insts_count ), op, &ir::IRInst::op );
        };
        INFO( std::format( "{}", op ) );
        CHECK( count( 0 ) == 1 );
        CHECK( count( 1 ) == 0 );
    }
}

TEST_CASE( "fcopysign takes the magnitude of one value and the sign of the other", "[jit][float][rounding]" )
{
    check_copysign< double >( Type::f64 );
    check_copysign< float >( Type::f32 );
}

TEST_CASE( "rounding and fcopysign survive the text form", "[ir][reader][rounding]" )
{
    ir::IRModule m;
    auto&        fn = *m.get( m.declare( "f", Type::f64, { Type::f64, Type::f64 } ) );
    {
        ir::IRBuilder b { fn };
        b.switch_to_block( b.add_block( { Type::f64, Type::f64 } ) );
        b.ret( b.fcopysign( b.ceil( b.floor( b.trunc( b.nearest( b.param( 0 ) ) ) ) ), b.param( 1 ) ) );
        b.finalise( );
    }
    REQUIRE( verify( fn ).empty( ) );
    const auto text = print( m );
    for ( const auto* line : { "= nearest %v0\n", "= trunc %v2\n", "= floor %v3\n", "= ceil %v4\n", "= fcopysign %v5, %v1\n" } )
        CHECK( text.contains( line ) );
    check_round_trip( text );
}

TEST_CASE( "the verifier rejects rounding an integer and mixed fcopysign types", "[ir][verifier][rounding]" )
{
    ir::IRModule m;
    auto&        fn = *m.get( m.declare( "f", Type::unit, { Type::i64, Type::f64, Type::f32 } ) );
    {
        ir::IRBuilder b { fn };
        b.switch_to_block( b.add_block( { Type::i64, Type::f64, Type::f32 } ) );
        ( void ) b.floor( b.param( 0 ) );
        ( void ) b.fcopysign( b.param( 1 ), b.param( 2 ) );
        b.ret( );
        b.finalise( );
    }
    CHECK( verify( fn ).size( ) == 2 );
}
