#pragma once

#include <xiao/codegen/machbuffer.hpp>
#include <xiao/isa/x86/frame.hpp>
#include <xiao/isa/x86/inst/inst.hpp>
#include <xiao/isa/x86/inst/regs.hpp>
#include <xiao/regalloc/moves.hpp>
#include <xiao/regalloc/regalloc.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <span>
#include <vector>

namespace xiao::x86_64
{
    [[nodiscard]] inline GprMem rsp_slot( const int32_t offset ) noexcept
    {
        return GprMem {
            AddressMode { .base = Reg::from_preg( RSP ), .disp = offset }
        };
    }

    [[nodiscard]] inline AddressMode rsp_addr( const int32_t offset ) noexcept
    { return AddressMode { .base = Reg::from_preg( RSP ), .disp = offset }; }

    inline void emit_spill_load( MachBuffer< LabelUse >& buf, const PReg dst, const int32_t offset )
    {
        if ( dst.rc( ) == RegClass::Float ) inst::movsd_rm { Reg::from_preg( dst ), rsp_addr( offset ) }.emit( buf );
        else
            inst::movq_rm { Reg::from_preg( dst ), rsp_slot( offset ) }.emit( buf );
    }

    inline void emit_spill_store( MachBuffer< LabelUse >& buf, const int32_t offset, const PReg src )
    {
        if ( src.rc( ) == RegClass::Float ) inst::movsd_mr { rsp_addr( offset ), Reg::from_preg( src ) }.emit( buf );
        else
            inst::movq_mr { rsp_slot( offset ), Reg::from_preg( src ) }.emit( buf );
    }

    inline void emit_move( MachBuffer< LabelUse >& buf, const FrameLayout& frame, const regalloc::Move& m, const RegClass rc )
    {
        const auto cls = static_cast< std::size_t >( rc );
        if ( m.from.is_reg( ) && m.to.is_reg( ) )
        {
            if ( rc == RegClass::Float )
                inst::movaps_rm { Reg::from_preg( m.to.preg ), XmmMem { Reg::from_preg( m.from.preg ) } }.emit( buf );
            else
                inst::movq_mr { GprMem { Reg::from_preg( m.to.preg ) }, Reg::from_preg( m.from.preg ) }.emit( buf );
        }
        else if ( m.from.is_reg( ) )
            emit_spill_store( buf, frame.spill_offset( m.to.slot ), m.from.preg );
        else if ( m.to.is_reg( ) )
            emit_spill_load( buf, m.to.preg, frame.spill_offset( m.from.slot ) );
        else
        {
            emit_spill_load( buf, frame.scratch[ cls ][ 1 ], frame.spill_offset( m.from.slot ) );
            emit_spill_store( buf, frame.spill_offset( m.to.slot ), frame.scratch[ cls ][ 1 ] );
        }
    }

    inline void emit_edits( MachBuffer< LabelUse >& buf, const FrameLayout& frame, const std::span< const RegClass > vclasses,
                            const std::span< const regalloc::Edit > edits )
    {
        for ( auto e = edits.begin( ); e != edits.end( ); )
        {
            std::array< std::vector< regalloc::Move >, 2 > groups;
            auto                                           end = e;
            for ( ; end != edits.end( ) && end->prio == e->prio; ++end )
                groups[ static_cast< std::size_t >( vclasses[ end->vreg ] ) ].push_back( { end->from, end->to } );

            for ( std::size_t c = 0; c < 2; ++c )
            {
                if ( groups[ c ].empty( ) ) continue;
                for ( const auto& m : regalloc::sequence_parallel_moves( std::move( groups[ c ] ),
                                                                         regalloc::Allocation { .preg = frame.scratch[ c ][ 0 ] } ) )
                    emit_move( buf, frame, m, static_cast< RegClass >( c ) );
            }
            e = end;
        }
    }

    struct MemoryOperand
    {
        AddressMode* mode { };

        void use( auto&, const PReg = PReg::invalid( ) ) noexcept { }

        void def( auto&, const PReg = PReg::invalid( ) ) noexcept { }

        void early_def( auto&, const PReg = PReg::invalid( ) ) noexcept { }

