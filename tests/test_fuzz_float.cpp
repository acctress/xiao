#include "reader_support.hpp"

#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <array>
#include <bit>
#include <limits>
#include <random>

using namespace xt;

namespace
{
    constexpr std::array int_types { Type::i8, Type::i16, Type::i32, Type::i64 };
    constexpr std::array float_types { Type::f32, Type::f64 };

    class FloatGen
    {
    public:
        FloatGen( ir::IRBuilder& b, const uint64_t seed ) : m_b { b }, m_rng { seed } { }

        void add( const ValueRef v )
        { m_pool.push_back( v ); }

        [[nodiscard]] uint64_t pick( const uint64_t n )
        { return std::uniform_int_distribution< uint64_t > { 0, n - 1 }( m_rng ); }

        [[nodiscard]] ValueRef any_of( const Type ty )
        {
            std::vector< ValueRef > c;
            for ( const auto v : m_pool )
                if ( m_b.value_type( v ) == ty ) c.push_back( v );
            if ( !c.empty( ) ) return c[ pick( c.size( ) ) ];
            return convert( ty, m_pool[ pick( m_pool.size( ) ) ] );
        }

        [[nodiscard]] ValueRef convert( const Type ty, const ValueRef v )
        {
            const auto from = m_b.value_type( v );
            if ( from == ty ) return v;
            if ( ir::is_float( ty ) )
            {
                if ( from == Type::f32 ) return m_b.fpromote( v );
                if ( from == Type::f64 ) return m_b.fdemote( v );
                return pick( 2 ) ? m_b.fcvt_from_sint( ty, v ) : m_b.fcvt_from_uint( ty, v );
            }
            if ( ir::is_float( from ) ) return pick( 2 ) ? m_b.fcvt_to_sint_sat( ty, v ) : m_b.fcvt_to_uint_sat( ty, v );
            if ( ir::bit_width( from ) > ir::bit_width( ty ) ) return m_b.ireduce( ty, v );
            return pick( 2 ) ? m_b.uextend( ty, v ) : m_b.sextend( ty, v );
        }

        [[nodiscard]] ValueRef fconst( const Type ty )
        {
            static constexpr double picks[] = { 0.0,
                                                -0.0,
                                                1.0,
                                                -1.0,
                                                0.5,
                                                2.5,
                                                1e10,
                                                -3e-7,
                                                4294967296.0,
                                                9.3e18,
                                                2e19,
                                                -2e19,
                                                1e300,
                                                std::numeric_limits< double >::infinity( ),
                                                -std::numeric_limits< double >::infinity( ),
                                                std::numeric_limits< double >::quiet_NaN( ),
                                                std::numeric_limits< double >::denorm_min( ) };
            if ( pick( 4 ) == 0 )
                return ty == Type::f64 ? m_b.f64const( std::bit_cast< double >( m_rng( ) ) )
                                       : m_b.f32const( std::bit_cast< float >( static_cast< uint32_t >( m_rng( ) ) ) );
            const auto d = picks[ pick( std::size( picks ) ) ];
            return ty == Type::f64 ? m_b.f64const( d ) : m_b.f32const( static_cast< float >( d ) );
        }

