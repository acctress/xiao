#pragma once

#include <xiao/codegen/isa.hpp>
#include <xiao/codegen/compiled.hpp>
#include <xiao/codegen/flags.hpp>
#include <xiao/ir/function.hpp>
#include <xiao/isa/x86/abi.hpp>
#include <xiao/isa/x86/emit.hpp>
#include <xiao/isa/x86/frame.hpp>
#include <xiao/isa/x86/lower.hpp>
#include <xiao/isa/x86/inst/regs.hpp>
#include <xiao/regalloc/regalloc.hpp>
#include <algorithm>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <expected>
#include <string_view>

namespace xiao::x86_64
{
    inline constexpr uint64_t k_max_stack_slot_bytes = uint64_t { 1 } << 30;

    [[nodiscard]] inline std::optional< std::string > exceeded_limit( const ir::IRFunction& fn )
    {
        uint64_t slots { };
        for ( const auto& s : fn.stack_slots )
        {
            const uint64_t align = uint64_t { 1 } << std::min< uint8_t >( s.align_shift, 32 );
            slots                = ( ( slots + align - 1 ) & ~( align - 1 ) ) + s.size;
        }
        if ( slots > k_max_stack_slot_bytes )
            return std::format( "stack slots need {} bytes, over the limit of {}", slots, k_max_stack_slot_bytes );

        const uint64_t vregs = uint64_t { Reg::pinned_count } + fn.values.size( ) + fn.operands.size( ) + fn.insts.size( );
        if ( vregs > VReg::max_index )
            return std::format( "function may need {} virtual registers, over the limit of {}", vregs, VReg::max_index );

        return std::nullopt;
    }

    [[nodiscard]] inline std::optional< std::string > unsupported_returns( const ir::IRFunction& fn )
    {
        constexpr std::string_view advice = "more than two integers or two floats; return the rest through an sret pointer";

        if ( !returns_fit( fn.sig.ret ) ) return std::format( "the function returns {}", advice );
        for ( auto i { 0uz }; i < fn.ext_funcs.size( ); ++i )
            if ( !returns_fit( fn.ext_funcs[ i ].ret ) ) return std::format( "fn{} returns {}", i, advice );
        for ( auto i { 0uz }; i < fn.signatures.size( ); ++i )
            if ( !returns_fit( fn.signatures[ i ].ret ) ) return std::format( "sig{} returns {}", i, advice );
        return std::nullopt;
    }

    struct X86Isa final : TargetIsa
    {
        X86Isa( ) = default;

        explicit X86Isa( const Flags& fgs ) noexcept : m_flags { fgs } { }

        [[nodiscard]] std::string_view name( ) const noexcept override
        { return "x86_64"; }

        [[nodiscard]] const Flags& flags( ) const noexcept override
        { return m_flags; }

        [[nodiscard]] CallConv default_cc( ) const noexcept override
        { return host_call_conv( ); }

        std::expected< CompiledCode, CodegenError > compile_function( ir::IRFunction& fn ) const override
        {
            if ( auto limit = exceeded_limit( fn ) )
                return std::unexpected(
                    CodegenError { .kind = CodegenError::Kind::ImplLimitExceeded, .messages = { std::move( *limit ) } } );

            if ( auto returns = unsupported_returns( fn ) )
                return std::unexpected( CodegenError { .kind = CodegenError::Kind::Unsupported, .messages = { std::move( *returns ) } } );

            const auto             env = env_for( fn.sig.cc );
            IRLowerer              lowerer { env, host_abi( ), flags( ) };
            auto                   vcode  = lowerer.lower( fn );
            const auto             allocs = regalloc::allocate( vcode, env );
            const auto             frame  = compute_frame( vcode, allocs, env, fn.stack_slots, flags( ) );
            MachBuffer< LabelUse > buf;
            emit( vcode, allocs, frame, buf );
            return std::move( buf ).finish( );
        }

    private:
        Flags m_flags { };
    };
} // namespace xiao::x86_64