#include "support.hpp"

#include "reader_support.hpp"
#include <xiao-reader/lexer.hpp>

using namespace xt;

namespace
{
    std::vector< std::pair< reader::TokenType, std::string > > lex( const std::string_view text )
    {
        reader::Lexer                                        l { text };
        std::vector< std::pair< reader::TokenType, std::string > > out;
        for ( auto t = l.next( ); t.ty != reader::TokenType::eof && t.ty != reader::TokenType::error; t = l.next( ) )
            out.emplace_back( t.ty, std::string { t.value } );
        return out;
    }

    reader::Module parse( const std::string_view text )
    {
        auto m = reader::parse_module( text );
        if ( !m ) FAIL( m.error( ).to_string( ) );
        return std::move( *m );
    }

    std::string error_of( const std::string_view text )
    {
        const auto m = reader::parse_module( text );
        REQUIRE_FALSE( m.has_value( ) );
        return m.error( ).to_string( );
    }
}

TEST_CASE( "lexer splits names, numbers and punctuation", "[reader][lexer]" )
{
    using enum reader::TokenType;
    CHECK( lex( "%v3 = iadd.i32 %x, -8 ; comment\n" )
           == std::vector< std::pair< reader::TokenType, std::string > > {
               { value, "v3" }, { equal, "=" }, { ident, "iadd" }, { dot, "." }, { ident, "i32" }, { value, "x" }, { comma, "," }, { number, "-8" } } );
    CHECK( lex( "@u0:3(ptr, ...) -> i64" )
           == std::vector< std::pair< reader::TokenType, std::string > > {
               { symbol, "u0:3" }, { lparen, "(" }, { ident, "ptr" }, { comma, "," }, { ellipsis, "..." }, { rparen, ")" }, { arrow, "->" }, { ident, "i64" } } );
    CHECK( lex( "1.8p+1 -0x1p-3 0x1e+5 -inf" )
           == std::vector< std::pair< reader::TokenType, std::string > > {
               { number, "1.8p+1" }, { number, "-0x1p-3" }, { number, "0x1e" }, { plus, "+" }, { number, "5" }, { number, "-inf" } } );
    CHECK( lex( "block1(%a: i8): // c\n  \"a\\\"b\"" )
           == std::vector< std::pair< reader::TokenType, std::string > > {
               { ident, "block1" }, { lparen, "(" }, { value, "a" }, { colon, ":" }, { ident, "i8" }, { rparen, ")" }, { colon, ":" }, { string, "a\\\"b" } } );
}

TEST_CASE( "lexer reports the line and column of a bad character", "[reader][lexer]" )
{
    const auto first_error = []( const std::string_view text )
    {
        reader::Lexer l { text };
        for ( auto t = l.next( ); t.ty != reader::TokenType::eof && t.ty != reader::TokenType::error; t = l.next( ) ) { }
        REQUIRE( l.error( ).has_value( ) );
        return l.error( )->to_string( );
    };
    CHECK( first_error( "define @f() {\n  ret #\n}" ) == "2:7: unexpected character '#'" );
    CHECK( first_error( "@s = constant \"abc" ) == "1:15: unterminated string" );
}

TEST_CASE( "parser builds a syntax tree with locations", "[reader][parser]" )
{
    const auto tree = reader::parse_ast( "define @f(%x: i64) -> i64 {\n    %y = iadd %x, 1\n    return %y\n}\n" );
    REQUIRE( tree.has_value( ) );
    REQUIRE( tree->functions.size( ) == 1 );
    const auto& f = tree->functions[ 0 ];
    CHECK( f.name == "f" );
    CHECK( f.params[ 0 ].name == "x" );
    REQUIRE( f.blocks.size( ) == 1 );
    const auto& in = f.blocks[ 0 ].insts[ 0 ];
    CHECK( in.result == "y" );
    CHECK( in.op == ir::IROp::iadd );
    CHECK( in.args[ 1 ].kind == reader::ast::Operand::Kind::integer );
    CHECK( in.args[ 1 ].integer.magnitude == 1 );
    CHECK( in.loc.line == 2 );
    CHECK( f.blocks[ 0 ].insts[ 1 ].op == ir::IROp::ret );

    const auto bad = reader::parse_ast( "define @f() {\n    %x = frob 1\n}" );
    REQUIRE_FALSE( bad.has_value( ) );
    CHECK( bad.error( ).to_string( ) == "2:10: unknown instruction 'frob'" );
}

