#include "support.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <xiao/isa/x86/isa.hpp>

#include <functional>

using namespace xt;

namespace
{
    using Body = std::function< ValueRef( ir::IRBuilder&, ValueRef ) >;

    struct Built
    {
        std::string          text;
        std::vector< uint8_t > code;
    };

    Built build_one( const Type ty, const Type ret, const Body& body )
    {
        ir::IRModule m;
        const auto   r = m.declare( "f", ret, { ty } );
        {
            ir::IRBuilder b { *m.get( r ) };
            b.switch_to_block( b.add_block( { ty } ) );
            b.ret( body( b, b.param( 0 ) ) );
            b.finalise( );
        }
        REQUIRE( verify( *m.get( r ) ).empty( ) );
        const x86_64::X86Isa isa;
        const auto           code = isa.compile_function( *m.get( r ) );
        REQUIRE( code.has_value( ) );
        return { print( m ), code->code };
    }

    struct Case
    {
        const char* name;
        Body        shortcut;
        Body        longhand;
        bool        cmp { };
    };

    template < auto Imm, auto Op >
    Case binop( const char* name, const int64_t k )
    {
        return {
            name,
            [ = ]( ir::IRBuilder& b, const ValueRef x ) { return ( b.*Imm )( x, k ); },
            [ = ]( ir::IRBuilder& b, const ValueRef x ) { return ( b.*Op )( x, b.iconst( b.value_type( x ), static_cast< uint64_t >( k ) ) ); },
        };
    }
}

TEST_CASE( "builder imm shortcuts match the long form in IR and machine code", "[ir][builder][imm]" )
{
    using B = ir::IRBuilder;
    const auto ty = GENERATE( Type::i32, Type::i64 );
    const auto k  = GENERATE( as< int64_t > { }, 1, -1, 7, 0x12345678 );

    const std::vector< Case > cases {
        binop< &B::iadd_imm, &B::iadd >( "iadd", k ),
        binop< &B::isub_imm, &B::isub >( "isub", k ),
        binop< &B::imul_imm, &B::imul >( "imul", k ),
        binop< &B::idiv_imm, &B::idiv >( "idiv", k ),
        binop< &B::udiv_imm, &B::udiv >( "udiv", k ),
        binop< &B::srem_imm, &B::srem >( "srem", k ),
        binop< &B::urem_imm, &B::urem >( "urem", k ),
        binop< &B::band_imm, &B::band >( "band", k ),
        binop< &B::bor_imm, &B::bor >( "bor", k ),
        binop< &B::bxor_imm, &B::bxor >( "bxor", k ),
        binop< &B::ishl_imm, &B::ishl >( "ishl", k & 31 ),
        binop< &B::ushr_imm, &B::ushr >( "ushr", k & 31 ),
        binop< &B::sshr_imm, &B::sshr >( "sshr", k & 31 ),
        binop< &B::rotl_imm, &B::rotl >( "rotl", k & 31 ),
        binop< &B::rotr_imm, &B::rotr >( "rotr", k & 31 ),
        {
            "icmp",
            [ = ]( B& b, const ValueRef x ) { return b.icmp_imm( ir::ICmpCC::slt, x, k ); },
            [ = ]( B& b, const ValueRef x ) { return b.icmp( ir::ICmpCC::slt, x, b.iconst( b.value_type( x ), static_cast< uint64_t >( k ) ) ); },
            true,
        },
    };

    for ( const auto& c : cases )
    {
        CAPTURE( c.name, ty, k );
        const auto ret = c.cmp ? Type::i8 : ty;
        const auto a   = build_one( ty, ret, c.shortcut );
        const auto b   = build_one( ty, ret, c.longhand );
        CHECK( a.text == b.text );
        CHECK( a.code == b.code );
    }
}

TEST_CASE( "typed constants and iconst_like mask to the type width", "[ir][builder][imm]" )
{
    ir::IRModule m;
    const auto   r = m.declare( "f", Type::unit, { Type::i8 } );
    ir::IRBuilder b { *m.get( r ) };
    b.switch_to_block( b.add_block( { Type::i8 } ) );

    const auto c8     = b.i8const( -1 );
    const auto c16    = b.i16const( -2 );
    const auto c32    = b.i32const( -3 );
    const auto c64    = b.i64const( -4 );
    const auto like   = b.iconst_like( b.param( 0 ), -1 );
    b.ret( );
    b.finalise( );

    const auto& fn  = *m.get( r );
    const auto  imm = [ & ]( const ValueRef v ) { return fn.insts[ fn.values[ v.id ].inst.id ].imm; };
    CHECK( imm( c8 ) == 0xFF );
    CHECK( imm( c16 ) == 0xFFFE );
    CHECK( imm( c32 ) == 0xFFFF'FFFD );
    CHECK( imm( c64 ) == static_cast< uint64_t >( -4 ) );
    CHECK( imm( like ) == 0xFF );
    CHECK( fn.values[ like.id ].type == Type::i8 );
}
