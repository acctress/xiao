//
// Created by griffith on 18/10/2026.
//

#pragma once

#include <xiao/codegen/call_conv.hpp>
#include <xiao/support/arena.hpp>
#include <xiao/ir/extname.hpp>
#include <xiao/ir/block.hpp>
#include <xiao/ir/inst.hpp>
#include <xiao/ir/types.hpp>
#include <xiao/ir/refs.hpp>
#include <span>
#include <variant>

namespace xiao::ir
{
    //! @brief Function signature
    //! @returns The return type and a flat parameter type list.
    struct IRSig
    {
        RetTypes              ret { };
        std::span< AbiParam > params { };
        codegen::CallConv     cc { codegen::host_call_conv( ) };
    };

    //! @brief A function this function calls
    struct ExtFunc
    {
        ExternalName      name { };
        RetTypes          ret { };
        uint32_t          params_offset { };
        uint16_t          params_count { };
        codegen::CallConv cc { };
        bool              colocated { };
        bool              variadic { };
    };

    struct ExtSig
    {
        RetTypes          ret { };
        uint32_t          params_offset { };
        uint16_t          params_count { };
        codegen::CallConv cc { };
        bool              variadic { };
    };

    struct GlobalValueData
    {
        ExternalName name { };
        int64_t      offset { };
        bool         colocated { };
    };

    struct StackSlotData
    {
        uint32_t size { };
        uint8_t  align_shift { };
    };

    //! @brief Owns flat pools for one IR function,
    //! @note All are views into the owning IRModule's arena
    struct IRFunction
    {
        support::Arena*              arena { };
        StringRef                    name { };
        IRSig                        sig { };
        FunctionRef                  self { };
        std::span< IRBlock >         blocks { };
        std::span< IRInst >          insts { };
        std::span< ValueRef >        operands { };
        std::span< BlockRef >        succs { };
        std::span< Value >           values { };
        std::span< ValueRef >        block_params { };
        std::span< ExtFunc >         ext_funcs { };
        std::span< AbiParam >        ext_param_types { };
        std::span< GlobalValueData > global_values { };
        std::span< ExtSig >          signatures { };
        std::span< StackSlotData >   stack_slots { };
        std::span< uint32_t >        srclocs { };
    };

    //! @brief How many consecutive values `inst` defines, starting at `inst.result`
    [[nodiscard]] inline uint32_t result_count( const IRFunction& fn, const IRInst& inst ) noexcept
    {
        std::size_t n { 1 };
        if ( inst.op == IROp::call ) n = fn.ext_funcs[ inst.imm ].ret.size( );
        if ( inst.op == IROp::call_indirect ) n = fn.signatures[ inst.imm ].ret.size( );
        return n > 1 ? static_cast< uint32_t >( n ) : 1;
    }

    struct BranchArgs
    {
        std::span< const ValueRef > then_args { };
        std::span< const ValueRef > else_args { };
    };

    [[nodiscard]] inline BranchArgs branch_args( const IRFunction& fn, const IRBlock& block, const IRInst& term )
    {
        const auto ops = fn.operands.subspan( term.ops_offset, term.ops_count );
        switch ( term.op )
        {
            case IROp::br: return { .then_args = ops, .else_args = { } };
            case IROp::brif:
            {
                const auto& then_b = fn.blocks[ fn.succs[ block.succs_offset ].id ];
                const auto  rest   = ops.subspan( 1 );
                return { .then_args = rest.first( then_b.params_count ), .else_args = rest.subspan( then_b.params_count ) };
            }
            default: return { };
        }
    }
} // namespace xiao::ir