TEST_CASE( "reader builds a function with inferred integer types", "[reader]" )
{
    auto m = parse( R"(
define @add1(%x: i32) -> i32 {
block0:
    %y = iadd %x, 1
    %c = icmp slt %y, -1
    %z = select %c, %y, 7
    return %z
}
)" );
    auto&      fn = *m.ir.get( m.functions[ 0 ].second );
    CHECK( verify( fn ).empty( ) );
    CHECK( m.print( ) == "define @add1(%v0: i32) -> i32 {\n"
                         "block0:\n"
                         "    %v2 = iadd %v0, 1\n"
                         "    %v4 = icmp slt %v2, -1\n"
                         "    %v6 = select %v4, %v2, 7\n"
                         "    return %v6\n"
                         "}\n" );
    CHECK( fn.srclocs[ 1 ] == 4 );
}

TEST_CASE( "reader builds blocks in dominance order so later blocks can define earlier uses", "[reader]" )
{
    auto m = parse( R"(
define @f(%n: i64) -> i64 {
    jump body

exit:
    return %t

body:
    %t = iadd %n, %n
    jump exit
}
)" );
    CHECK( verify( *m.ir.get( m.functions[ 0 ].second ) ).empty( ) );
}

TEST_CASE( "reader resolves calls through declares, defines and preamble imports", "[reader]" )
{
    auto m = parse( R"(
declare @puts(ptr) -> i32
@msg = internal constant "hi\0"

define @main() -> i32 {
    %r = call @puts(@msg)
    %h = call @helper(2)
    return %h
}

define internal @helper(%x: i64) -> i32 {
    fn0 = @puts(ptr) -> i32
block0:
    %t = ireduce.i32 %x
    return %t
}
)" );
    REQUIRE( m.functions.size( ) == 2 );
    REQUIRE( m.data.size( ) == 1 );
    auto& main = *m.ir.get( m.functions[ 0 ].second );
    CHECK( verify( main ).empty( ) );
    REQUIRE( main.ext_funcs.size( ) == 2 );
    CHECK_FALSE( main.ext_funcs[ 0 ].colocated );
    CHECK( main.ext_funcs[ 1 ].colocated );
    CHECK( main.global_values[ 0 ].colocated );
    CHECK( m.decls.get( module::FuncId { 0 } ).linkage == module::Linkage::Import );
    CHECK( m.decls.get( module::FuncId { 2 } ).linkage == module::Linkage::Local );
    CHECK( std::get< std::vector< uint8_t > >( m.data[ 0 ].second.init( ) ) == std::vector< uint8_t > { 'h', 'i', 0 } );
}

TEST_CASE( "reader builds data with scalars, addresses and zeros", "[reader]" )
{
    auto m = parse( R"(
@a = global { i16 -2, @b+4, zeroinit 2 }, align 16
@b = internal constant zeroinit 32
@c = external global
)" );
    REQUIRE( m.data.size( ) == 2 );
    const auto& a = m.data[ 0 ].second;
    CHECK( std::get< std::vector< uint8_t > >( a.init( ) ) == std::vector< uint8_t > { 0xFE, 0xFF, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } );
    CHECK( a.align( ) == 16 );
    REQUIRE( a.data_relocs( ).size( ) == 1 );
    CHECK( a.data_relocs( )[ 0 ].offset == 2 );
    CHECK( a.data_relocs( )[ 0 ].addend == 4 );
    CHECK( std::get< module::DataDescription::Zeros >( m.data[ 1 ].second.init( ) ).size == 32 );
    CHECK( m.decls.get( module::DataId { 2 } ).linkage == module::Linkage::Import );
}

