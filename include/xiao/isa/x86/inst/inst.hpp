#pragma once

#include <xiao/codegen/machbuffer.hpp>
#include <xiao/codegen/machinst.hpp>
#include <xiao/codegen/operand.hpp>
#include <xiao/codegen/reg.hpp>
#include <xiao/isa/x86/inst/gen/insts.hpp>
#include <xiao/ir/types.hpp>

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace xiao::x86_64
{
    struct FrameResolver
    {
        const FrameOffsets& offsets;

        void use( auto&, const PReg = PReg::invalid( ) ) noexcept { }

        void def( auto&, const PReg = PReg::invalid( ) ) noexcept { }

        void early_def( auto&, const PReg = PReg::invalid( ) ) noexcept { }

        void usedef( auto&, const PReg = PReg::invalid( ) ) noexcept { }

        void mem( AddressMode& m ) const noexcept
        {
            switch ( m.amode_kind )
            {
                case AmodeKind::Real: return;
                case AmodeKind::OutgoingArg: break;
                case AmodeKind::IncomingArg: m.disp += offsets.incoming_base; break;
                case AmodeKind::Slot:
                    assert( m.slot >= 0 && static_cast< std::size_t >( m.slot ) < offsets.slots.size( )
                            && "[xiao::x86_64::resolve_frame] stack slot without a frame offset" );
                    m.disp += offsets.slots[ static_cast< std::size_t >( m.slot ) ];
                    break;
            }

            m.base       = Reg::from_preg( RSP );
            m.amode_kind = AmodeKind::Real;
        }
    };

    struct MirPrinter
    {
        std::string defs { };
        std::string uses { };
        uint32_t    def_count { };
        uint32_t    mem_regs { };
        bool        implicit { };

        [[nodiscard]] static std::string fmt_reg( const Reg r, const PReg fixed = PReg::invalid( ) )
        {
            if ( !r.valid( ) ) return "$noreg";
            if ( r.is_physical( ) ) return std::format( "${}", preg_name( r.as_preg( ) ) );

            const auto text = std::format( "%{}:{}", r.as_vreg( ).index( ), r.rc( ) == RegClass::Int ? "gr64" : "vr128" );
            return fixed.valid( ) ? std::format( "{}(fixed ${})", text, preg_name( fixed ) ) : text;
        }

        static void append( std::string& list, const std::string_view text )
        {
            if ( !list.empty( ) ) list += ", ";
            list += text;
        }

        void use( const Reg r, const PReg fixed = PReg::invalid( ) )
        {
            if ( mem_regs )
            {
                --mem_regs;
                return;
            }
            if ( r.valid( ) ) append( uses, ( implicit ? "implicit " : "" ) + fmt_reg( r, fixed ) );
        }

        void def( const Reg r, const PReg fixed = PReg::invalid( ) )
        {
            if ( !r.valid( ) ) return;
            if ( implicit ) return append( uses, "implicit-def " + fmt_reg( r, fixed ) );
            append( defs, fmt_reg( r, fixed ) );
            ++def_count;
        }

        void early_def( const Reg r, const PReg fixed = PReg::invalid( ) )
        {
            if ( !r.valid( ) ) return;
            append( defs, "early-clobber " + fmt_reg( r, fixed ) );
            ++def_count;
        }

        void usedef( const Reg r, const PReg fixed = PReg::invalid( ) )
        {
            if ( !r.valid( ) ) return;
            append( uses, std::format( "{}(tied-def {})", fmt_reg( r, fixed ), def_count ) );
            def( r, fixed );
        }

        void mem( const AddressMode& m )
        {
            std::string base;
            switch ( m.amode_kind )
            {
                case AmodeKind::Real: base = fmt_reg( m.base ); break;
                case AmodeKind::IncomingArg: base = "%fixed-stack.0"; break;
                case AmodeKind::OutgoingArg: base = "$rsp"; break;
                case AmodeKind::Slot: base = std::format( "%stack.{}", m.slot ); break;
            }
            append( uses, std::format( "{}, {}, {}, {}, $noreg", base, 1u << m.scale, fmt_reg( m.index ), m.disp ) );
            mem_regs = 2;
        }

        void attr( const auto& value )
        { append( uses, std::format( "{}", value ) ); }

        void attr( const CC cc )
        { append( uses, x86_64::to_string( cc ) ); }

        void attr( const BlockId block )
        { append( uses, std::format( "%bb.{}", block.id ) ); }

        void attr( const std::vector< BlockId >& blocks )
        {
            for ( const auto block : blocks ) attr( block );
        }

        void attr( const ir::ExternalName& name, const int64_t offset = 0 )
        { append( uses, std::format( "@u{}:{}{}", name.ns, name.index, offset ? std::format( "{:+}", offset ) : std::string { } ) ); }
    };

    struct X86Inst : MachInst< X86Inst, LabelUse >
    {
        inst::MInst inner;

        template < inst::member I >
        X86Inst( I&& i ) : inner { std::forward< I >( i ) }
        {
        }

        void visit( this auto& self, auto& v )
        {
            self.inner.dispatch(
                [ & ]( auto& i )
                {
                    i.visit( v );
                } );
        }

        void resolve_frame( const FrameOffsets& offsets ) noexcept
        {
            FrameResolver resolver { offsets };
            visit( resolver );
        }

        [[nodiscard]] MachTerminator is_term( ) const noexcept
        {
            if ( inner.is< inst::ret >( ) || inner.is< inst::Rets >( ) ) return MachTerminator::Ret;
            if ( inner.is< inst::Jmp >( ) || inner.is< inst::Jcc >( ) || inner.is< inst::JmpTable >( ) ) return MachTerminator::Branch;
            return MachTerminator::None;
        }

        [[nodiscard]] bool is_call( ) const noexcept
        { return inner.is< inst::Call >( ) || inner.is< inst::CallInd >( ); }

        [[nodiscard]] std::optional< std::pair< Reg, Reg > > as_move( ) const noexcept
        {
            if ( const auto* mov = inner.get_if< inst::movq_mr >( ) )
                if ( const auto* dst = std::get_if< Reg >( &mov->dst.value ) ) return std::pair { *dst, mov->src };
            if ( const auto* mov = inner.get_if< inst::movaps_rm >( ) )
                if ( const auto* src = std::get_if< Reg >( &mov->src.value ) ) return std::pair { mov->dst, *src };
            return std::nullopt;
        }

        [[nodiscard]] std::span< const PReg > clobbers( ) const noexcept
        {
            if ( const auto* call = inner.get_if< inst::Call >( ) ) return call->info->clobbers;
            if ( const auto* call = inner.get_if< inst::CallInd >( ) ) return call->info->clobbers;
            return { };
        }

        [[nodiscard]] bool is_mem_access( ) const noexcept
        {
            return inner.dispatch(
                []( const auto& i ) -> bool
                {
                    if constexpr ( requires { i.mem_access( ); } ) return i.mem_access( );
                    else
                        return false;
                } );
        }

        [[nodiscard]] static X86Inst gen_move( Reg dst, Reg src, ir::Type ty ) = delete;

        [[nodiscard]] static X86Inst gen_dummy_use( Reg reg ) = delete;

        [[nodiscard]] static X86Inst gen_jump( uint32_t target ) = delete;

        [[nodiscard]] static X86Inst gen_nop( std::size_t preferred_size ) = delete;

        [[nodiscard]] static constexpr uint32_t worst_case_size( ) = delete;

        [[nodiscard]] static constexpr uint32_t worst_case_island_growth( ) = delete;

        void emit( MachBuffer< LabelUse >& buf ) const
        {
            inner.dispatch(
                [ & ]( const auto& i )
                {
                    i.emit( buf );
                } );
        }

        [[nodiscard]] std::string to_string( ) const
        {
            return inner.dispatch(
                []( const auto& i ) -> std::string
                {
                    return i.to_string( );
                } );
        }

        [[nodiscard]] std::string to_mir( ) const
        {
            MirPrinter p;
            visit( p );
            return std::format( "{}{}{}{}{}", p.defs, p.defs.empty( ) ? "" : " = ",
                                inst::kind_names[ static_cast< std::size_t >( inner.kind( ) ) ], p.uses.empty( ) ? "" : " ", p.uses );
        }
    };
} // namespace xiao::x86_64
