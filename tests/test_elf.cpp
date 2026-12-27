#include "support.hpp"

#include <xiao-object/module.hpp>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <string>
#include <vector>

#if !defined( _WIN32 )
#include <sys/wait.h>
#endif

using namespace xt;
using object::RelocationKind;
using object::SectionKind;
using object::SymbolScope;

namespace
{
    template < typename T >
    [[nodiscard]] T rd( const std::vector< uint8_t >& b, const std::size_t o )
    {
        REQUIRE( o + sizeof( T ) <= b.size( ) );
        T v;
        std::memcpy( &v, b.data( ) + o, sizeof v );
        return v;
    }

    struct ElfSection
    {
        std::string            name;
        uint32_t               type { }, link { }, info { };
        uint64_t               flags { }, offset { }, size { }, align { }, entry_size { };
        std::vector< uint8_t > bytes;
    };

    struct ElfSymbol
    {
        std::string name;
        uint8_t     bind { }, type { };
        uint16_t    section { };
        uint64_t    value { }, size { };

        friend bool operator== ( const ElfSymbol&, const ElfSymbol& ) = default;
    };

    struct ElfRela
    {
        uint64_t offset { };
        uint32_t symbol { }, type { };
        int64_t  addend { };

        friend bool operator== ( const ElfRela&, const ElfRela& ) = default;
    };

    [[nodiscard]] std::string name_at( const std::vector< uint8_t >& table, const uint32_t offset )
    {
        REQUIRE( offset < table.size( ) );
        return reinterpret_cast< const char* >( table.data( ) + offset );
    }

    struct Elf
    {
        std::vector< ElfSection > sections;

        explicit Elf( const std::vector< uint8_t >& b )
        {
            REQUIRE( std::ranges::equal( std::span { b }.first( 7 ), std::array< uint8_t, 7 > { 0x7F, 'E', 'L', 'F', 2, 1, 1 } ) );
            REQUIRE( rd< uint16_t >( b, 16 ) == 1 );
            REQUIRE( rd< uint16_t >( b, 18 ) == 62 );
            REQUIRE( rd< uint16_t >( b, 58 ) == 64 );

            const auto                headers = rd< uint64_t >( b, 40 );
            const auto                count   = rd< uint16_t >( b, 60 );
            std::vector< uint32_t >   names;
            CHECK( headers % 8 == 0 );
            CHECK( b.size( ) == headers + 64 * count );
            for ( std::size_t i { 0 }; i < count; ++i )
            {
                const auto h = headers + 64 * i;
                names.push_back( rd< uint32_t >( b, h ) );
                ElfSection s { .type       = rd< uint32_t >( b, h + 4 ),
                               .link       = rd< uint32_t >( b, h + 40 ),
                               .info       = rd< uint32_t >( b, h + 44 ),
                               .flags      = rd< uint64_t >( b, h + 8 ),
                               .offset     = rd< uint64_t >( b, h + 24 ),
                               .size       = rd< uint64_t >( b, h + 32 ),
                               .align      = rd< uint64_t >( b, h + 48 ),
                               .entry_size = rd< uint64_t >( b, h + 56 ) };
                if ( s.type != 0 && s.type != 8 )
                {
                    REQUIRE( s.offset + s.size <= headers );
                    CHECK( s.offset % s.align == 0 );
                    s.bytes.assign( b.begin( ) + static_cast< std::ptrdiff_t >( s.offset ),
                                    b.begin( ) + static_cast< std::ptrdiff_t >( s.offset + s.size ) );
                }
                sections.push_back( std::move( s ) );
            }
            const auto& table = sections.at( rd< uint16_t >( b, 62 ) ).bytes;
            for ( std::size_t i { 0 }; i < count; ++i ) sections[ i ].name = name_at( table, names[ i ] );
        }

        [[nodiscard]] const ElfSection& section( const std::string_view name ) const
        {
            const auto it = std::ranges::find( sections, name, &ElfSection::name );
            REQUIRE( it != sections.end( ) );
            return *it;
        }

        [[nodiscard]] std::vector< ElfSymbol > symbols( ) const
        {
            const auto&              t       = section( ".symtab" );
            const auto&              strings = sections.at( t.link ).bytes;
            std::vector< ElfSymbol > out;
            for ( std::size_t o { 0 }; o < t.bytes.size( ); o += 24 )
                out.push_back( { name_at( strings, rd< uint32_t >( t.bytes, o ) ), static_cast< uint8_t >( t.bytes[ o + 4 ] >> 4 ),
                                 static_cast< uint8_t >( t.bytes[ o + 4 ] & 15 ), rd< uint16_t >( t.bytes, o + 6 ),
                                 rd< uint64_t >( t.bytes, o + 8 ), rd< uint64_t >( t.bytes, o + 16 ) } );
            return out;
        }

