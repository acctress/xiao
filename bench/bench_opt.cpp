#include "support.hpp"

#include <catch2/benchmark/catch_benchmark.hpp>

using namespace xt;

namespace
{
    const std::vector two_i64 { ir::AbiParam { Type::i64 }, ir::AbiParam { Type::i64 } };

    void redundant_loop( ir::IRBuilder& b, const Args& a )
    {
        constexpr Type carried[] { Type::i64, Type::i64 };
        constexpr Type result[] { Type::i64 };
        const auto     header = b.add_block( carried );
        const auto     body   = b.add_block( );
        const auto     exit   = b.add_block( result );

        const ValueRef start[] { b.iconst( Type::i64, 0 ), b.iconst( Type::i64, 0 ) };
        b.br( header, start );

        b.switch_to_block( header );
        const auto     i   = b.block_params( header )[ 0 ];
        const auto     acc = b.block_params( header )[ 1 ];
        const ValueRef done[] { acc };
        b.brif( b.icmp( ir::ICmpCC::slt, i, a[ 0 ] ), body, { }, exit, done );

        b.switch_to_block( body );
        const auto     unit  = b.iadd( b.iconst( Type::i64, 20 ), b.iconst( Type::i64, 5 ) );
        const auto     fee   = b.imul( unit, b.iconst( Type::i64, 0 ) );
        const auto     first = b.imul( b.bxor( i, a[ 1 ] ), unit );
        const auto     again = b.imul( b.bxor( i, a[ 1 ] ), unit );
        const auto     total = b.imul( b.iadd( b.iadd( first, again ), fee ), b.iconst( Type::i64, 1 ) );
        const ValueRef next[] { b.iadd( i, b.iconst( Type::i64, 1 ) ), b.iadd( acc, total ) };
        b.br( header, next );

        b.switch_to_block( exit );
        b.ret( b.block_params( exit )[ 0 ] );
    }

    void plain_loop( ir::IRBuilder& b, const Args& a )
    {
        const Type carried[] { Type::i64, Type::i64 };
        const Type result[] { Type::i64 };
        const auto header = b.add_block( carried );
        const auto body   = b.add_block( );
        const auto exit   = b.add_block( result );

        const ValueRef start[] { b.iconst( Type::i64, 0 ), a[ 1 ] };
        b.br( header, start );

        b.switch_to_block( header );
        const auto     i   = b.block_params( header )[ 0 ];
        const auto     acc = b.block_params( header )[ 1 ];
        const ValueRef done[] { acc };
        b.brif( b.icmp( ir::ICmpCC::slt, i, a[ 0 ] ), body, { }, exit, done );

        b.switch_to_block( body );
        const ValueRef next[] { b.iadd( i, b.iconst( Type::i64, 1 ) ), b.bxor( b.imul( acc, i ), b.ushr( acc, i ) ) };
        b.br( header, next );

        b.switch_to_block( exit );
        b.ret( b.block_params( exit )[ 0 ] );
    }

    void straight_line( ir::IRBuilder& b, const Args& a )
    {
        auto x = a[ 0 ];
        for ( uint64_t k { }; k < 400; ++k )
        {
            const auto                  scaled = b.imul( b.iconst( Type::i64, k % 7 ), b.iconst( Type::i64, 3 ) );
            const auto                  s      = b.iadd( x, scaled );
            const auto                  t      = b.iadd( x, b.imul( b.iconst( Type::i64, k % 7 ), b.iconst( Type::i64, 3 ) ) );
            [[maybe_unused]] const auto unused = b.isub( a[ 1 ], s );
            x                                  = b.bxor( s, b.imul( t, a[ 1 ] ) );
        }
        b.ret( x );
    }

    template < typename Body >
    auto jit_at( const codegen::OptLevel level, Body body )
    {
        auto       j  = std::make_unique< Jit >( jit::JITBuilder { isa::lookup_host( codegen::Flags { .opt_level = level } ) } );
        const auto id = j->define( "f", Type::i64, two_i64, body );
        j->finalise( );
        const auto f = j->get< int64_t( int64_t, int64_t ) >( id );
        return std::pair { std::move( j ), f };
    }

    template < typename Body >
    void compare_run_time( Body body, const int64_t n )
    {
        auto [ j0, o0 ] = jit_at( codegen::OptLevel::O0, body );
        auto [ j1, o1 ] = jit_at( codegen::OptLevel::O1, body );
        REQUIRE( o0( n, 7 ) == o1( n, 7 ) );

        BENCHMARK( "O0" )
        { return o0( n, 7 ); };
        BENCHMARK( "O1" )
        { return o1( n, 7 ); };
    }

    template < typename Body >
    void compare_compile_time( Body body )
    {
        const auto run = [ & ]( const codegen::OptLevel level, Catch::Benchmark::Chronometer meter )
        {
            const auto                                     isa = isa::lookup_host( codegen::Flags { .opt_level = level } );
            std::vector< std::unique_ptr< ir::IRModule > > modules;
            for ( int r { }; r < meter.runs( ); ++r )
            {
                auto&         m  = *modules.emplace_back( std::make_unique< ir::IRModule >( ) );
                auto&         fn = *m.get( m.declare( "f", Type::i64, std::span< const ir::AbiParam > { two_i64 } ) );
                ir::IRBuilder b { fn };
                const Type    params[] { Type::i64, Type::i64 };
                b.switch_to_block( b.add_block( params ) );
                body( b, Args { b.param( 0 ), b.param( 1 ) } );
                b.finalise( );
            }
            meter.measure(
                [ & ]( const int r )
                {
                    codegen::Context ctx { *modules[ r ]->get( ir::FunctionRef { 0 } ) };
                    return ctx.compile( *isa ).has_value( );
                } );
        };

        BENCHMARK_ADVANCED( "O0" )( Catch::Benchmark::Chronometer meter )
        { run( codegen::OptLevel::O0, meter ); };
        BENCHMARK_ADVANCED( "O1" )( Catch::Benchmark::Chronometer meter )
        { run( codegen::OptLevel::O1, meter ); };
    }
} // namespace

TEST_CASE( "run time: loop with constants, identities and repeats", "[bench][run]" )
{ compare_run_time( redundant_loop, 100'000 ); }

TEST_CASE( "run time: loop with nothing to optimise", "[bench][run]" )
{ compare_run_time( plain_loop, 100'000 ); }

TEST_CASE( "compile time: 2000 instructions of straight line code", "[bench][compile]" )
{ compare_compile_time( straight_line ); }

TEST_CASE( "compile time: loop with constants, identities and repeats", "[bench][compile]" )
{ compare_compile_time( redundant_loop ); }
