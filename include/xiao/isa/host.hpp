#pragma once

#include <xiao/codegen/flags.hpp>
#include <xiao/isa/x86/isa.hpp>
#include <memory>

namespace xiao::isa
{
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