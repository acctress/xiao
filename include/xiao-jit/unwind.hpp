#pragma once

#include <xiao-jit/memory.hpp>
#include <xiao/module/module.hpp>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <utility>
#include <vector>

namespace xiao::jit
{
    struct UnwindEntry
    {
        const std::byte* code { };
        uint32_t         code_size { };
        const std::byte* info { };
    };

#if defined( _WIN32 )
    inline constexpr bool registers_unwind_info = true;

    //! @brief Tells Windows how to unwind through compiled functions, until it is destroyed
    class UnwindTables
    {
    public:
        UnwindTables( ) = default;

        UnwindTables( const UnwindTables& )             = delete;
        UnwindTables& operator= ( const UnwindTables& ) = delete;

        ~UnwindTables( )
        {
            for ( auto& table : m_tables ) RtlDeleteFunctionTable( table.data( ) );
        }

        [[nodiscard]] std::expected< void, module::ModuleError > add( std::vector< UnwindEntry > entries )
        {
            std::ranges::sort( entries, { }, &UnwindEntry::code );

            for ( auto first = entries.begin( ); first != entries.end( ); )
            {
                const auto* base = first->code;
                const auto  rva  = [ base ]( const std::byte* p )
                {
                    return static_cast< DWORD >( p - base );
                };
                const auto last = std::find_if( first, entries.end( ),
                                                [ base ]( const UnwindEntry& e )
                                                {
                                                    return e.info - base > std::numeric_limits< uint32_t >::max( );
                                                } );

                std::vector< RUNTIME_FUNCTION > table;
                for ( ; first != last; ++first )
                {
                    RUNTIME_FUNCTION f { };
                    f.BeginAddress      = rva( first->code );
                    f.EndAddress        = rva( first->code + first->code_size );
                    f.UnwindInfoAddress = rva( first->info );
                    table.push_back( f );
                }

                if ( !RtlAddFunctionTable( table.data( ), table.size( ), reinterpret_cast< DWORD64 >( base ) ) )
                    return std::unexpected( module::ModuleError::AllocationFailed );
                m_tables.push_back( std::move( table ) );
            }
            return { };
        }

    private:
        std::vector< std::vector< RUNTIME_FUNCTION > > m_tables { };
    };
#else
    inline constexpr bool registers_unwind_info = false;

    class UnwindTables
    {
    public:
        [[nodiscard]] std::expected< void, module::ModuleError > add( const std::vector< UnwindEntry >& ) noexcept
        { return { }; }
    };
#endif

} // namespace xiao::jit