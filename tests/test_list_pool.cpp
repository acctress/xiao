#include <xiao/support/list_pool.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <vector>

using namespace xiao::support;

namespace
{
    struct Id
    {
        uint32_t id { };
    };

    using List = EntityList< Id >;

    std::vector< uint32_t > contents( const ListPool< Id >& pool, const List list )
    {
        std::vector< uint32_t > out;
        for ( const auto v : pool.slice( list ) ) out.push_back( v.id );
        return out;
    }
}

TEST_CASE( "list pool push keeps contents across size classes", "[list_pool]" )
{
    ListPool< Id >          pool;
    List                    list;
    std::vector< uint32_t > ref;
    CHECK( list.empty( ) );
    CHECK( pool.size( list ) == 0 );
    for ( uint32_t i = 0; i < 100; ++i )
    {
        CHECK( pool.push( list, Id { i * 7 } ) == i );
        ref.push_back( i * 7 );
        REQUIRE( contents( pool, list ) == ref );
    }
}

TEST_CASE( "list pool remove keeps order and shrinks", "[list_pool]" )
{
    for ( const uint32_t at : { 0u, 4u, 7u } )
    {
        ListPool< Id >          pool;
        List                    list;
        std::vector< uint32_t > ref;
        for ( uint32_t i = 0; i < 8; ++i )
        {
            pool.push( list, Id { i } );
            ref.push_back( i );
        }
        pool.remove( list, at );
        ref.erase( ref.begin( ) + at );
        CHECK( contents( pool, list ) == ref );
        while ( !ref.empty( ) )
        {
            pool.remove( list, 0 );
            ref.erase( ref.begin( ) );
            REQUIRE( contents( pool, list ) == ref );
        }
        CHECK( list.empty( ) );
    }
}

TEST_CASE( "list pool reuses freed blocks", "[list_pool]" )
{
    ListPool< Id > pool;
    List           a;
    List           b;
    pool.push( a, Id { 1 } );
    pool.push( b, Id { 2 } );
    const auto freed = a.idx;
    pool.clear( a );
    CHECK( a.empty( ) );

    List c;
    pool.push( c, Id { 3 } );
    CHECK( c.idx == freed );

    const auto small = b.idx;
    for ( uint32_t i = 0; i < 4; ++i ) pool.push( b, Id { i } );
    CHECK( b.idx != small );
    List d;
    pool.push( d, Id { 9 } );
    CHECK( d.idx == small );
    CHECK( contents( pool, b ) == std::vector< uint32_t > { 2, 0, 1, 2, 3 } );
    CHECK( contents( pool, c ) == std::vector< uint32_t > { 3 } );
}

TEST_CASE( "list pool lists grown in turn stay independent", "[list_pool]" )
{
    ListPool< Id >          pool;
    List                    a;
    List                    b;
    std::vector< uint32_t > ra;
    std::vector< uint32_t > rb;
    for ( uint32_t i = 0; i < 40; ++i )
    {
        pool.push( a, Id { i } );
        ra.push_back( i );
        pool.push( b, Id { 100 + i } );
        rb.push_back( 100 + i );
        if ( i % 5 == 4 )
        {
            pool.remove( a, 1 );
            ra.erase( ra.begin( ) + 1 );
        }
        REQUIRE( contents( pool, a ) == ra );
        REQUIRE( contents( pool, b ) == rb );
    }
}
