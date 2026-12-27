#pragma once

#include <xiao/codegen/context.hpp>
#include <xiao/codegen/reloc.hpp>
#include <xiao/module/module.hpp>
#include <xiao-jit/builder.hpp>
#include <xiao-jit/memory.hpp>
#include <xiao-jit/unwind.hpp>

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace xiao::jit
{
    //! @brief What `JITModule::lookup_address` knows about an address in compiled code
    struct CodeLocation
    {
        module::FuncId                func { };
        uint32_t                      offset { };
        std::optional< ir::TrapCode > trap { };
        std::optional< uint32_t >     srcloc { };
    };

    class JITModule final : public module::Module
    {
    public:
        static constexpr uint64_t readonly_data_alignment = 1;
        static constexpr uint64_t writable_data_alignment = 8;

        explicit JITModule( JITBuilder builder ) : m_builder { std::move( builder ) } { }

        JITModule( const JITModule& )             = delete;
        JITModule& operator= ( const JITModule& ) = delete;

        [[nodiscard]] const codegen::TargetIsa& isa( ) const noexcept override
        { return *m_builder.m_isa; }

        [[nodiscard]] const module::ModuleDeclarations& declarations( ) const noexcept override
        { return m_decls; }

        [[nodiscard]] std::expected< module::FuncId, module::ModuleError >
            declare_function( const std::string_view name, const module::Linkage linkage, const module::Signature& sig ) override
        {
            auto id = m_decls.declare_function( name, linkage, sig );
            if ( id && m_compiled.size( ) <= id->id ) m_compiled.resize( id->id + 1 );
            return id;
        }

        [[nodiscard]] std::expected< module::DataId, module::ModuleError >
            declare_data( const std::string_view name, const module::Linkage linkage, const bool writable ) override
        {
            auto id = m_decls.declare_data( name, linkage, writable );
            if ( id && m_data.size( ) <= id->id ) m_data.resize( id->id + 1 );
            return id;
        }

        [[nodiscard]] std::expected< void, module::ModuleError > define_function( const module::FuncId id, codegen::Context& ctx ) override
        {
            assert( id.id < m_compiled.size( ) && "[xiao::jit::JITModule::define_function] undeclared FuncId" );

            if ( m_decls.get( id ).linkage == module::Linkage::Import )
                return std::unexpected( module::ModuleError::InvalidImportDefinition );
            if ( m_compiled[ id.id ] ) return std::unexpected( module::ModuleError::DuplicateDefinition );

            const auto compiled = ctx.compile( isa( ) );
            if ( !compiled ) return std::unexpected( module::ModuleError::CompilationFailed );

            const auto& [ code, relocs, traps, srclocs, unwind_info, alignment ] = **compiled;
            const bool unwinds                                                   = registers_unwind_info && !unwind_info.empty( );
            const auto info_at                                                   = ( code.size( ) + 3 ) & ~std::size_t { 3 };
            const auto ptr = m_code.allocate( unwinds ? info_at + unwind_info.size( ) : code.size( ), alignment );
            if ( !ptr ) return std::unexpected( ptr.error( ) );

            std::memcpy( *ptr, code.data( ), code.size( ) );
            if ( unwinds )
            {
                std::memcpy( *ptr + info_at, unwind_info.data( ), unwind_info.size( ) );
                m_pending_unwind.push_back( { *ptr, static_cast< uint32_t >( code.size( ) ), *ptr + info_at } );
            }

            m_compiled[ id.id ]
                = Blob { .ptr = *ptr, .size = code.size( ), .relocs = relocs, .traps = traps, .srclocs = srclocs, .finalised = false };
            m_pending_funcs.push_back( id );
            return { };
        }

        [[nodiscard]] std::expected< void, module::ModuleError > define_data( const module::DataId           id,
                                                                              const module::DataDescription& data ) override
        {
            assert( id.id < m_data.size( ) && "[xiao::jit::JITModule::define_data] undeclared DataId" );

            const auto& decl = m_decls.get( id );
            if ( decl.linkage == module::Linkage::Import ) return std::unexpected( module::ModuleError::InvalidImportDefinition );
            if ( m_data[ id.id ] ) return std::unexpected( module::ModuleError::DuplicateDefinition );
            if ( std::holds_alternative< std::monostate >( data.init( ) ) )
                return std::unexpected( module::ModuleError::UninitialisedData );

            auto&      memory = decl.writable ? m_writable : m_readonly;
            const auto align  = data.align( ).value_or( decl.writable ? writable_data_alignment : readonly_data_alignment );
            const auto size   = data.size( );

            const auto ptr = memory.allocate( size, align );
            if ( !ptr ) return std::unexpected( ptr.error( ) );

            if ( const auto* bytes = std::get_if< std::vector< uint8_t > >( &data.init( ) ) )
                std::memcpy( *ptr, bytes->data( ), bytes->size( ) );
            else
                std::memset( *ptr, 0, size );

            std::vector< codegen::Reloc > relocs;
            for ( const auto& r : data.function_relocs( ) )
                relocs.push_back(
                    { .offset = r.offset, .kind = codegen::RelocKind::Abs8, .target = data.function_decls( )[ r.func.id ], .addend = 0 } );
            for ( const auto& r : data.data_relocs( ) )
                relocs.push_back( { .offset = r.offset,
                                    .kind   = codegen::RelocKind::Abs8,
                                    .target = data.data_decls( )[ r.data.id ],
                                    .addend = r.addend } );

            m_data[ id.id ] = Blob { .ptr = *ptr, .size = size, .relocs = std::move( relocs ), .finalised = false };
            m_pending_data.push_back( id );
            return { };
        }

        [[nodiscard]] std::expected< void, module::ModuleError > finalise_definitions( )
        {
            for ( const auto [ id ] : m_pending_funcs )
                if ( const auto r = perform_relocations( *m_compiled[ id ] ); !r ) return r;
            for ( const auto [ id ] : m_pending_data )
                if ( const auto r = perform_relocations( *m_data[ id ] ); !r ) return r;

            for ( const auto [ id ] : m_pending_funcs )
            {
                m_compiled[ id ]->finalised = true;
                m_by_address.emplace( m_compiled[ id ]->ptr, module::FuncId { id } );
            }
            for ( const auto [ id ] : m_pending_data ) m_data[ id ]->finalised = true;
            m_pending_funcs.clear( );
            m_pending_data.clear( );

            if ( const auto r = m_code.finalise( ); !r ) return r;
            if ( const auto r = m_readonly.finalise( ); !r ) return r;
            if ( const auto r = m_writable.finalise( ); !r ) return r;
            return m_unwind.add( std::exchange( m_pending_unwind, { } ) );
        }

        template < typename F >
        [[nodiscard]] F* get_finalised_function( const module::FuncId id ) const
        {
            assert( id.id < m_compiled.size( ) && m_compiled[ id.id ] && m_compiled[ id.id ]->finalised
                    && "[xiao::jit::JITModule::get_finalised_function] function not defined and finalised" );
            return reinterpret_cast< F* >( m_compiled[ id.id ]->ptr );
        }

        //! @brief Find the finalised function that contains `address`, and the trap and source location there
        //! @note For a return address, pass the address minus one, so that the result describes the call
        [[nodiscard]] std::optional< CodeLocation > lookup_address( const void* const address ) const noexcept
        {
            const auto* pc    = static_cast< const std::byte* >( address );
            const auto  after = m_by_address.upper_bound( pc );
            if ( after == m_by_address.begin( ) ) return std::nullopt;

            const auto [ start, func ] = *std::prev( after );
            const auto& blob           = *m_compiled[ func.id ];
            if ( pc >= start + blob.size ) return std::nullopt;

            CodeLocation where { .func = func, .offset = static_cast< uint32_t >( pc - start ) };

            if ( const auto trap = std::ranges::lower_bound( blob.traps, where.offset, { }, &codegen::TrapSite::offset );
                 trap != blob.traps.end( ) && trap->offset == where.offset )
                where.trap = trap->code;

            if ( const auto next = std::ranges::upper_bound( blob.srclocs, where.offset, { }, &codegen::SrcLocSite::offset );
                 next != blob.srclocs.begin( ) && std::prev( next )->loc != ~0u )
                where.srcloc = std::prev( next )->loc;
            return where;
        }

        [[nodiscard]] std::span< std::byte > get_finalised_data( const module::DataId id ) const
        {
            assert( id.id < m_data.size( ) && m_data[ id.id ] && m_data[ id.id ]->finalised
                    && "[xiao::jit::JITModule::get_finalised_data] data not defined and finalised" );
            return { m_data[ id.id ]->ptr, m_data[ id.id ]->size };
        }

    private:
        struct Blob
        {
            std::byte*                         ptr { };
            std::size_t                        size { };
            std::vector< codegen::Reloc >      relocs { };
            std::vector< codegen::TrapSite >   traps { };
            std::vector< codegen::SrcLocSite > srclocs { };
            bool                               finalised { };
        };

        [[nodiscard]] const void* lookup_symbol( const std::string_view name ) const
        {
            if ( const auto iter = m_builder.m_symbols.find( name ); iter != m_builder.m_symbols.end( ) ) return iter->second;

            for ( auto iter = m_builder.m_lookup_fns.rbegin( ); iter != m_builder.m_lookup_fns.rend( ); ++iter )
                if ( const auto p = ( *iter )( name ) ) return p;

            return nullptr;
        }

        [[nodiscard]] std::expected< const void*, module::ModuleError > address_of( const ir::ExternalName name ) const
        {
            const auto resolve = [ & ]( const auto& decl, const auto& blobs,
                                        const module::ModuleError undefined ) -> std::expected< const void*, module::ModuleError >
            {
                if ( decl.linkage == module::Linkage::Import )
                {
                    if ( const auto p = lookup_symbol( decl.name ) ) return p;
                    return std::unexpected( module::ModuleError::SymbolNotFound );
                }
                if ( name.index >= blobs.size( ) || !blobs[ name.index ] ) return std::unexpected( undefined );
                return blobs[ name.index ]->ptr;
            };

            if ( name.ns == ir::extns::function )
                return resolve( m_decls.get( module::FuncId { name.index } ), m_compiled, module::ModuleError::UndefinedFunction );

            assert( name.ns == ir::extns::data && "[xiao::jit::JITModule::address_of] unknown name namespace" );
            return resolve( m_decls.get( module::DataId { name.index } ), m_data, module::ModuleError::UndefinedData );
        }

        [[nodiscard]] std::expected< void, module::ModuleError > perform_relocations( const Blob& blob ) const
        {
            for ( const auto& r : blob.relocs )
            {
                const auto target = address_of( r.target );
                if ( !target ) return std::unexpected( target.error( ) );

                auto* const site = blob.ptr + r.offset;
                const auto  addr = reinterpret_cast< std::intptr_t >( *target );

                switch ( r.kind )
                {
                    case codegen::RelocKind::Abs8:
                    {
                        const auto v = static_cast< uint64_t >( addr + r.addend );
                        std::memcpy( site, &v, sizeof v );
                        break;
                    }
                    case codegen::RelocKind::X86CallPCRel4:
                    case codegen::RelocKind::X86PCRel4:
                    {
                        const auto diff = addr + r.addend - reinterpret_cast< std::intptr_t >( site );
                        if ( diff < std::numeric_limits< int32_t >::min( ) || diff > std::numeric_limits< int32_t >::max( ) )
                            return std::unexpected( module::ModuleError::RelocOutOfRange );

                        const auto v = static_cast< int32_t >( diff );
                        std::memcpy( site, &v, sizeof v );
                        break;
                    }
                }
            }

            return { };
        }

        JITBuilder                                   m_builder;
        module::ModuleDeclarations                   m_decls { };
        Region                                       m_region { };
        Memory                                       m_code { Protection::Executable, &m_region };
        Memory                                       m_readonly { Protection::ReadOnly, &m_region };
        Memory                                       m_writable { Protection::Writable, &m_region };
        std::vector< std::optional< Blob > >         m_compiled { };
        std::vector< std::optional< Blob > >         m_data { };
        std::vector< module::FuncId >                m_pending_funcs { };
        std::vector< module::DataId >                m_pending_data { };
        std::map< const std::byte*, module::FuncId > m_by_address { };
        std::vector< UnwindEntry >                   m_pending_unwind { };
        UnwindTables                                 m_unwind { };
    };
} // namespace xiao::jit
