#pragma once

#include <xiao/codegen/flags.hpp>
#include <xiao/codegen/machbuffer.hpp>
#include <xiao/codegen/machenv.hpp>
#include <xiao/codegen/vcode.hpp>
#include <xiao/ir/function.hpp>
#include <xiao/isa/x86/inst/inst.hpp>
#include <xiao/isa/x86/inst/regs.hpp>
#include <xiao/isa/x86/unwind.hpp>
#include <xiao/regalloc/regalloc.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

namespace xiao::x86_64
{
    struct FrameLayout
    {
        std::vector< PReg >                    saved { };
        std::vector< PReg >                    saved_xmm { };
        uint32_t                               xmm_save_base { };
        uint32_t                               stack_adjust { };
        bool                                   has_calls { };
        uint32_t                               spill_base { };
        std::array< std::array< PReg, 2 >, 2 > scratch { };
        std::vector< int32_t >                 slot_offsets { };
        int32_t                                incoming_base { };
        uint32_t                               probe_guard_size { };

        [[nodiscard]] int32_t spill_offset( const int32_t slot ) const noexcept
        { return static_cast< int32_t >( spill_base ) + slot * 8; }

        [[nodiscard]] FrameOffsets offsets( ) const noexcept
        { return FrameOffsets { .slots = slot_offsets, .incoming_base = incoming_base }; }
    };

    [[nodiscard]] inline FrameLayout compute_frame( const VCode< X86Inst >& vcode, const regalloc::Allocations& allocs,
                                                    const MachineEnv& env, const std::span< const ir::StackSlotData > slots = { },
                                                    const Flags& flags = { } )
    {
        FrameLayout frame { };

        const auto used = [ & ]( const PReg pr )
        {
            const auto holds = [ & ]( const regalloc::Allocation& a )
            {
                return a.is_reg( ) && a.preg == pr;
            };
            return std::ranges::any_of( allocs.ops, holds )
                || std::ranges::any_of( allocs.edits,
                                        [ & ]( const regalloc::Edit& e )
                                        {
                                            return holds( e.from ) || holds( e.to );
                                        } );
        };

        const auto clobbered_by_call = [ & ]( const PReg pr )
        {
            return std::ranges::any_of( vcode.insts,
                                        [ & ]( const X86Inst& i )
                                        {
                                            return std::ranges::contains( i.clobbers( ), pr );
                                        } );
        };

        std::array< bool, 2 > scratch_used { };
        for ( std::size_t o { 0 }; o < allocs.ops.size( ) && o < vcode.operands.size( ); ++o )
            if ( allocs.ops[ o ].is_spill( ) ) scratch_used[ static_cast< std::size_t >( vcode.operands[ o ].vreg( ).rc( ) ) ] = true;
        for ( const auto& e : allocs.edits )
            if ( e.vreg < vcode.vclasses.size( ) ) scratch_used[ static_cast< std::size_t >( vcode.vclasses[ e.vreg ] ) ] = true;

        const auto must_save = [ & ]( const PReg pr, const std::size_t c )
        {
            return used( pr ) || clobbered_by_call( pr ) || ( scratch_used[ c ] && std::ranges::contains( env.scratch[ c ], pr ) );
        };

        for ( const auto pr : env.non_preferred[ 0 ] )
            if ( must_save( pr, 0 ) ) frame.saved.push_back( pr );

        for ( const auto pr : env.non_preferred[ 1 ] )
            if ( must_save( pr, 1 ) ) frame.saved_xmm.push_back( pr );

        frame.has_calls = std::ranges::any_of( vcode.insts,
                                               []( const X86Inst& i )
                                               {
                                                   return i.is_call( );
                                               } );

        uint32_t outgoing { };
        for ( const auto& i : vcode.insts )
        {
            if ( const auto* c = i.inner.get_if< inst::Call >( ) ) outgoing = std::max( outgoing, c->info->stack_arg_bytes );
            if ( const auto* c = i.inner.get_if< inst::CallInd >( ) ) outgoing = std::max( outgoing, c->info->stack_arg_bytes );
        }

        uint32_t cursor = outgoing + 8 * allocs.spill_slots;

        frame.slot_offsets.reserve( slots.size( ) );
        for ( const auto& [ size, align_shift ] : slots )
        {
            assert( align_shift <= 4 && "[xiao::x86_64::compute_frame] stack slots aligned over 16 need stack realignment" );
            const uint32_t align = 1u << align_shift;
            cursor               = ( cursor + align - 1 ) & ~( align - 1 );
            frame.slot_offsets.push_back( static_cast< int32_t >( cursor ) );
            cursor += size;
        }

        if ( !frame.saved_xmm.empty( ) )
        {
            cursor               = ( cursor + 15 ) & ~15u;
            frame.xmm_save_base  = cursor;
            cursor              += 16 * static_cast< uint32_t >( frame.saved_xmm.size( ) );
        }

        const uint32_t base = ( cursor + 7 ) & ~7u;
        assert( base <= INT32_MAX - 4096 && "[xiao::x86_64::compute_frame] frame does not fit a 32 bit displacement" );

        if ( frame.has_calls || base > 0 )
        {
            const auto     pushed = static_cast< uint32_t >( 8 * frame.saved.size( ) );
            const uint32_t pad    = ( 8 + pushed + base ) % 16 == 0 ? 0 : 8;
            frame.stack_adjust    = base + pad;
        }

        frame.spill_base = outgoing;
        if ( flags.enable_probe_stack ) frame.probe_guard_size = 1u << flags.probe_stack_size_log2;
        frame.incoming_base = static_cast< int32_t >( frame.stack_adjust + 8 * frame.saved.size( ) + 8 );

        for ( std::size_t c = 0; c < 2; ++c )
        {
            assert( env.scratch[ c ].size( ) >= 2 && "[xiao::x86_64::compute_frame] need two scratch registers per class" );
            frame.scratch[ c ] = { env.scratch[ c ][ 0 ], env.scratch[ c ][ 1 ] };
        }

        return frame;
    }