        void usedef( auto&, const PReg = PReg::invalid( ) ) noexcept { }

        void mem( AddressMode& m ) noexcept
        { mode = &m; }
    };

    [[nodiscard]] inline bool emit_three_spills( VCode< X86Inst >& vcode, const regalloc::Allocations& allocs, const FrameLayout& frame,
                                                 MachBuffer< LabelUse >& buf, const uint32_t i )
    {
        const auto [ off, cnt ] = vcode.operand_ranges[ i ];
        if ( cnt != 3 ) return false;
        for ( auto o { off }; o < off + 3; ++o )
            if ( const auto& op = vcode.operands[ o ];
                 !allocs.ops[ o ].is_spill( ) || op.kind( ) != OperandKind::Use || op.vreg( ).rc( ) != RegClass::Int )
                return false;

        const auto vreg = [ & ]( const uint32_t k )
        {
            return vcode.operands[ off + k ].vreg( ).index( );
        };
        if ( vreg( 0 ) == vreg( 1 ) || vreg( 1 ) == vreg( 2 ) || vreg( 0 ) == vreg( 2 ) ) return false;

        auto&         inst = vcode.insts[ i ];
        MemoryOperand found;
        inst.visit( found );
        if ( !found.mode || !found.mode->index.valid( ) ) return false;

        const auto [ addr, other ] = frame.scratch[ static_cast< std::size_t >( RegClass::Int ) ];
        const auto base            = found.mode->base.as_vreg( ).index( );
        const auto index           = found.mode->index.as_vreg( ).index( );

        std::vector< PReg > pregs;
        int32_t             value_slot { };
        for ( auto o { off }; o < off + 3; ++o )
        {
            const auto vr   = vcode.operands[ o ].vreg( ).index( );
            const auto slot = frame.spill_offset( allocs.ops[ o ].slot );
            pregs.push_back( vr == base ? addr : other );
            if ( vr == base ) emit_spill_load( buf, addr, slot );
            if ( vr == index ) emit_spill_load( buf, other, slot );
            if ( vr != base && vr != index ) value_slot = slot;
        }

        inst.apply_alloc( pregs );
        inst::leaq_rm { Reg::from_preg( addr ), *found.mode }.emit( buf );
        *found.mode = AddressMode { .base = Reg::from_preg( addr ) };
        emit_spill_load( buf, other, value_slot );
        inst.emit( buf );
        return true;
    }