        void step( const ValueRef buf )
        {
            const auto fty = float_types[ pick( 2 ) ];
            const auto ity = int_types[ pick( 4 ) ];
            switch ( pick( 16 ) )
            {
                case 0: add( fconst( fty ) ); break;
                case 1:
                case 2:
                {
                    const auto a = any_of( fty );
                    const auto c = any_of( fty );
                    switch ( pick( 7 ) )
                    {
                        case 0: add( m_b.fadd( a, c ) ); break;
                        case 1: add( m_b.fsub( a, c ) ); break;
                        case 2: add( m_b.fmul( a, c ) ); break;
                        case 3: add( m_b.fdiv( a, c ) ); break;
                        case 4: add( m_b.fmin( a, c ) ); break;
                        case 5: add( m_b.fcopysign( canonical( a ), canonical( c ) ) ); break;
                        default: add( m_b.fmax( a, c ) ); break;
                    }
                    break;
                }
                case 3:
                {
                    const auto a = any_of( fty );
                    switch ( pick( 7 ) )
                    {
                        case 0: add( m_b.fneg( a ) ); break;
                        case 1: add( m_b.fabs( a ) ); break;
                        case 2: add( m_b.ceil( a ) ); break;
                        case 3: add( m_b.floor( a ) ); break;
                        case 4: add( m_b.trunc( a ) ); break;
                        case 5: add( m_b.nearest( a ) ); break;
                        default: add( m_b.sqrt( a ) ); break;
                    }
                    break;
                }
                case 4:
                {
                    const auto c = m_b.fcmp( static_cast< ir::FloatCC >( pick( 14 ) ), any_of( fty ), any_of( fty ) );
                    add( c );
                    break;
                }
                case 5:
                {
                    const auto cond
                        = pick( 2 ) ? m_b.fcmp( static_cast< ir::FloatCC >( pick( 14 ) ), any_of( fty ), any_of( fty ) ) : any_of( ity );
                    add( m_b.select( cond, any_of( fty ), any_of( fty ) ) );
                    break;
                }
                case 6:
                case 7: add( convert( fty, any_of( ity ) ) ); break;
                case 8:
                case 9: add( convert( ity, any_of( fty ) ) ); break;
                case 10: add( convert( fty == Type::f32 ? Type::f64 : Type::f32, any_of( fty ) ) ); break;
                case 11:
                {
                    const auto bits = fty == Type::f64 ? Type::i64 : Type::i32;
                    add( pick( 2 ) ? m_b.bitcast( fty, any_of( bits ) ) : m_b.bitcast( bits, canonical( any_of( fty ) ) ) );
                    break;
                }
                case 12:
                    add( m_b.load( fty, buf, static_cast< int32_t >( pick( 8 ) * 8 + ( fty == Type::f32 ? pick( 2 ) * 4 : 0 ) ) ) );
                    break;
                case 13:
                    m_b.store( canonical( any_of( fty ) ), buf,
                               static_cast< int32_t >( pick( 8 ) * 8 + ( fty == Type::f32 ? pick( 2 ) * 4 : 0 ) ) );
                    break;
                case 14: add( m_b.iadd( any_of( Type::i64 ), m_b.iconst( Type::i64, m_rng( ) ) ) ); break;
                default: add( m_b.imul( any_of( Type::i64 ), convert( Type::i64, any_of( fty ) ) ) ); break;
            }
        }

        [[nodiscard]] ValueRef canonical( const ValueRef v )
        {
            const auto ty    = m_b.value_type( v );
            const auto canon = ty == Type::f64 ? m_b.f64const( std::numeric_limits< double >::quiet_NaN( ) )
                                               : m_b.f32const( std::numeric_limits< float >::quiet_NaN( ) );
            return m_b.select( m_b.fcmp( ir::FloatCC::uno, v, v ), canon, v );
        }

        [[nodiscard]] ValueRef fold( )
        {
            auto acc = m_b.iconst( Type::i64, 0x9e3779b97f4a7c15ULL );
            for ( const auto v : m_pool )
            {
                const auto ty = m_b.value_type( v );
                ValueRef   w;
                if ( ty == Type::f64 || ty == Type::f32 )
                {
                    const auto c = canonical( v );
                    w            = ty == Type::f64 ? m_b.bitcast( Type::i64, c ) : m_b.uextend( Type::i64, m_b.bitcast( Type::i32, c ) );
                }
                else
                    w = ty == Type::i64 ? v : m_b.uextend( Type::i64, v );
                acc = m_b.bxor( m_b.imul( acc, m_b.iconst( Type::i64, 31 ) ), w );
            }
            return acc;
        }

    private:
        ir::IRBuilder&          m_b;
        std::mt19937_64         m_rng;
        std::vector< ValueRef > m_pool;
    };

    struct Program
    {
        std::unique_ptr< Jit > jit;
        const ir::IRFunction*  fn { };
        int64_t ( *call )( int64_t, int64_t, int64_t* ) { };
    };

    template < typename Body >
    [[nodiscard]] Program make( const codegen::Flags& flags, Body&& body )
    {
        Program p;
        p.jit         = std::make_unique< Jit >( jit::JITBuilder { isa::lookup_host( flags ) } );
        const auto id = p.jit->define( "fuzz", Type::i64, { Type::i64, Type::i64, Type::ptr }, std::forward< Body >( body ) );
        p.jit->finalise( );
        p.fn   = p.jit->unoptimised[ 0 ];
        p.call = p.jit->get< int64_t( int64_t, int64_t, int64_t* ) >( id );
        return p;
    }