        [[nodiscard]] std::vector< ElfRela > relas( const std::string_view name ) const
        {
            const auto&            s = section( name );
            std::vector< ElfRela > out;
            for ( std::size_t o { 0 }; o < s.bytes.size( ); o += 24 )
            {
                const auto info = rd< uint64_t >( s.bytes, o + 8 );
                out.push_back( { rd< uint64_t >( s.bytes, o ), static_cast< uint32_t >( info >> 32 ), static_cast< uint32_t >( info ),
                                 rd< int64_t >( s.bytes, o + 16 ) } );
            }
            return out;
        }
    };
} // namespace

TEST_CASE( "elf output of an empty object has only the fixed sections", "[elf]" )
{
    const Elf                  e { object::elf::write( object::Object { } ) };
    std::vector< std::string > names;
    for ( const auto& s : e.sections ) names.push_back( s.name );
    CHECK( names == std::vector< std::string > { "", ".note.GNU-stack", ".symtab", ".strtab", ".shstrtab" } );
    CHECK( e.section( ".note.GNU-stack" ).flags == 0 );
    CHECK( e.section( ".note.GNU-stack" ).size == 0 );
    CHECK( e.section( ".symtab" ).info == 1 );
    CHECK( e.symbols( ) == std::vector< ElfSymbol > { { } } );
}

TEST_CASE( "elf output puts local symbols first and renumbers relocations", "[elf]" )
{
    object::Object o;
    const auto     text = o.add_section( ".text", SectionKind::Text, 16 );
    const auto     data = o.add_section( ".data", SectionKind::Data, 32 );
    const auto     bss  = o.add_section( ".bss", SectionKind::UninitialisedData, 8 );
    ( void ) o.append( text, std::vector< uint8_t >( 20, 0x90 ), 16 );
    ( void ) o.append( data, std::vector< uint8_t >( 24, 0 ), 32 );
    ( void ) o.reserve( bss, 100, 8 );
    const auto f   = o.add_symbol( { .name = "f", .scope = SymbolScope::Global, .section = text, .value = 4, .is_function = true, .size = 16 } );
    const auto ext = o.add_symbol( { .name = "ext", .scope = SymbolScope::Undefined, .is_function = true } );
    const auto d   = o.add_symbol( { .name = "d", .scope = SymbolScope::Local, .section = data, .value = 8, .size = 16 } );
    o.add_reloc( text, { 1, ext, RelocationKind::Rel32, -4 } );
    o.add_reloc( text, { 6, d, RelocationKind::Rel32, 3 } );
    o.add_reloc( data, { 16, f, RelocationKind::Abs64, 7 } );

    const Elf e { object::elf::write( o ) };
    CHECK( e.symbols( )
           == std::vector< ElfSymbol > { { }, { "d", 0, 1, 2, 8, 16 }, { "f", 1, 2, 1, 4, 16 }, { "ext", 1, 0, 0, 0, 0 } } );
    CHECK( e.section( ".symtab" ).info == 2 );
    CHECK( e.relas( ".rela.text" ) == std::vector< ElfRela > { { 1, 3, 4, -4 }, { 6, 1, 2, 3 } } );
    CHECK( e.relas( ".rela.data" ) == std::vector< ElfRela > { { 16, 2, 1, 7 } } );
    CHECK( e.section( ".rela.data" ).info == 2 );
    CHECK( e.sections.at( e.section( ".rela.data" ).link ).name == ".symtab" );
    CHECK( e.section( ".rela.data" ).type == 4 );
    CHECK( e.section( ".rela.data" ).entry_size == 24 );
    CHECK( e.section( ".symtab" ).type == 2 );
    CHECK( e.section( ".symtab" ).entry_size == 24 );
    CHECK( e.section( ".strtab" ).type == 3 );
    CHECK( e.section( ".text" ).flags == 6 );
    CHECK( e.section( ".data" ).flags == 3 );
    CHECK( e.section( ".data" ).align == 32 );
    CHECK( e.section( ".bss" ).type == 8 );
    CHECK( e.section( ".bss" ).size == 100 );
}

