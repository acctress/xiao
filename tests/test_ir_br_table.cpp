#include "support.hpp"

#include <xiao-frontend/builder.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

using namespace xt;

namespace
{
    struct Built
    {
        ir::IRModule    irm;
        ir::IRFunction* fn { };
    };

    template < typename Body >
    void build( Built& out, const std::vector< Type >& params, Body&& body )
    {
        out.fn = out.irm.get( out.irm.declare( "f", Type::i64, std::vector< ir::AbiParam > { params.begin( ), params.end( ) } ) );
        ir::IRBuilder b { *out.fn };
        b.switch_to_block( b.add_block( std::span< const Type > { params } ) );
        body( b );
        b.finalise( );
    }

    std::vector< ir::BlockRef > add_blocks( ir::IRBuilder& b, const int n )
    {
        std::vector< ir::BlockRef > blocks;
        for ( int i { 0 }; i < n; ++i ) blocks.push_back( b.add_block( { } ) );
        return blocks;
    }

    void return_index( ir::IRBuilder& b, const std::vector< ir::BlockRef >& blocks )
    {
        for ( auto i { 0uz }; i < blocks.size( ); ++i )
        {
            b.switch_to_block( blocks[ i ] );
            b.ret( b.iconst( Type::i64, i ) );
        }
    }

    bool has_error( const std::vector< std::string >& errs, const std::string_view text )
    { return std::ranges::any_of( errs, [ & ]( const std::string& e ) { return e.find( text ) != std::string::npos; } ); }
} // namespace

TEST_CASE( "br_table stores the targets then the default as successors", "[ir][br_table]" )
{
    Built m;
    build( m, { Type::i64 },
           [ & ]( ir::IRBuilder& b )
           {
               const auto bs = add_blocks( b, 3 );
               b.br_table( b.param( 0 ), bs[ 2 ], std::vector { bs[ 0 ], bs[ 1 ], bs[ 0 ] } );
               return_index( b, bs );
           } );

    const auto& entry = m.fn->blocks[ 0 ];
    REQUIRE( entry.succs_count == 4 );
    CHECK( m.fn->succs[ entry.succs_offset + 0 ].id == 1 );
    CHECK( m.fn->succs[ entry.succs_offset + 1 ].id == 2 );
    CHECK( m.fn->succs[ entry.succs_offset + 2 ].id == 1 );
    CHECK( m.fn->succs[ entry.succs_offset + 3 ].id == 3 );
    CHECK( verify( *m.fn ).empty( ) );
}

TEST_CASE( "printer writes br_table with its default and table", "[ir][br_table][print]" )
{
    Built m;
    build( m, { Type::i64 },
           [ & ]( ir::IRBuilder& b )
           {
               const auto bs = add_blocks( b, 3 );
               b.br_table( b.param( 0 ), bs[ 2 ], std::vector { bs[ 0 ], bs[ 1 ], bs[ 0 ] } );
               return_index( b, bs );
           } );

    std::string out;
    m.irm.fmt( std::back_inserter( out ), []( const ir::ExternalName ) { return std::string { }; } );
    CAPTURE( out );
    CHECK( out.find( "br_table %v0, block3, [block1, block2, block1]\n" ) != std::string::npos );
}

TEST_CASE( "verifier accepts an empty table and a table of 300 targets", "[ir][br_table][verifier]" )
{
    for ( const int n : { 0, 300 } )
    {
        CAPTURE( n );
        Built m;
        build( m, { Type::i32 },
               [ & ]( ir::IRBuilder& b )
               {
                   const auto bs = add_blocks( b, n + 1 );
                   b.br_table( b.param( 0 ), bs.back( ), std::span { bs.data( ), static_cast< std::size_t >( n ) } );
                   return_index( b, bs );
               } );
        CHECK( m.fn->blocks[ 0 ].succs_count == static_cast< uint32_t >( n + 1 ) );
        CHECK( verify( *m.fn ).empty( ) );
    }
}

TEST_CASE( "verifier rejects a br_table target with parameters", "[ir][br_table][verifier]" )
{
    Built m;
    build( m, { Type::i64 },
           [ & ]( ir::IRBuilder& b )
           {
               const auto with = b.add_block( { Type::i64 } );
               const auto bs   = add_blocks( b, 1 );
               b.br_table( b.param( 0 ), bs[ 0 ], std::vector { with } );
               return_index( b, bs );
               b.switch_to_block( with );
               b.ret( b.block_param( with, 0 ) );
           } );
    CHECK( has_error( verify( *m.fn ), "br_table: target block1 has parameters; branch through a block without them" ) );
}

TEST_CASE( "verifier rejects a float br_table index", "[ir][br_table][verifier]" )
{
    Built m;
    build( m, { Type::f64 },
           [ & ]( ir::IRBuilder& b )
           {
               const auto bs = add_blocks( b, 2 );
               b.br_table( b.param( 0 ), bs[ 1 ], std::vector { bs[ 0 ] } );
               return_index( b, bs );
           } );
    CHECK( has_error( verify( *m.fn ), "br_table: index is f64, expected an integer" ) );
}

TEST_CASE( "frontend br_table routes targets through trampolines so ssa can add parameters", "[ir][br_table][frontend]" )
{
    Built m;
    m.fn = m.irm.get( m.irm.declare( "f", Type::i64, { Type::i64 } ) );
    {
        ir::IRBuilder             b { *m.fn };
        frontend::FunctionBuilder f { b };
        const auto                entry  = f.add_block( std::vector { Type::i64 } );
        const auto                target = f.add_block( );
        const auto                other  = f.add_block( );
        const auto                dflt   = f.add_block( );
        const auto                x      = f.declare_var( Type::i64 );

        f.switch_to_block( entry );
        f.def_var( x, b.iconst( Type::i64, 1 ) );
        f.br_table( b.block_param( entry, 0 ), dflt, std::vector { target, other, target } );

        f.switch_to_block( other );
        f.def_var( x, b.iconst( Type::i64, 2 ) );
        f.br( target );

        f.switch_to_block( target );
        b.ret( f.use_var( x ) );

        f.switch_to_block( dflt );
        b.ret( b.iconst( Type::i64, 0 ) );

        f.seal_all_blocks( );
        b.finalise( );
    }

    CHECK( verify( *m.fn ).empty( ) );
    CHECK( m.fn->blocks[ 1 ].params_count == 1 );
    const auto& entry = m.fn->blocks[ 0 ];
    REQUIRE( entry.succs_count == 4 );
    CHECK( m.fn->succs[ entry.succs_offset + 0 ] == m.fn->succs[ entry.succs_offset + 2 ] );
    for ( uint32_t k { 0 }; k < entry.succs_count; ++k ) CHECK( m.fn->blocks[ m.fn->succs[ entry.succs_offset + k ].id ].params_count == 0 );
}