    void check( const Program& p, const uint64_t seed )
    {
        check_round_trip( print( p.jit->irm ) );
        std::mt19937_64 rng { seed ^ 0xf10a7 };
        const auto&     e = edge_values( );
        for ( int round { 0 }; round < 16; ++round )
        {
            int64_t a[ 2 ];
            for ( auto& x : a ) x = round < 6 ? e[ rng( ) % e.size( ) ] : static_cast< int64_t >( rng( ) );

            std::array< int64_t, 9 > mem_jit { };
            for ( auto& m : mem_jit ) m = static_cast< int64_t >( rng( ) );
            auto mem_ref = mem_jit;

            const uint64_t args[]
                = { static_cast< uint64_t >( a[ 0 ] ), static_cast< uint64_t >( a[ 1 ] ), reinterpret_cast< uint64_t >( mem_ref.data( ) ) };
            const auto want = Interp { }.run( *p.fn, args );
            const auto got  = static_cast< uint64_t >( p.call( a[ 0 ], a[ 1 ], mem_jit.data( ) ) );

            INFO( "seed " << seed << " round " << round << " args " << a[ 0 ] << ", " << a[ 1 ] );
            INFO( print( p.jit->irm ) );
            REQUIRE( got == want );
            for ( std::size_t k { 0 }; k < mem_jit.size( ); ++k )
            {
                INFO( "memory word " << k );
                const auto jb     = static_cast< uint64_t >( mem_jit[ k ] );
                const auto rb     = static_cast< uint64_t >( mem_ref[ k ] );
                const bool lo_nan = std::isnan( std::bit_cast< float >( static_cast< uint32_t >( jb ) ) )
                                 && std::isnan( std::bit_cast< float >( static_cast< uint32_t >( rb ) ) );
                const bool hi_nan = std::isnan( std::bit_cast< float >( static_cast< uint32_t >( jb >> 32 ) ) )
                                 && std::isnan( std::bit_cast< float >( static_cast< uint32_t >( rb >> 32 ) ) );
                const bool d_nan = std::isnan( std::bit_cast< double >( jb ) ) && std::isnan( std::bit_cast< double >( rb ) );
                REQUIRE( ( jb == rb || d_nan || lo_nan || hi_nan ) );
            }
        }
    }

    template < typename Extra >
    [[nodiscard]] Program build( const uint64_t seed, const uint64_t len, Extra&& extra )
    {
        return make( seed % 2 ? isa::host_flags( opt_flags( ) ) : opt_flags( ),
                     [ & ]( ir::IRBuilder& b, const Args& a )
                     {
                         FloatGen g { b, seed };
                         g.add( a[ 0 ] );
                         g.add( a[ 1 ] );
                         g.add( b.ireduce( Type::i32, a[ 0 ] ) );
                         g.add( b.ireduce( Type::i8, a[ 1 ] ) );
                         g.add( b.bitcast( Type::f64, a[ 0 ] ) );
                         g.add( b.bitcast( Type::f32, b.ireduce( Type::i32, a[ 1 ] ) ) );
                         g.add( b.fcvt_from_sint( Type::f64, a[ 1 ] ) );
                         extra( g, b );
                         for ( uint64_t k { 0 }; k < len; ++k ) g.step( a[ 2 ] );
                         b.ret( g.fold( ) );
                     } );
    }
} // namespace

TEST_CASE( "fuzz float programs match the interpreter", "[fuzz][float]" )
{
    const auto seed = GENERATE( range< uint64_t >( 1, 301 ) );
    check( build( seed, 4 + seed % 70, []( FloatGen&, ir::IRBuilder& ) { } ), seed );
}

TEST_CASE( "fuzz float programs under register pressure match the interpreter", "[fuzz][float][pressure]" )
{
    const auto seed = GENERATE( range< uint64_t >( 5000, 5101 ) );
    check( build( seed, 120 + seed % 60,
                  []( FloatGen& g, ir::IRBuilder& b )
                  {
                      for ( int k { 0 }; k < 24; ++k ) g.add( b.fadd( g.any_of( Type::f64 ), b.f64const( k * 0.25 ) ) );
                      for ( int k { 0 }; k < 8; ++k ) g.add( b.fmul( g.any_of( Type::f32 ), b.f32const( static_cast< float >( k ) ) ) );
                  } ),
           seed );
}
