#pragma once

#include <xiao/codegen/flags.hpp>
#include <xiao/isa/x86/isa.hpp>
#include <cstdint>
#include <memory>

namespace xiao::isa
{
    namespace detail
    {
        struct Cpuid
        {
            uint32_t eax { };
            uint32_t ebx { };
            uint32_t ecx { };
            uint32_t edx { };
        };

        [[nodiscard]] inline Cpuid cpuid( const uint32_t l ) noexcept
        {
            Cpuid cpu { .eax = l };
            asm volatile( "cpuid"
                          : "+a"( cpu.eax ), "=b"( cpu.ebx ), "+c"( cpu.ecx ), "=d"( cpu.edx ) );
            return cpu;
        }
    } // namespace detail

    //! @brief `flags` with every instruction set extension of the current machine enabled
    [[nodiscard]] inline codegen::Flags host_flags( codegen::Flags flags = { } ) noexcept
    {
        const auto has = []( const uint32_t reg, const uint32_t bit )
        {
            return ( reg >> bit & 1 ) != 0;
        };

        const auto basic    = detail::cpuid( 0 ).eax;
        const auto extended = detail::cpuid( 0x80000000 ).eax;
        const auto feats    = detail::cpuid( 1 ).ecx;

        flags.has_sse41  = has( feats, 19 );
        flags.has_popcnt = has( feats, 23 );
        flags.has_bmi1   = basic >= 7 && has( detail::cpuid( 7 ).ebx, 3 );
        flags.has_lzcnt  = extended >= 0x80000001 && has( detail::cpuid( 0x80000001 ).ecx, 5 );

        return flags;
    }

    //! @brief The ISA for the current machine
    [[nodiscard]] inline std::unique_ptr< codegen::TargetIsa > lookup_host( const codegen::Flags& flags = { } )
    {
#if defined( _M_X64 ) || defined( __x86_64__ )
        return std::make_unique< x86_64::X86Isa >( flags );
#else
#error "xiao: no ISA for this architecture"
#endif
    }
} // namespace xiao::isa