namespace
{
    [[nodiscard]] object::ObjectProduct build_program( )
    {
        ir::IRModule         irm;
        object::ObjectModule mod { object::ObjectBuilder { isa::lookup_host( ), "elf", object::ObjectFormat::Elf } };
        constexpr auto       cc = codegen::CallConv::SystemV;

        const auto strlen_id = *mod.declare_function( "strlen", module::Linkage::Import, { { Type::ptr }, Type::i64, cc } );
        const auto twice_id  = *mod.declare_function( "xiao_twice", module::Linkage::Local, { { Type::i64 }, Type::i64, cc } );
        const auto main_id   = *mod.declare_function( "main", module::Linkage::Export, { { }, Type::i32, cc } );
        const auto text_id   = *mod.declare_data( "xiao_text", module::Linkage::Local, false );
        const auto table_id  = *mod.declare_data( "xiao_table", module::Linkage::Local, false );
        const auto count_id  = *mod.declare_data( "xiao_count", module::Linkage::Export, true );
        const auto zeros_id  = *mod.declare_data( "xiao_zeros", module::Linkage::Local, true );

        module::DataDescription text, table, count, zeros;
        text.define( std::string_view { "..xiao!!\0", 9 } );
        table.define_zeroinit( 16 );
        table.write_function_addr( 0, mod.declare_func_in_data( twice_id, table ) );
        table.write_data_addr( 8, mod.declare_data_in_data( text_id, table ), 2 );
        table.set_align( 8 );
        const int64_t thirty = 30;
        count.define( std::span { reinterpret_cast< const uint8_t* >( &thirty ), 8 } );
        zeros.define_zeroinit( 64 );
        REQUIRE( mod.define_data( text_id, text ).has_value( ) );
        REQUIRE( mod.define_data( table_id, table ).has_value( ) );
        REQUIRE( mod.define_data( count_id, count ).has_value( ) );
        REQUIRE( mod.define_data( zeros_id, zeros ).has_value( ) );

        const auto define = [ & ]( const module::FuncId id, const auto& body )
        {
            const auto& decl = mod.declarations( ).get( id );
            auto&       fn   = *irm.get( irm.declare( decl.name, decl.sig.ret, std::span< const ir::AbiParam > { decl.sig.params }, cc ) );
            {
                ir::IRBuilder b { fn };
                body( b );
                b.finalise( );
            }
            REQUIRE( verify( fn ).empty( ) );
            codegen::Context ctx { fn };
            REQUIRE( mod.define_function( id, ctx ).has_value( ) );
        };

        define( twice_id,
                [ & ]( ir::IRBuilder& b )
                {
                    b.switch_to_block( b.add_block( { Type::i64 } ) );
                    b.ret( b.iadd( b.param( 0 ), b.param( 0 ) ) );
                } );
        define( main_id,
                [ & ]( ir::IRBuilder& b )
                {
                    b.switch_to_block( b.add_block( { } ) );
                    const auto at    = [ & ]( const module::DataId id ) { return b.symbol_value( Type::ptr, mod.declare_data_in_func( id, b ) ); };
                    const auto entry = at( table_id );
                    const auto len   = b.call( mod.declare_func_in_func( strlen_id, b ), Args { b.load( Type::ptr, entry, 8 ) } );
                    const auto dbl   = b.call_indirect( b.import_signature( { Type::i64 }, Type::i64, cc ), b.load( Type::ptr, entry ),
                                                        Args { len } );
                    const auto same  = b.isub( b.call( mod.declare_func_in_func( twice_id, b ), Args { len } ), dbl );
                    const auto sum   = b.iadd( b.iadd( dbl, same ), b.iadd( b.load( Type::i64, at( count_id ) ), b.load( Type::i64, at( zeros_id ), 56 ) ) );
                    b.ret( b.ireduce( Type::i32, sum ) );
                } );

        auto product = std::move( mod ).finish( );
        REQUIRE( product.has_value( ) );
        return std::move( *product );
    }
} // namespace

TEST_CASE( "elf objects use ELF section names and no Windows unwind info", "[elf][object]" )
{
    const Elf                  e { build_program( ).emit( ) };
    std::vector< std::string > names;
    for ( const auto& s : e.sections ) names.push_back( s.name );
    CHECK( names
           == std::vector< std::string > { "", ".rodata", ".data.rel.ro", ".data", ".bss", ".text", ".rela.data.rel.ro", ".rela.text",
                                           ".note.GNU-stack", ".symtab", ".strtab", ".shstrtab" } );
    CHECK( e.section( ".rodata" ).flags == 2 );
    CHECK( e.section( ".data.rel.ro" ).flags == 3 );
    for ( const auto& s : e.symbols( ) )
        if ( s.name == "main" || s.name == "xiao_twice" ) CHECK( s.size > 0 );
}

TEST_CASE( "an elf object links into a runnable executable", "[elf][link]" )
{
#if defined( _WIN32 )
    SKIP( "an elf object only links into an executable on linux" );
#else
    if ( std::system( "cc --version > /dev/null 2>&1" ) != 0 ) SKIP( "cc is not available" );

    const auto dir = std::filesystem::temp_directory_path( ) / "xiao_elf_link_test";
    std::filesystem::create_directories( dir );
    const auto obj = dir / "linktest.o";
    const auto exe = dir / "linktest";
    REQUIRE( build_program( ).write( obj ) );
    REQUIRE( std::system( std::format( "cc -no-pie -Wl,--fatal-warnings '{}' -o '{}'", obj.string( ), exe.string( ) ).c_str( ) ) == 0 );
    const auto raw = std::system( std::format( "'{}'", exe.string( ) ).c_str( ) );
    CHECK( WIFEXITED( raw ) );
    CHECK( WEXITSTATUS( raw ) == 42 );
    std::filesystem::remove_all( dir );
#endif
}