TEST_CASE( "reader reports errors at the offending token", "[reader]" )
{
    CHECK( error_of( "define @f() {\n    %x = frob 1\n}" ) == "2:10: unknown instruction 'frob'" );
    CHECK( error_of( "define @f() -> i64 {\n    return %y\n}" ) == "2:12: unknown value %y" );
    CHECK( error_of( "define @f() -> i8 {\n    return 300\n}" ) == "2:12: integer does not fit in i8" );
    CHECK( error_of( "define @f(%a: i64) -> i64 {\n    %b = iadd 1, 2\n    return %b\n}" )
           == "2:15: can't infer the type of this integer; write it with iconst" );
    CHECK( error_of( "define @f() {\n    jump nowhere\n}" ) == "2:10: unknown block nowhere" );
    CHECK( error_of( "define @f() {\n    sig1 = ()\n    return\n}" ) == "2:5: expected sig0 here; declarations are numbered in order" );
    CHECK( error_of( "define @f() -> i64 {\n    %a = iconst.i64 1\n    %a = iconst.i64 2\n    return %a\n}" ) == "3:5: %a is defined twice" );
    CHECK( error_of( "define @f() {\n    %a = iconst.i64 1\n}" ) == "2:5: block 0 does not end with a terminator" );
    CHECK( error_of( "define @f() {\n    return\n    return\n}" ) == "3:5: instruction after the block's terminator" );
}

TEST_CASE( "reader leaves semantic errors to the verifier, which reports the line", "[reader]" )
{
    auto m = parse( "define @f(%a: i32, %b: i64) -> i64 {\n    %c = iadd %a, %b\n    return %b\n}\n" );
    ir::IRVerifier v;
    v.visit_function( *m.ir.get( m.functions[ 0 ].second ) );
    REQUIRE( v.errs.size( ) == 1 );
    CHECK( v.errs[ 0 ].srcloc == 2 );
}

TEST_CASE( "reader output runs in the JIT", "[reader][jit]" )
{
    auto m = parse( R"(
@table = internal constant { i64 10, i64 20, i64 30 }

define @pick(%i: i64) -> i64 {
    %base = symbol_value colocated @table
    %off = imul %i, 8
    %addr = iadd %base, %off
    %v = load.i64 %addr
    %r = call @twice(%v)
    return %r
}

define internal @twice(%x: i64) -> i64 {
block0:
    %y = ishl %x, 1
    return %y
}
)" );
    for ( const auto& [ id, ref ] : m.functions ) REQUIRE( verify( *m.ir.get( ref ) ).empty( ) );

    jit::JITModule jm { jit::JITBuilder { isa::lookup_host( ) } };
    REQUIRE( reader::define_all( jm, m ).has_value( ) );
    REQUIRE( jm.finalise_definitions( ).has_value( ) );
    const auto pick = jm.get_finalised_function< int64_t( int64_t ) >( m.functions[ 0 ].first );
    CHECK( pick( 0 ) == 20 );
    CHECK( pick( 2 ) == 60 );
}

TEST_CASE( "reader round trips every printer construct", "[reader][roundtrip]" )
{
    constexpr auto other_cc
        = codegen::host_call_conv( ) == codegen::CallConv::SystemV ? codegen::CallConv::WindowsFastcall : codegen::CallConv::SystemV;
    const std::string text = R"(define @f(%v0: sret ptr, %v1: i64, %v2: f64) )" + std::string { codegen::to_string( other_cc ) } + R"( {
    sig0 = (i64, ...) -> i32
    fn0 = colocated @g(i64) -> i64
    fn1 = @u0:7(ptr, ...) -> i32
    ss0 = explicit_slot 16, align = 8

block0:
    %v3 = stack_addr.ptr ss0+8
    store.i64 -5, %v3
    %v5 = load.i64 %v3-8
    %v6 = call @g(%v5)
    %v7 = symbol_value colocated @data+16
    %v8 = func_addr @u0:7
    %v9 = call_indirect sig0, %v8(%v6, %v7)
    %v10 = f64const 1.8p+1
    %v11 = f32const nan:0x7fc00001
    %v12 = fcmp lt %v2, %v10
    %v13 = uextend.i64 %v12
    trapnz %v13, user3
    br_table %v1, block3, [block1, block2, block1]

block1:
    %v14 = icmp eq %v5, 0
    brif %v14, block2, block3

block2:
    jump block3

block3:
    store %v1, %v0
    return
}
)";
    auto m = parse( text );
    CHECK( normalise( m.print( ) ) == normalise( text ) );
}
