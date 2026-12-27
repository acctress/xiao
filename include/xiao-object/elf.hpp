#pragma once

#include <xiao-object/byte_writer.hpp>
#include <xiao-object/object.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace xiao::object::elf
{
    //! Object file format: https://gabi.xinuos.com/elf/02-eheader.html
    inline constexpr uint16_t type_relocatable    = 1;
    inline constexpr uint16_t machine_x86_64      = 62;
    inline constexpr uint16_t file_header_size    = 64;
    inline constexpr uint16_t section_header_size = 64;
    inline constexpr uint64_t symbol_size         = 24;
    inline constexpr uint64_t rela_size           = 24;

    //! Section types and flags: https://gabi.xinuos.com/elf/03-sheader.html
    inline constexpr uint32_t sht_null     = 0;
    inline constexpr uint32_t sht_progbits = 1;
    inline constexpr uint32_t sht_symtab   = 2;
    inline constexpr uint32_t sht_strtab   = 3;
    inline constexpr uint32_t sht_rela     = 4;
    inline constexpr uint32_t sht_nobits   = 8;
    inline constexpr uint64_t shf_write    = 0x1;
    inline constexpr uint64_t shf_alloc    = 0x2;
    inline constexpr uint64_t shf_exec     = 0x4;
    inline constexpr uint64_t shf_info     = 0x40;

    //! Symbol bindings and types: https://gabi.xinuos.com/elf/05-symtab.html
    inline constexpr uint8_t stb_local  = 0;
    inline constexpr uint8_t stb_global = 1;
    inline constexpr uint8_t stt_notype = 0;
    inline constexpr uint8_t stt_object = 1;
    inline constexpr uint8_t stt_func   = 2;

    //! x86-64 relocation types: https://gitlab.com/x86-psABIs/x86-64-ABI, table "Relocation Types"
    inline constexpr uint32_t r_x86_64_64    = 1;
    inline constexpr uint32_t r_x86_64_pc32  = 2;
    inline constexpr uint32_t r_x86_64_plt32 = 4;

    [[nodiscard]] constexpr uint64_t section_flags( const SectionKind kind ) noexcept
    {
        switch ( kind )
        {
            case SectionKind::Text: return shf_alloc | shf_exec;
            case SectionKind::ReadOnlyData: return shf_alloc;
            case SectionKind::RelocatedReadOnlyData:
            case SectionKind::Data:
            case SectionKind::UninitialisedData: return shf_alloc | shf_write;
        }
        return 0;
    }

    [[nodiscard]] inline uint32_t relocation_type( const RelocationKind kind, const bool to_function ) noexcept
    {
        assert( kind != RelocationKind::ImageRel32 && "[xiao::object::elf] ELF has no image relative relocations" );
        if ( kind == RelocationKind::Abs64 ) return r_x86_64_64;
        return to_function ? r_x86_64_plt32 : r_x86_64_pc32;
    }

    class StringTable
    {
    public:
        [[nodiscard]] uint32_t add( const std::string_view s )
        {
            if ( s.empty( ) ) return 0;
            const auto offset = static_cast< uint32_t >( m_bytes.size( ) );
            m_bytes.insert( m_bytes.end( ), s.begin( ), s.end( ) );
            m_bytes.push_back( 0 );
            return offset;
        }

        [[nodiscard]] std::vector< uint8_t > take( ) &&
        { return std::move( m_bytes ); }

    private:
        std::vector< uint8_t > m_bytes { 0 };
    };

    struct OutputSection
    {
        std::string            name { };
        uint32_t               type { };
        uint64_t               flags { };
        std::vector< uint8_t > bytes { };
        uint64_t               size { };
        uint32_t               link { };
        uint32_t               info { };
        uint64_t               align { 1 };
        uint64_t               entry_size { };
    };

    [[nodiscard]] inline std::vector< uint8_t > write( const Object& obj )
    {
        const auto& sections = obj.sections( );
        const auto& symbols  = obj.symbols( );

        const auto relocated = std::ranges::count_if( sections,
                                                      []( const Section& s )
                                                      {
                                                          return !s.relocs.empty( );
                                                      } );
        const auto symtab    = static_cast< uint32_t >( 1 + sections.size( ) + static_cast< std::size_t >( relocated ) + 1 );
        assert( symtab + 3 < 0xFF00 && "[xiao::object::elf::write] too many sections" );

        StringTable             names;
        ByteWriter              symbol_bytes;
        std::vector< uint32_t > symbol_index( symbols.size( ) );
        uint32_t                next_symbol { 1 };
        uint32_t                first_global { 1 };

        symbol_bytes.zeros( symbol_size );
        for ( const bool locals : { true, false } )
        {
            for ( std::size_t i { 0 }; i < symbols.size( ); ++i )
            {
                const auto& s = symbols[ i ];
                if ( ( s.scope == SymbolScope::Local ) != locals ) continue;
                symbol_index[ i ] = next_symbol++;

                const bool defined = s.scope != SymbolScope::Undefined;
                const auto type    = !defined ? stt_notype : s.is_function ? stt_func : stt_object;
                symbol_bytes.u32( names.add( s.name ) );
                symbol_bytes.u8( static_cast< uint8_t >( ( locals ? stb_local : stb_global ) << 4 | type ) );
                symbol_bytes.u8( 0 );
                symbol_bytes.u16( static_cast< uint16_t >( defined ? s.section + 1 : 0 ) );
                symbol_bytes.u64( defined ? s.value : 0 );
                symbol_bytes.u64( s.size );
            }
            if ( locals ) first_global = next_symbol;
        }

        std::vector< OutputSection > out( 1 );
        out[ 0 ].align = 0;
        for ( const auto& s : sections )
        {
            assert( std::has_single_bit( s.align ) && "[xiao::object::elf::write] section alignment must be a power of two" );
            out.push_back( { .name  = s.name,
                             .type  = s.kind == SectionKind::UninitialisedData ? sht_nobits : sht_progbits,
                             .flags = section_flags( s.kind ),
                             .bytes = s.bytes,
                             .size  = s.size( ),
                             .align = s.align } );
        }

        for ( uint32_t i { 0 }; i < sections.size( ); ++i )
        {
            if ( sections[ i ].relocs.empty( ) ) continue;
            ByteWriter relas;
            for ( const auto& r : sections[ i ].relocs )
            {
                assert( r.symbol < symbols.size( ) && "[xiao::object::elf::write] relocation against an unknown symbol" );
                relas.u64( r.offset );
                relas.u64( uint64_t { symbol_index[ r.symbol ] } << 32 | relocation_type( r.kind, symbols[ r.symbol ].is_function ) );
                relas.u64( static_cast< uint64_t >( r.addend ) );
            }
            out.push_back( { .name       = ".rela" + sections[ i ].name,
                             .type       = sht_rela,
                             .flags      = shf_info,
                             .bytes      = std::move( relas ).take( ),
                             .link       = symtab,
                             .info       = i + 1,
                             .align      = 8,
                             .entry_size = rela_size } );
        }

        out.push_back( { .name = ".note.GNU-stack", .type = sht_progbits } );
        out.push_back( { .name       = ".symtab",
                         .type       = sht_symtab,
                         .bytes      = std::move( symbol_bytes ).take( ),
                         .link       = symtab + 1,
                         .info       = first_global,
                         .align      = 8,
                         .entry_size = symbol_size } );
        out.push_back( { .name = ".strtab", .type = sht_strtab, .bytes = std::move( names ).take( ) } );
        out.push_back( { .name = ".shstrtab", .type = sht_strtab } );

        StringTable             section_names;
        std::vector< uint32_t > name_offsets;
        for ( const auto& s : out ) name_offsets.push_back( section_names.add( s.name ) );
        out.back( ).bytes = std::move( section_names ).take( );

        std::vector< uint64_t > offsets;
        uint64_t                cursor { file_header_size };
        for ( auto& s : out )
        {
            if ( s.type != sht_nobits ) s.size = s.bytes.size( );
            if ( s.align > 1 ) cursor = ( cursor + s.align - 1 ) & ~( s.align - 1 );
            offsets.push_back( s.type == sht_null ? 0 : cursor );
            cursor += s.bytes.size( );
        }
        const auto headers = ( cursor + 7 ) & ~uint64_t { 7 };

        ByteWriter file;
        file.bytes( std::array< uint8_t, 16 > { 0x7F, 'E', 'L', 'F', 2, 1, 1 } );
        file.u16( type_relocatable );
        file.u16( machine_x86_64 );
        file.u32( 1 );
        file.u64( 0 );
        file.u64( 0 );
        file.u64( headers );
        file.u32( 0 );
        file.u16( file_header_size );
        file.u16( 0 );
        file.u16( 0 );
        file.u16( section_header_size );
        file.u16( static_cast< uint16_t >( out.size( ) ) );
        file.u16( static_cast< uint16_t >( out.size( ) - 1 ) );

        for ( std::size_t i { 1 }; i < out.size( ); ++i )
        {
            file.pad_to( offsets[ i ] );
            file.bytes( out[ i ].bytes );
        }

        file.pad_to( headers );
        for ( std::size_t i { 0 }; i < out.size( ); ++i )
        {
            const auto& s = out[ i ];
            file.u32( name_offsets[ i ] );
            file.u32( s.type );
            file.u64( s.flags );
            file.u64( 0 );
            file.u64( offsets[ i ] );
            file.u64( s.size );
            file.u32( s.link );
            file.u32( s.info );
            file.u64( s.align );
            file.u64( s.entry_size );
        }
        return std::move( file ).take( );
    }
} // namespace xiao::object::elf