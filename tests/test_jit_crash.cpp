#include "crash_support.hpp"
#include "reader_support.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

using namespace xt;

namespace
{
    struct Program
    {
        jit::JITModule jit;

        explicit Program( const std::string_view text, const codegen::Flags& flags = { } ) :
            jit { jit::JITBuilder { isa::lookup_host( flags ) } }
        {
            auto parsed = reader::parse_module( text );
            REQUIRE( parsed.has_value( ) );
            REQUIRE( reader::define_all( jit, *parsed ).has_value( ) );
            REQUIRE( jit.finalise_definitions( ).has_value( ) );
        }

        [[nodiscard]] module::FuncId id( const std::string_view name ) const
        { return std::get< module::FuncId >( *jit.declarations( ).get_name( name ) ); }

        template < typename F >
        [[nodiscard]] F* get( const std::string_view name ) const
        { return jit.get_finalised_function< F >( id( name ) ); }

        [[nodiscard]] std::string describe( const void* address ) const
        {
            const auto where = jit.lookup_address( address );
            if ( !where ) return "unknown";
            return std::format( "{}:{} trap {}", jit.declarations( ).get( where->func ).name,
                                where->srcloc ? std::to_string( *where->srcloc ) : "?",
                                where->trap ? std::to_string( static_cast< int >( *where->trap ) ) : "none" );
        }
    };

    constexpr auto source = R"(define @outer(%x: i64) -> i64 {
    %y = iadd %x, 1
    %r = call @inner(%y)
    return %r
}
define @inner(%x: i64) -> i64 {
    trapz %x, user5
    %h = iconst.i64 100
    %q = udiv %h, %x
    return %q
}
define @peek(%p: ptr) -> i64 {
    %a = iadd %p, 8
    %v = load.i64 %a
    %w = imul %v, 3
    return %w
}
)";

    const void* seen_return_address { };

    [[gnu::noinline]] void note_caller( )
    { seen_return_address = __builtin_return_address( 0 ); }
} // namespace

TEST_CASE( "a trap in jit code maps to its function, line and code", "[jit][crash]" )
{
    for ( const auto& flags : { codegen::Flags { }, opt_flags( ) } )
    {
        const Program p { source, flags };
        const auto    outer = p.get< int64_t( int64_t ) >( "outer" );
        CHECK( outer( 9 ) == 10 );
        CHECK_FALSE( p.jit.lookup_address( reinterpret_cast< const void* >( p.get< int64_t( int64_t ) >( "inner" ) ) )->trap.has_value( ) );
        CHECK( p.describe( crash_address( [ & ] { ( void ) outer( -1 ); } ) )
               == std::format( "inner:7 trap {}", static_cast< int >( ir::user_trap( 5 ) ) ) );
    }
}

TEST_CASE( "a bad load in jit code maps to its line without a trap code", "[jit][crash]" )
{
    for ( const auto& flags : { codegen::Flags { }, opt_flags( ) } )
    {
        const Program p { source, flags };
        const auto    peek = p.get< int64_t( const void* ) >( "peek" );
        CHECK( p.describe( crash_address( [ & ] { ( void ) peek( nullptr ); } ) ) == "peek:14 trap none" );
    }
}

TEST_CASE( "a divide fault has the division trap code", "[jit][crash]" )
{
    const Program p { "define @div(%x: i32, %y: i32) -> i32 {\n    %q = udiv %x, %y\n    return %q\n}\n" };
    const auto    div = p.get< uint32_t( uint32_t, uint32_t ) >( "div" );
    CHECK( div( 42, 6 ) == 7 );
    CHECK( p.describe( crash_address( [ & ] { ( void ) div( 1, 0 ); } ) )
           == std::format( "div:2 trap {}", static_cast< int >( ir::TrapCode::integer_division_by_zero ) ) );
}