    inline void emit_rsp_adjust( MachBuffer< LabelUse >& buf, const uint8_t ext, const uint32_t n )
    {
        const GprMem rsp { Reg::from_preg( RSP ) };
        const bool   sub = ext == 5;

        if ( fits_i8( n ) )
        {
            const auto imm = static_cast< int8_t >( n );
            if ( sub ) inst::subq_mi8 { rsp, imm }.emit( buf );
            else
                inst::addq_mi8 { rsp, imm }.emit( buf );
            return;
        }

        const auto imm = static_cast< int32_t >( n );
        if ( sub ) inst::subq_mi32 { rsp, imm }.emit( buf );
        else
            inst::addq_mi32 { rsp, imm }.emit( buf );
    }

    inline constexpr uint32_t k_probe_max_unroll = 4;

    [[nodiscard]] inline uint32_t probe_size( const FrameLayout& frame ) noexcept
    { return frame.stack_adjust + static_cast< uint32_t >( 8 * frame.saved.size( ) ) + ( frame.has_calls ? 8u : 0u ); }

    inline void emit_probe_stack_unroll( MachBuffer< LabelUse >& buf, const uint32_t guard, const uint32_t probe_count )
    {
        const GprMem top { AddressMode { .base = Reg::from_preg( RSP ) } };
        for ( uint32_t i { }; i < probe_count; ++i )
        {
            emit_rsp_adjust( buf, 5, guard );
            inst::movl_mi32 { top, 0 }.emit( buf );
        }

        emit_rsp_adjust( buf, 0, guard * probe_count );
    }

    inline void emit_probe_stack_loop( MachBuffer< LabelUse >& buf, const uint32_t guard, const uint32_t size )
    {
        constexpr auto tmp = Reg::from_preg( R11 );
        constexpr auto rsp = Reg::from_preg( RSP );
        const GprMem   top { AddressMode { .base = rsp } };
        const auto     probe_count = ( size + guard - 1 ) / guard;
        const auto     span        = guard * probe_count;

        inst::movq_mr { GprMem { tmp }, rsp }.emit( buf );
        inst::subq_mi32 { GprMem { tmp }, static_cast< int32_t >( span ) }.emit( buf );

        const auto loop = buf.new_label( );
        buf.bind_label( loop );

        emit_rsp_adjust( buf, 5, guard );
        inst::movl_mi32 { top, 0 }.emit( buf );
        inst::cmpq_rm { tmp, GprMem { rsp } }.emit( buf );
        emit_jcc( buf, cc_nibble( CC::NE ), loop );
        emit_rsp_adjust( buf, 0, span );
    }

    inline void emit_probe_stack( MachBuffer< LabelUse >& buf, const FrameLayout& frame )
    {
        const auto guard = frame.probe_guard_size;
        if ( guard == 0 ) return;

        const auto size        = probe_size( frame );
        const auto probe_count = size / guard;
        if ( probe_count == 0 ) return;

        if ( probe_count <= k_probe_max_unroll ) emit_probe_stack_unroll( buf, guard, probe_count );
        else
            emit_probe_stack_loop( buf, guard, size );
    }

    [[nodiscard]] inline AddressMode xmm_save_slot( const FrameLayout& frame, const std::size_t i ) noexcept
    { return AddressMode { .base = Reg::from_preg( RSP ), .disp = static_cast< int32_t >( frame.xmm_save_base + 16 * i ) }; }

    //! @returns The Windows x64 unwind info of the prologue, see `UnwindInfoBuilder::finish`
    inline std::vector< uint8_t > emit_prologue( MachBuffer< LabelUse >& buf, const FrameLayout& frame )
    {
        UnwindInfoBuilder unwind;
        const auto        at = [ &, start = buf.current_offset( ) ]
        {
            return static_cast< uint32_t >( buf.current_offset( ) - start );
        };

        emit_probe_stack( buf, frame );

        for ( const auto pr : frame.saved )
        {
            inst::pushq_r { Reg::from_preg( pr ) }.emit( buf );
            unwind.push( at( ), pr );
        }

        if ( frame.stack_adjust )
        {
            emit_rsp_adjust( buf, 5, frame.stack_adjust );
            unwind.alloc( at( ), frame.stack_adjust );
        }

        for ( std::size_t i { 0 }; i < frame.saved_xmm.size( ); ++i )
        {
            inst::movdqu_mr { XmmMem { xmm_save_slot( frame, i ) }, Reg::from_preg( frame.saved_xmm[ i ] ) }.emit( buf );
            unwind.save_xmm( at( ), frame.saved_xmm[ i ], static_cast< uint32_t >( frame.xmm_save_base + 16 * i ) );
        }

        return std::move( unwind ).finish( );
    }

    inline void emit_epilogue( MachBuffer< LabelUse >& buf, const FrameLayout& frame )
    {
        for ( std::size_t i { 0 }; i < frame.saved_xmm.size( ); ++i )
            inst::movdqu_rm { Reg::from_preg( frame.saved_xmm[ i ] ), XmmMem { xmm_save_slot( frame, i ) } }.emit( buf );

        if ( frame.stack_adjust ) emit_rsp_adjust( buf, 0, frame.stack_adjust );

        for ( const auto pr : std::views::reverse( frame.saved ) ) inst::popq_r { Reg::from_preg( pr ) }.emit( buf );
    }
} // namespace xiao::x86_64
