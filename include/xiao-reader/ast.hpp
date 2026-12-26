#pragma once

#include <xiao-reader/lexer.hpp>
#include <xiao/codegen/call_conv.hpp>
#include <xiao/ir/inst.hpp>
#include <xiao/ir/types.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace xiao::reader::ast
{
    struct Int
    {
        uint64_t magnitude { };
        bool     negative { };
    };

    struct Operand
    {
        enum class Kind : uint8_t
        {
            value,
            integer,
            symbol
        };

        Kind             kind { };
        std::string_view name { };
        Int              integer { };
        int64_t          offset { };
        Location         loc { };
    };

    struct Target
    {
        std::string_view       block { };
        std::vector< Operand > args { };
        Location               loc { };
    };

    struct Inst
    {
        Location                        loc { };
        std::string_view                result { };
        std::vector< std::string_view > more_results { };
        ir::IROp                        op { };
        std::optional< ir::Type >       type { };
        std::vector< Operand >          args { };
        int64_t                         offset { };
        uint64_t                        imm { };
        Int                             integer { };
        std::string_view                callee { };
        bool                            colocated { };
        std::vector< Target >           targets { };
    };

    struct Param
    {
        std::string_view name { };
        ir::AbiParam     abi { };
        Location         loc { };
    };

    struct Block
    {
        std::string_view     label { };
        std::vector< Param > params { };
        std::vector< Inst >  insts { };
        Location             loc { };
    };

    struct Sig
    {
        std::vector< ir::AbiParam > params { };
        ir::RetTypes                ret { };
        codegen::CallConv           cc { codegen::host_call_conv( ) };
        bool                        variadic { };
    };

    struct Import
    {
        std::string_view name { };
        bool             colocated { };
        Sig              sig { };
        Location         loc { };
    };

    struct Slot
    {
        uint32_t size { };
        uint32_t align { 8 };
    };

    struct Function
    {
        std::string_view      name { };
        bool                  internal { };
        std::vector< Param >  params { };
        ir::RetTypes          ret { };
        codegen::CallConv     cc { codegen::host_call_conv( ) };
        std::vector< Sig >    sigs { };
        std::vector< Import > imports { };
        std::vector< Slot >   slots { };
        std::vector< Block >  blocks { };
        Location              loc { };
    };

    struct Declare
    {
        std::string_view name { };
        Sig              sig { };
        Location         loc { };
    };

    struct DataItem
    {
        struct Bytes
        {
            std::string bytes { };
        };

        struct Scalar
        {
            ir::Type type { };
            Int      value { };
        };

        struct Address
        {
            std::string_view name { };
            int64_t          offset { };
        };

        struct Zeros
        {
            uint64_t size { };
        };

        std::variant< Bytes, Scalar, Address, Zeros > item { };
        Location                                      loc { };
    };

    struct Data
    {
        std::string_view          name { };
        bool                      internal { };
        bool                      external { };
        bool                      writable { };
        std::vector< DataItem >   init { };
        std::optional< uint64_t > align { };
        Location                  loc { };
    };

    struct Module
    {
        std::vector< Function > functions { };
        std::vector< Declare >  declares { };
        std::vector< Data >     data { };
    };
} // namespace xiao::reader::ast