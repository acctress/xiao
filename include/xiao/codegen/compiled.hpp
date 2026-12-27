#pragma once

#include <xiao/codegen/reloc.hpp>
#include <xiao/ir/inst.hpp>
#include <cstdint>
#include <vector>

namespace xiao::codegen
{
    struct TrapSite
    {
        uint32_t     offset { };
        ir::TrapCode code { };
    };

    //! @brief Code from `offset` up to the next site comes from source location `loc`, or from none when it is `~0u`
    struct SrcLocSite
    {
        uint32_t offset { };
        uint32_t loc { };
    };

    //! @brief The output of the compiling function
    struct CompiledCode
    {
        std::vector< uint8_t >    code { };
        std::vector< Reloc >      relocs { };
        std::vector< TrapSite >   traps { };
        std::vector< SrcLocSite > srclocs { };
        std::vector< uint8_t >    unwind_info { };
        uint32_t                  alignment { 16 };
    };
} // namespace xiao::codegen