TEST_CASE( "a return address minus one maps to the call", "[jit][crash]" )
{
    jit::JITBuilder builder { isa::lookup_host( ) };
    builder.symbol( "note_caller", reinterpret_cast< const void* >( &note_caller ) );
    Jit        j { std::move( builder ) };
    const auto note = j.import( "note_caller", Type::unit, { } );
    const auto f    = j.define( "f", Type::i64, { Type::i64 },
                                [ & ]( ir::IRBuilder& b, const Args& a )
                                {
                                    b.set_srcloc( 10 );
                                    ( void ) b.call( j.mod.declare_func_in_func( note, b ), { } );
                                    b.set_srcloc( 11 );
                                    b.ret( b.iadd( a[ 0 ], a[ 0 ] ) );
                                } );
    j.finalise( );
    CHECK( j.get< int64_t( int64_t ) >( f )( 4 ) == 8 );

    const auto call = j.mod.lookup_address( static_cast< const std::byte* >( seen_return_address ) - 1 );
    REQUIRE( call.has_value( ) );
    CHECK( call->func.id == f.id );
    CHECK( call->srcloc == 10u );
}

TEST_CASE( "lookup_address only finds finalised code", "[jit][crash]" )
{
    Jit        j;
    const auto body = []( ir::IRBuilder& b, const Args& a ) { b.ret( a[ 0 ] ); };
    const auto f    = j.define( "f", Type::i64, { Type::i64 }, body );
    const auto size = j.last_code.code.size( );
    const auto g    = j.define( "g", Type::i64, { Type::i64 }, body );
    CHECK_FALSE( j.mod.lookup_address( nullptr ).has_value( ) );
    j.finalise( );

    const auto* start = reinterpret_cast< const std::byte* >( j.get< int64_t( int64_t ) >( f ) );
    const auto* next  = reinterpret_cast< const std::byte* >( j.get< int64_t( int64_t ) >( g ) );
    REQUIRE( j.mod.lookup_address( start ).has_value( ) );
    CHECK( j.mod.lookup_address( start )->func.id == f.id );
    CHECK( j.mod.lookup_address( start )->offset == 0 );
    CHECK_FALSE( j.mod.lookup_address( start )->srcloc.has_value( ) );
    CHECK( j.mod.lookup_address( start + size - 1 )->offset == size - 1 );
    CHECK( j.mod.lookup_address( next )->func.id == g.id );
    CHECK_FALSE( j.mod.lookup_address( start - 1 ).has_value( ) );
    CHECK_FALSE( j.mod.lookup_address( nullptr ).has_value( ) );
    CHECK_FALSE( j.mod.lookup_address( &j ).has_value( ) );
    if ( size % 16 != 0 ) CHECK_FALSE( j.mod.lookup_address( start + size ).has_value( ) );

    const auto h       = j.define( "h", Type::i64, { Type::i64 }, body );
    const auto finds_h = [ & ]
    {
        for ( std::size_t i { 0 }; i < 0x10000; ++i )
            if ( const auto where = j.mod.lookup_address( next + i ); where && where->func.id == h.id ) return true;
        return false;
    };
    CHECK_FALSE( finds_h( ) );
    j.finalise( );
    CHECK( finds_h( ) );
    CHECK( j.mod.lookup_address( reinterpret_cast< const void* >( j.get< int64_t( int64_t ) >( h ) ) )->func.id == h.id );
    CHECK( j.mod.lookup_address( start )->func.id == f.id );
}

TEST_CASE( "source locations are merged into runs", "[codegen][machbuffer]" )
{
    codegen::MachBuffer< x86_64::LabelUse > buf;
    buf.set_srcloc( ~0u );
    buf.emit_u8( 0x90 );
    buf.set_srcloc( 3 );
    buf.emit_u8( 0x90 );
    buf.set_srcloc( 3 );
    buf.emit_u8( 0x90 );
    buf.set_srcloc( ~0u );
    buf.emit_u8( 0x90 );
    const auto                             code = std::move( buf ).finish( );
    std::vector< std::pair< uint32_t, uint32_t > > runs;
    for ( const auto& [ offset, loc ] : code.srclocs ) runs.emplace_back( offset, loc );
    CHECK( runs == std::vector< std::pair< uint32_t, uint32_t > > { { 1, 3 }, { 3, ~0u } } );
}
