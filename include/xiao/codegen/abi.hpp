#pragma once

#include <xiao/codegen/reg.hpp>
#include <xiao/ir/types.hpp>
#include <xiao/codegen/call_conv.hpp>

#include <cstdint>
#include <span>
#include <variant>
#include <vector>

namespace xiao::codegen
{
    struct StackStruct
    {
        int32_t  offset { };
        uint32_t size { };
    };

    //! @brief A single solved argument or return location
    struct ArgLoc
    {
        std::variant< PReg, int32_t, StackStruct > slot;
        ir::Type                                   ty;

        [[nodiscard]] bool is_reg( ) const noexcept
        { return std::holds_alternative< PReg >( slot ); }

        [[nodiscard]] bool is_stack( ) const noexcept
        { return std::holds_alternative< int32_t >( slot ); }

        [[nodiscard]] PReg reg( ) const noexcept
        { return std::get< PReg >( slot ); }

        [[nodiscard]] int32_t stack_offset( ) const noexcept
        { return std::get< int32_t >( slot ); }

        [[nodiscard]] bool is_struct( ) const noexcept
        { return std::holds_alternative< StackStruct >( slot ); }

        [[nodiscard]] StackStruct stack_struct( ) const noexcept
        { return std::get< StackStruct >( slot ); }
    };

    //! @brief Resolved ABI assignment for one function signature
    struct ABISig
    {
        std::vector< ArgLoc > params;
        std::vector< ArgLoc > rets;
        uint32_t              stack_arg_bytes { };
        uint32_t              stack_align { 16 };
    };

    //! @brief Interface for ABI resolution
    struct ABISpec
    {
        virtual ~ABISpec( ) = default;

        [[nodiscard]] virtual ABISig compute( CallConv cc, std::span< const ir::AbiParam > params, std::span< const ir::Type > rets ) const
            = 0;
    };

} // namespace xiao::codegen