    inline void emit( VCode< X86Inst >& vcode, const regalloc::Allocations& allocs, const FrameLayout& frame, MachBuffer< LabelUse >& buf )
    {
        struct Spilled
        {
            uint32_t vreg { };
            int32_t  slot { };
            PReg     scratch { };
            bool     reload { };
            bool     store { };
            bool     late { };
        };

        for ( uint32_t i { 0 }; i < vcode.blocks.size( ); ++i ) ( void ) buf.new_label( );

        buf.set_unwind_info( emit_prologue( buf, frame ) );

        std::vector< PReg > pregs;
        auto                edit = allocs.edits.begin( );

        for ( uint32_t bi { 0 }; bi < vcode.blocks.size( ); ++bi )
        {
            buf.bind_label( bi );

            const auto& block = vcode.blocks[ bi ];
            for ( uint32_t ii { 0 }; ii < block.insts_count; ++ii )
            {
                const auto i_idx        = block.insts_offset + ii;
                const auto [ off, cnt ] = vcode.operand_ranges[ i_idx ];
                buf.set_srcloc( vcode.srclocs[ i_idx ] );

                const auto edits_end = std::find_if( edit, allocs.edits.end( ),
                                                     [ & ]( const regalloc::Edit& e )
                                                     {
                                                         return e.point != regalloc::before( i_idx );
                                                     } );
                emit_edits( buf, frame, vcode.vclasses, std::span< const regalloc::Edit > { edit, edits_end } );
                edit = edits_end;

                if ( const auto* jmp = vcode.insts[ i_idx ].inner.get_if< inst::Jmp >( ); jmp && jmp->target.id == bi + 1 ) continue;

                if ( const auto* jcc = vcode.insts[ i_idx ].inner.get_if< inst::Jcc >( );
                     jcc && ( jcc->taken.id == bi + 1 || jcc->not_taken.id == bi + 1 ) )
                {
                    if ( jcc->not_taken.id == bi + 1 ) emit_jcc( buf, cc_nibble( jcc->cc ), jcc->taken.id );
                    else
                        emit_jcc( buf, cc_nibble( jcc->cc ) ^ 1, jcc->not_taken.id );
                    continue;
                }

                if ( vcode.insts[ i_idx ].as_move( ) && cnt == 2 )
                {
                    const auto& d = allocs.ops[ off ];
                    if ( const auto& s = allocs.ops[ off + 1 ];
                         d.is_spill( ) ? s.is_spill( ) && d.slot == s.slot : !s.is_spill( ) && d.preg == s.preg )
                        continue;
                }

                if ( emit_three_spills( vcode, allocs, frame, buf, i_idx ) ) continue;

                pregs.clear( );
                std::array< Spilled, 4 >     spills { };
                std::size_t                  n_spills { 0 };
                std::array< std::size_t, 2 > n_class { };

                for ( auto o { off }; o < off + cnt; ++o )
                {
                    const auto& a = allocs.ops[ o ];
                    if ( !a.is_spill( ) )
                    {
                        pregs.push_back( a.preg );
                        continue;
                    }

                    const auto& op = vcode.operands[ o ];
                    const auto  vr = op.vreg( ).index( );

                    Spilled* const used_end = spills.data( ) + n_spills;
                    Spilled*       s        = std::find_if( spills.data( ), used_end,
                                                            [ & ]( const Spilled& x )
                                                            {
                                                   return x.vreg == vr;
                                               } );
                    if ( s == used_end )
                    {
                        const auto cls  = static_cast< std::size_t >( op.vreg( ).rc( ) );
                        const bool late = op.kind( ) == OperandKind::Def && op.pos( ) == codegen::OperandPos::After;
                        if ( n_class[ cls ] == 2 )
                        {
                            const auto shared = std::find_if( spills.data( ), used_end,
                                                              [ & ]( const Spilled& x )
                                                              {
                                                                  return x.scratch.rc( ) == op.vreg( ).rc( )
                                                                      && ( late ? !x.store : op.kind( ) == OperandKind::Use && x.late );
                                                              } );
                            assert( shared != used_end
                                    && "[xiao::x86_64::emit] more than two spilled vregs of one class in one instruction" );
                            pregs.push_back( shared->scratch );
                            spills[ n_spills++ ] = Spilled { .vreg    = vr,
                                                             .slot    = a.slot,
                                                             .scratch = shared->scratch,
                                                             .reload  = !late,
                                                             .store   = late,
                                                             .late    = late };
                            continue;
                        }
                        spills[ n_spills ]
                            = Spilled { .vreg = vr, .slot = a.slot, .scratch = frame.scratch[ cls ][ n_class[ cls ]++ ], .late = late };
                        s = &spills[ n_spills++ ];
                    }

                    if ( op.kind( ) == OperandKind::Use || op.kind( ) == OperandKind::UseDef ) s->reload = true;
                    if ( op.kind( ) == OperandKind::Def || op.kind( ) == OperandKind::UseDef ) s->store = true;

                    pregs.push_back( s->scratch );
                }

                if ( vcode.insts[ i_idx ].is_term( ) == MachTerminator::Ret ) emit_epilogue( buf, frame );

                for ( std::size_t s { 0 }; s < n_spills; ++s )
                    if ( spills[ s ].reload ) emit_spill_load( buf, spills[ s ].scratch, frame.spill_offset( spills[ s ].slot ) );

                auto& inst = vcode.insts[ i_idx ];
                inst.apply_alloc( pregs );
                inst.resolve_frame( frame.offsets( ) );
                inst.emit( buf );

                for ( std::size_t s { 0 }; s < n_spills; ++s )
                    if ( spills[ s ].store ) emit_spill_store( buf, frame.spill_offset( spills[ s ].slot ), spills[ s ].scratch );
            }
        }

        buf.resolve_labels( );
    }

} // namespace xiao::x86_64
