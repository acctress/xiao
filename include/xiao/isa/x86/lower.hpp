//
// Created by griffith on 19/10/2026.
//

#pragma once

#include <xiao/ir/visitor.hpp>
#include <xiao/ir/function.hpp>
#include <xiao/isa/x86/inst/inst.hpp>
#include <xiao/isa/x86/inst/regs.hpp>
#include <xiao/codegen/abi.hpp>
#include <xiao/codegen/flags.hpp>
#include <xiao/codegen/machenv.hpp>
#include <xiao/codegen/vcode.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace xiao::x86_64
{
    class IRLowerer : public ir::IRVisitor< IRLowerer >
    {
    public:
        explicit IRLowerer( const MachineEnv& env, const ABISpec& abi, const codegen::Flags& flags = { } ) noexcept :
            m_env { env },
            m_abi { abi },
            m_flags { flags }
        {
        }

        [[nodiscard]] VCode< X86Inst > lower( ir::IRFunction& fn )
        {
            m_fn        = &fn;
            m_vreg_c    = Reg::pinned_count;
            m_cur_block = 0;
            m_sret      = Reg::invalid( );
            m_value_regs.clear( );
            m_term_succs.clear( );
            m_pending_edges.clear( );
            m_builder = codegen::VCodeBuilder< X86Inst > { };

            std::vector< ir::Type > ret_tys;
            if ( fn.sig.ret != ir::Type::unit ) ret_tys.push_back( fn.sig.ret );

            m_sig = m_abi.compute( fn.sig.cc, fn.sig.params, ret_tys );

            m_value_regs.resize( fn.values.size( ) );
            for ( auto i { 0u }; i < fn.values.size( ); ++i ) m_value_regs[ i ] = alloc_vreg( fn.values[ i ].type );

            m_pred_count.assign( fn.blocks.size( ), 0 );
            for ( const auto& b : fn.blocks )
                for ( uint32_t s { 0 }; s < b.succs_count; ++s ) ++m_pred_count[ fn.succs[ b.succs_offset + s ].id ];

            m_block_map.resize( fn.blocks.size( ) );
            m_edges.assign( fn.blocks.size( ), { } );
            for ( auto i { 0u }; i < fn.blocks.size( ); ++i )
            {
                const auto& b = fn.blocks[ i ];

                std::vector< VReg > params { };
                for ( auto j { 0u }; j < b.params_count; ++j ) params.push_back( vreg_for( fn.block_params[ b.params_offset + j ] ) );

                m_block_map[ i ] = m_builder.start_block( params );
                reserve_edges( fn, i );
            }

            plan_merges( fn );

            visit_function( fn );

            m_fn = nullptr;
            return std::move( m_builder ).finalise( );
        }

        void on_function( ir::IRFunction& ) { }

        void on_function_end( ir::IRFunction& ) { }

        void on_block( ir::IRFunction& fn, ir::IRBlock& b )
        {
            m_term_succs.clear( );

            const bool is_ent = m_cur_block == 0;
            m_builder.begin_block( m_block_map[ m_cur_block++ ] );
            if ( is_ent ) lower_params( fn, b );
        }

        void on_block_end( ir::IRFunction&, ir::IRBlock& )
        {
            m_builder.end_block( m_term_succs );

            for ( const auto& edge : m_pending_edges )
            {
                m_builder.begin_block( edge.block );
                lower_block_args( edge.args, *edge.target );
                m_builder.push( inst::Jmp { .target = edge.target_id } );

                const BlockId succ[] = { edge.target_id };
                m_builder.end_block( succ );
            }

            m_pending_edges.clear( );
        }

        void on_inst( ir::IRFunction&, ir::IRBlock& block, ir::IRInst& inst )
        {
            using enum ir::IROp;
            const auto idx = static_cast< uint32_t >( &inst - m_fn->insts.data( ) );
            if ( m_skip[ idx ] ) return;

            m_at = m_block_of[ idx ];
            switch ( inst.op )
            {
                case iconst: lower_iconst( inst ); break;
                case iadd: lower_alu< inst::addq_mr, inst::addq_mi8, inst::addq_mi32 >( inst ); break;
                case isub: lower_alu< inst::subq_mr, inst::subq_mi8, inst::subq_mi32 >( inst ); break;
                case imul: lower_imul( inst ); break;
                case ret: lower_ret( inst ); break;
                case icmp: lower_icmp( inst ); break;
                case br: lower_br( block, inst ); break;
                case brif: lower_brif( block, inst ); break;
                case br_table: lower_br_table( block, inst ); break;
                case idiv: lower_div( inst, true, false ); break;
                case udiv: lower_div( inst, false, false ); break;
                case srem: lower_div( inst, true, true ); break;
                case urem: lower_div( inst, false, true ); break;
                case call: lower_call( inst ); break;
                case load: lower_load( inst ); break;
                case store: lower_store( inst ); break;
                case band: lower_alu< inst::andq_mr, inst::andq_mi8, inst::andq_mi32 >( inst ); break;
                case bor: lower_alu< inst::orq_mr, inst::orq_mi8, inst::orq_mi32 >( inst ); break;
                case bxor: lower_alu< inst::xorq_mr, inst::xorq_mi8, inst::xorq_mi32 >( inst ); break;
                case bnot: lower_unary< inst::notq_m >( inst ); break;
                case ineg: lower_unary< inst::negq_m >( inst ); break;
                case ishl:
                    lower_shift< Sized< inst::shlb_mc, inst::shlw_mc, inst::shll_mc, inst::shlq_mc >,
                                 Sized< inst::shlb_mi8, inst::shlw_mi8, inst::shll_mi8, inst::shlq_mi8 > >( inst );
                    break;
                case ushr:
                    lower_shift< Sized< inst::shrb_mc, inst::shrw_mc, inst::shrl_mc, inst::shrq_mc >,
                                 Sized< inst::shrb_mi8, inst::shrw_mi8, inst::shrl_mi8, inst::shrq_mi8 > >( inst );
                    break;
                case sshr:
                    lower_shift< Sized< inst::sarb_mc, inst::sarw_mc, inst::sarl_mc, inst::sarq_mc >,
                                 Sized< inst::sarb_mi8, inst::sarw_mi8, inst::sarl_mi8, inst::sarq_mi8 > >( inst );
                    break;
                case select: lower_select( inst ); break;
                case uextend: lower_extend( inst, false ); break;
                case sextend: lower_extend( inst, true ); break;
                case ireduce: lower_ireduce( inst ); break;
                case symbol_value: lower_symbol_value( inst ); break;
                case func_addr: lower_func_addr( inst ); break;
                case call_indirect: lower_call_indirect( inst ); break;
                case stack_addr: lower_stack_addr( inst ); break;
                case rotl:
                    lower_shift< Sized< inst::rolb_mc, inst::rolw_mc, inst::roll_mc, inst::rolq_mc >,
                                 Sized< inst::rolb_mi8, inst::rolw_mi8, inst::roll_mi8, inst::rolq_mi8 > >( inst );
                    break;
                case rotr:
                    lower_shift< Sized< inst::rorb_mc, inst::rorw_mc, inst::rorl_mc, inst::rorq_mc >,
                                 Sized< inst::rorb_mi8, inst::rorw_mi8, inst::rorl_mi8, inst::rorq_mi8 > >( inst );
                    break;
                case bswap: lower_bswap( inst ); break;
                case clz: lower_clz( inst ); break;
                case ctz: lower_ctz( inst ); break;
                case popcnt: lower_popcnt( inst ); break;
                case umulhi: lower_mulhi( inst, false ); break;
                case smulhi: lower_mulhi( inst, true ); break;
                case trap: m_builder.push( inst::Trap { .code = ir::trap_code( inst ) } ); break;
                case trapz: lower_trap_if( inst, CC::E ); break;
                case trapnz: lower_trap_if( inst, CC::NE ); break;
                case f32const:
                case f64const: lower_fconst( inst ); break;
                case bitcast: lower_bitcast( inst ); break;
                case fadd: lower_fbin< inst::addss, inst::addsd >( inst ); break;
                case fsub: lower_fbin< inst::subss, inst::subsd >( inst ); break;
                case fmul: lower_fbin< inst::mulss, inst::mulsd >( inst ); break;
                case fdiv: lower_fbin< inst::divss, inst::divsd >( inst ); break;
                case fmin:
                case fmax: lower_fminmax( inst ); break;
                case fneg:
                case fabs: lower_fsign( inst ); break;
                case sqrt:
                    if ( type_of( inst.result ) == ir::Type::f64 )
                        m_builder.push( inst::sqrtsd { reg_for( inst.result ), XmmMem { reg_for( operand( inst, 0 ) ) } } );
                    else
                        m_builder.push( inst::sqrtss { reg_for( inst.result ), XmmMem { reg_for( operand( inst, 0 ) ) } } );
                    break;
                case ceil: lower_round( inst, inst::Rounding::Up ); break;
                case floor: lower_round( inst, inst::Rounding::Down ); break;
                case trunc: lower_round( inst, inst::Rounding::Zero ); break;
                case nearest: lower_round( inst, inst::Rounding::Nearest ); break;
                case fcopysign: lower_fcopysign( inst ); break;
                case fpromote: m_builder.push( inst::cvtss2sd { reg_for( inst.result ), XmmMem { reg_for( operand( inst, 0 ) ) } } ); break;
                case fdemote: m_builder.push( inst::cvtsd2ss { reg_for( inst.result ), XmmMem { reg_for( operand( inst, 0 ) ) } } ); break;
                case fcmp: lower_fcmp( inst ); break;
                case fcvt_from_sint: lower_fcvt_from_int( inst, true ); break;
                case fcvt_from_uint: lower_fcvt_from_int( inst, false ); break;
                case fcvt_to_sint: lower_fcvt_to_int( inst, true, false ); break;
                case fcvt_to_uint: lower_fcvt_to_int( inst, false, false ); break;
                case fcvt_to_sint_sat: lower_fcvt_to_int( inst, true, true ); break;
                case fcvt_to_uint_sat: lower_fcvt_to_int( inst, false, true ); break;
            }
        }

    private:
        struct PendingEdge
        {
            BlockId                         block { };
            std::span< const ir::ValueRef > args { };
            const ir::IRBlock*              target { };
            BlockId                         target_id { };
        };

        struct Address
        {
            std::optional< ir::ValueRef > base { };
            std::optional< ir::ValueRef > index { };
            uint8_t                       scale { };
            int64_t                       disp { };
            std::optional< int32_t >      slot { };
        };

        struct Compare
        {
            const ir::IRInst* inst { };
            bool              negate { };
        };

        template < typename B, typename W, typename L, typename Q >
        struct Sized
        {
            using b = B;
            using w = W;
            using l = L;
            using q = Q;
        };

        ir::IRFunction*                                        m_fn { nullptr };
        const MachineEnv&                                      m_env;
        const ABISpec&                                         m_abi;
        Flags                                                  m_flags;
        ABISig                                                 m_sig { };
        Reg                                                    m_sret { Reg::invalid( ) };
        VCodeBuilder< X86Inst >                                m_builder { };
        std::vector< VReg >                                    m_value_regs { };
        std::vector< BlockId >                                 m_block_map { };
        std::vector< BlockId >                                 m_term_succs { };
        std::vector< PendingEdge >                             m_pending_edges { };
        std::vector< std::vector< std::optional< BlockId > > > m_edges { };
        std::vector< uint32_t >                                m_uses { };
        std::vector< uint32_t >                                m_merge_uses { };
        std::vector< uint32_t >                                m_reg_uses { };
        std::vector< uint32_t >                                m_block_of { };
        std::vector< bool >                                    m_skip { };
        uint32_t                                               m_at { };
        std::vector< uint32_t >                                m_pred_count { };
        uint32_t                                               m_vreg_c { };
        uint32_t                                               m_cur_block { };

        [[nodiscard]] VReg alloc_vreg( const ir::Type type ) noexcept
        {
            const auto rc = ir::is_float( type ) ? RegClass::Float : RegClass::Int;
            const auto vr = VReg::make( m_vreg_c++, rc );
            m_builder.register_vreg( vr );
            return vr;
        }

        [[nodiscard]] VReg vreg_for( const ir::ValueRef ref ) const noexcept
        {
            assert( ref.id < m_value_regs.size( ) );
            return m_value_regs[ ref.id ];
        }

        [[nodiscard]] Reg reg_for( const ir::ValueRef ref ) const noexcept
        { return Reg::from_vreg( vreg_for( ref ) ); }

        [[nodiscard]] ir::ValueRef operand( const ir::IRInst& inst, const uint16_t i ) const noexcept
        { return m_fn->operands[ inst.ops_offset + i ]; }

        [[nodiscard]] ir::Type type_of( const ir::ValueRef ref ) const noexcept
        { return m_fn->values[ ref.id ].type; }

        void mov( const Reg dst, const Reg src )
        {
            if ( dst.rc( ) == RegClass::Float ) m_builder.push( inst::movaps_rm { dst, XmmMem { src } } );
            else
                m_builder.push( inst::movq_mr { GprMem { dst }, src } );
        }

        template < typename Imm8, typename Imm32 >
        void push_imm( const GprMem& dst, const int32_t imm )
        {
            if ( fits_i8( imm ) ) m_builder.push( Imm8 { dst, static_cast< int8_t >( imm ) } );
            else
                m_builder.push( Imm32 { dst, static_cast< decltype( Imm32::imm ) >( imm ) } );
            //! let this function take narrow imms
        }

        template < typename S, typename... Args >
        void push_sized( const ir::Type ty, const Args&... args )
        {
            switch ( ir::bit_width( ty ) )
            {
                case 8: m_builder.push( typename S::b { args... } ); break;
                case 16: m_builder.push( typename S::w { args... } ); break;
                case 32: m_builder.push( typename S::l { args... } ); break;
                default: m_builder.push( typename S::q { args... } ); break;
            }
        }

        void push_test( const Reg r, const ir::Type ty )
        {
            switch ( ir::bit_width( ty ) )
            {
                case 8: m_builder.push( inst::testb_mr { GprMem { r }, r } ); break;
                case 16: m_builder.push( inst::testw_mr { GprMem { r }, r } ); break;
                case 32: m_builder.push( inst::testl_mr { GprMem { r }, r } ); break;
                default: m_builder.push( inst::testq_mr { GprMem { r }, r } ); break;
            }
        }

        void push_load( const Reg dst, const GprMem& mem, const ir::Type ty )
        {
            if ( ty == ir::Type::f32 ) return m_builder.push( inst::movss_rm { dst, std::get< AddressMode >( mem.value ) } );
            if ( ty == ir::Type::f64 ) return m_builder.push( inst::movsd_rm { dst, std::get< AddressMode >( mem.value ) } );
            switch ( ir::bit_width( ty ) )
            {
                case 8: m_builder.push( inst::movzxq_rm8 { dst, mem } ); break;
                case 16: m_builder.push( inst::movzxq_rm16 { dst, mem } ); break;
                case 32: m_builder.push( inst::movl_rm { dst, mem } ); break;
                default: m_builder.push( inst::movq_rm { dst, mem } ); break;
            }
        }

        void lower_params( const ir::IRFunction& fn, const ir::IRBlock& entry )
        {
            assert( entry.params_count == fn.sig.params.size( ) && "[xiao::lower::lower_params] entry block params must match the sig" );

            for ( uint16_t i { 0 }; i < entry.params_count; ++i )
            {
                const auto& loc = m_sig.params[ i ];
                const auto  val = fn.block_params[ entry.params_offset + i ];

                if ( loc.is_struct( ) )
                {
                    m_builder.push( inst::leaq_rm { .dst = reg_for( val ), .src = incoming_arg( loc.stack_struct( ).offset ) } );
                    continue;
                }

                if ( loc.is_reg( ) )
                {
                    mov( reg_for( val ), Reg::from_preg( loc.reg( ) ) );
                    continue;
                }

                push_load( reg_for( val ), GprMem { incoming_arg( loc.stack_offset( ) ) }, loc.ty );
            }

            if ( !fn.sig.params.empty( ) && fn.sig.params[ 0 ].purpose == ir::ParamPurpose::sret )
                m_sret = reg_for( fn.block_params[ entry.params_offset ] );
        }

        [[nodiscard]] std::optional< int64_t > const_value( const ir::ValueRef ref ) const noexcept
        {
            const auto [ id ] = m_fn->values[ ref.id ].inst;
            if ( id >= m_fn->insts.size( ) || m_fn->insts[ id ].op != ir::IROp::iconst ) return std::nullopt;
            return sext_to( type_of( ref ), static_cast< int64_t >( m_fn->insts[ id ].imm ) );
        }

        [[nodiscard]] std::optional< int32_t > const_imm32( const ir::ValueRef ref ) const noexcept
        {
            const auto v = const_value( ref );
            if ( !v || *v < INT32_MIN || *v > INT32_MAX ) return std::nullopt;
            return static_cast< int32_t >( *v );
        }

        [[nodiscard]] static int64_t sext_to( const ir::Type ty, const int64_t value ) noexcept
        {
            const auto w = ir::bit_width( ty );
            if ( w >= 64 ) return value;

            const auto shft = 64 - w;
            return static_cast< int64_t >( static_cast< uint64_t >( value ) << shft ) >> shft;
        }

        [[nodiscard]] std::optional< int32_t > cmp_imm( const ir::Type ty, const ir::ValueRef ref ) const noexcept
        {
            if ( ir::bit_width( ty ) == 64 ) return const_imm32( ref );

            const auto value = const_value( ref );
            if ( !value ) return std::nullopt;

            return static_cast< int32_t >( sext_to( ty, *value ) );
        }

        [[nodiscard]] std::optional< int32_t > fold_operand( const ir::IRInst& inst, const uint16_t i ) const noexcept
        {
            using enum ir::IROp;
            if ( inst.ops_count != 2 ) return std::nullopt;

            const auto lhs = m_fn->operands[ inst.ops_offset ];
            const auto rhs = m_fn->operands[ inst.ops_offset + 1 ];

            switch ( inst.op )
            {
                case iadd:
                case imul:
                case band:
                case bor:
                case bxor:
                    if ( i == 1 ) return const_imm32( rhs );
                    if ( !const_imm32( rhs ) ) return const_imm32( lhs );
                    return std::nullopt;
                case icmp:
                {
                    const auto ty = type_of( lhs );
                    if ( i == 1 ) return cmp_imm( ty, rhs );
                    if ( !cmp_imm( ty, rhs ) ) return cmp_imm( ty, lhs );
                    return std::nullopt;
                }
                case isub: return i == 1 ? const_imm32( rhs ) : std::nullopt;
                case ishl:
                case ushr:
                case sshr:
                case rotl:
                case rotr:
                    if ( const auto v = const_value( rhs ); i == 1 && v )
                        return static_cast< int32_t >( *v & ( ir::bit_width( type_of( lhs ) ) - 1 ) );
                    return std::nullopt;
                default: return std::nullopt;
            }
        }

        [[nodiscard]] static ir::ICmpCC swap_cc( const ir::ICmpCC cc ) noexcept
        {
            using enum ir::ICmpCC;
            switch ( cc )
            {
                case slt: return sgt;
                case sle: return sge;
                case sgt: return slt;
                case sge: return sle;
                case ult: return ugt;
                case ule: return uge;
                case ugt: return ult;
                case uge: return ule;
                default: return cc;
            }
        }

        void lower_iconst( const ir::IRInst& inst )
        {
            m_builder.push( inst::MovImm {
                .dst = reg_for( inst.result ),
                .imm = static_cast< int64_t >( inst.imm ),
            } );
        }

        template < typename RegForm, typename Imm8Form, typename Imm32Form >
        void lower_alu( const ir::IRInst& inst )
        {
            const auto     dst      = reg_for( inst.result );
            const auto     imm_rhs  = fold_operand( inst, 1 );
            const auto     imm_lhs  = imm_rhs ? std::nullopt : fold_operand( inst, 0 );
            const uint16_t reg_side = imm_lhs ? 1 : 0;

            mov( dst, reg_for( operand( inst, reg_side ) ) );
            if ( const auto imm { imm_rhs ? imm_rhs : imm_lhs } ) push_imm< Imm8Form, Imm32Form >( GprMem { dst }, *imm );
            else
                m_builder.push( RegForm { GprMem { dst }, reg_for( operand( inst, 1 ) ) } );
        }

        void lower_imul( const ir::IRInst& inst )
        {
            const auto dst     = reg_for( inst.result );
            const auto imm_rhs = fold_operand( inst, 1 );
            const auto imm_lhs = imm_rhs ? std::nullopt : fold_operand( inst, 0 );

            if ( const auto imm { imm_rhs ? imm_rhs : imm_lhs } )
            {
                if ( *imm == 3 || *imm == 5 || *imm == 9 )
                {
                    const auto src = reg_for( operand( inst, imm_lhs ? 1 : 0 ) );
                    m_builder.push( inst::leaq_rm {
                        .dst = dst,
                        .src
                        = AddressMode { .base  = src,
                                       .index = src,
                                       .scale = static_cast< uint8_t >( std::countr_zero( static_cast< uint32_t >( *imm - 1 ) ) ) }
                    } );
                    return;
                }

                const GprMem src { reg_for( operand( inst, imm_lhs ? 1 : 0 ) ) };
                if ( fits_i8( *imm ) ) m_builder.push( inst::imulq_rmi8 { dst, src, static_cast< int8_t >( *imm ) } );
                else
                    m_builder.push( inst::imulq_rmi32 { dst, src, *imm } );
                return;
            }

            mov( dst, reg_for( operand( inst, 0 ) ) );
            m_builder.push( inst::imulq_rm { dst, GprMem { reg_for( operand( inst, 1 ) ) } } );
        }

        void lower_ret( const ir::IRInst& inst )
        {
            if ( inst.ops_count > 0 )
            {
                assert( !m_sig.rets.empty( ) && m_sig.rets[ 0 ].is_reg( ) );

                const auto src      = reg_for( m_fn->operands[ inst.ops_offset ] );
                const auto ret_preg = m_sig.rets[ 0 ].reg( );

                mov( Reg::from_preg( ret_preg ), src );
            }

            if ( m_sret.valid( ) ) mov( Reg::from_preg( RAX ), m_sret );

            m_builder.push( inst::ret { } );
        }

        [[nodiscard]] const ir::IRInst* local_def( const ir::ValueRef ref ) const noexcept
        {
            const auto def = m_fn->values[ ref.id ].inst.id;
            return def < m_fn->insts.size( ) && m_block_of[ def ] == m_at ? &m_fn->insts[ def ] : nullptr;
        }

        [[nodiscard]] const ir::IRInst* mergeable_def( const ir::ValueRef ref ) const noexcept
        { return m_merge_uses[ ref.id ] == m_uses[ ref.id ] ? local_def( ref ) : nullptr; }

        [[nodiscard]] const ir::IRInst* single_use_def( const ir::ValueRef ref ) const noexcept
        { return m_uses[ ref.id ] == 1 ? local_def( ref ) : nullptr; }

        [[nodiscard]] std::optional< std::pair< ir::ValueRef, int64_t > > split_offset( const ir::IRInst& def ) const noexcept
        {
            if ( def.op != ir::IROp::iadd && def.op != ir::IROp::isub ) return std::nullopt;
            if ( const auto rhs = const_imm32( operand( def, 1 ) ) )
                return std::pair { operand( def, 0 ), def.op == ir::IROp::iadd ? int64_t { *rhs } : -int64_t { *rhs } };
            if ( const auto lhs = const_imm32( operand( def, 0 ) ); lhs && def.op == ir::IROp::iadd )
                return std::pair { operand( def, 1 ), int64_t { *lhs } };
            return std::nullopt;
        }

        [[nodiscard]] static bool add_disp( Address& addr, const int64_t offset ) noexcept
        {
            const auto disp = addr.disp + offset;
            if ( disp < INT32_MIN || disp > INT32_MAX ) return false;
            addr.disp = disp;
            return true;
        }

        void set_base( Address& addr, ir::ValueRef ref ) const noexcept
        {
            for ( const auto* def = single_use_def( ref ); def; def = single_use_def( ref ) )
            {
                const auto split = split_offset( *def );
                if ( !split || !add_disp( addr, split->second ) ) break;
                ref = split->first;
            }

            if ( const auto id = m_fn->values[ ref.id ].inst.id; id < m_fn->insts.size( ) && m_fn->insts[ id ].op == ir::IROp::stack_addr )
                if ( const auto& def = m_fn->insts[ id ]; add_disp( addr, ir::slot_offset( def ) ) )
                {
                    addr.slot = static_cast< int32_t >( ir::slot_of( def ).id );
                    return;
                }

            addr.base = ref;
        }

        [[nodiscard]] bool set_scaled_index( Address& addr, const ir::ValueRef ref ) const noexcept
        {
            const auto* def = local_def( ref );
            if ( !def || ( def->op != ir::IROp::ishl && def->op != ir::IROp::imul ) ) return false;

            const auto by = const_value( operand( *def, 1 ) );
            if ( !by ) return false;

            if ( def->op == ir::IROp::ishl && *by >= 1 && *by <= 3 ) addr.scale = static_cast< uint8_t >( *by );
            else if ( def->op == ir::IROp::imul && ( *by == 2 || *by == 4 || *by == 8 ) )
                addr.scale = static_cast< uint8_t >( std::countr_zero( static_cast< uint64_t >( *by ) ) );
            else
                return false;

            addr.index = operand( *def, 0 );
            if ( const auto* inner = single_use_def( *addr.index ) )
                if ( const auto split = split_offset( *inner ); split && add_disp( addr, split->second * ( int64_t { 1 } << addr.scale ) ) )
                    addr.index = split->first;
            return true;
        }

        [[nodiscard]] Address match_address( ir::ValueRef ref, const int32_t offset ) const noexcept
        {
            Address addr { .disp = offset };

            for ( const auto* def = mergeable_def( ref ); def; def = local_def( ref ) )
            {
                if ( const auto split = split_offset( *def ) )
                {
                    if ( !add_disp( addr, split->second ) ) break;
                    ref = split->first;
                    continue;
                }
                if ( def->op != ir::IROp::iadd ) break;

                const auto lhs = operand( *def, 0 );
                const auto rhs = operand( *def, 1 );
                if ( set_scaled_index( addr, rhs ) ) set_base( addr, lhs );
                else if ( set_scaled_index( addr, lhs ) )
                    set_base( addr, rhs );
                else
                {
                    addr.index = rhs;
                    set_base( addr, lhs );
                }
                return addr;
            }

            set_base( addr, ref );
            return addr;
        }

        [[nodiscard]] AddressMode address_mode( const ir::ValueRef ref, const int32_t offset ) const noexcept
        {
            const auto  addr = match_address( ref, offset );
            AddressMode mode { .disp = static_cast< int32_t >( addr.disp ) };
            if ( addr.slot ) mode = stack_slot( *addr.slot, mode.disp );
            else
                mode.base = reg_for( *addr.base );
            if ( addr.index )
            {
                mode.index = reg_for( *addr.index );
                mode.scale = addr.scale;
            }
            return mode;
        }

        [[nodiscard]] std::optional< int32_t > store_imm( const ir::IRInst& inst ) const noexcept
        {
            const auto value = operand( inst, 0 );
            const auto ty    = type_of( value );
            return ir::is_float( ty ) ? std::nullopt : cmp_imm( ty, value );
        }

        [[nodiscard]] static bool is_single_flag( const ir::IRInst& inst ) noexcept
        {
            const auto cc = ir::float_cc( inst );
            return cc != ir::FloatCC::eq && cc != ir::FloatCC::ne;
        }

        [[nodiscard]] static bool is_compare( const ir::IRInst* inst ) noexcept
        { return inst && ( inst->op == ir::IROp::icmp || ( inst->op == ir::IROp::fcmp && is_single_flag( *inst ) ) ); }

        [[nodiscard]] bool is_zero_test( const ir::IRInst& inst ) const noexcept
        {
            return inst.op == ir::IROp::icmp && ( inst.cc == ir::ICmpCC::eq || inst.cc == ir::ICmpCC::ne )
                && const_value( operand( inst, 1 ) ) == 0;
        }

        [[nodiscard]] Compare match_compare( const ir::ValueRef cond ) const noexcept
        {
            Compare out { .inst = mergeable_def( cond ) };
            if ( !is_compare( out.inst ) ) return { };

            while ( is_zero_test( *out.inst ) )
            {
                const auto* inner = single_use_def( operand( *out.inst, 0 ) );
                if ( inner && inner->op == ir::IROp::uextend ) inner = single_use_def( operand( *inner, 0 ) );
                if ( !is_compare( inner ) ) break;
                out.negate ^= out.inst->cc == ir::ICmpCC::eq;
                out.inst    = inner;
            }
            return out;
        }

        [[nodiscard]] const ir::IRInst* tested_and( const ir::IRInst& cmp ) const noexcept
        {
            if ( !is_zero_test( cmp ) ) return nullptr;
            const auto* def = single_use_def( operand( cmp, 0 ) );
            return def && def->op == ir::IROp::band ? def : nullptr;
        }

        template < typename F >
        void for_each_folded_reg( const ir::IRInst& inst, F&& f ) const
        {
            for ( uint16_t i { 0 }; i < inst.ops_count; ++i )
                if ( !fold_operand( inst, i ) ) f( operand( inst, i ) );
        }

        template < typename F >
        void for_each_compare_reg( const ir::IRInst& cmp, F&& f ) const
        {
            const auto* masked = tested_and( cmp );
            for_each_folded_reg( masked ? *masked : cmp, f );
        }

        template < typename F >
        void for_each_cond_reg( const ir::ValueRef cond, F&& f ) const
        {
            if ( const auto cmp = match_compare( cond ); cmp.inst ) for_each_compare_reg( *cmp.inst, f );
            else
                f( cond );
        }

        template < typename F >
        void for_each_address_reg( const ir::ValueRef ref, const int32_t offset, F&& f ) const
        {
            const auto addr = match_address( ref, offset );
            if ( addr.base ) f( *addr.base );
            if ( addr.index ) f( *addr.index );
        }

        template < typename F >
        void for_each_reg_use( const ir::IRInst& inst, F&& f ) const
        {
            using enum ir::IROp;
            switch ( inst.op )
            {
                case load: for_each_address_reg( operand( inst, 0 ), ir::mem_offset( inst ), f ); break;
                case store:
                    if ( !store_imm( inst ) ) f( operand( inst, 0 ) );
                    for_each_address_reg( operand( inst, 1 ), ir::mem_offset( inst ), f );
                    break;
                case icmp: for_each_compare_reg( inst, f ); break;
                case brif:
                case select:
                case trapz:
                case trapnz:
                    for_each_cond_reg( operand( inst, 0 ), f );
                    for ( uint16_t i { 1 }; i < inst.ops_count; ++i ) f( operand( inst, i ) );
                    break;
                default: for_each_folded_reg( inst, f ); break;
            }
        }

        [[nodiscard]] static std::optional< uint16_t > merge_operand( const ir::IROp op ) noexcept
        {
            using enum ir::IROp;
            switch ( op )
            {
                case load:
                case brif:
                case select:
                case trapz:
                case trapnz: return 0;
                case store: return 1;
                default: return std::nullopt;
            }
        }

        void plan_merges( const ir::IRFunction& fn )
        {
            m_uses.assign( fn.values.size( ), 0 );
            m_merge_uses.assign( fn.values.size( ), 0 );
            m_reg_uses.assign( fn.values.size( ), 0 );
            m_block_of.assign( fn.insts.size( ), ~0u );
            m_skip.assign( fn.insts.size( ), false );

            for ( uint32_t b { 0 }; b < fn.blocks.size( ); ++b )
            {
                m_at = b;
                for ( auto i = fn.blocks[ b ].insts_offset; i < fn.blocks[ b ].insts_offset + fn.blocks[ b ].insts_count; ++i )
                {
                    const auto& inst = fn.insts[ i ];
                    m_block_of[ i ]  = b;
                    for ( uint16_t k { 0 }; k < inst.ops_count; ++k ) ++m_uses[ operand( inst, k ).id ];
                    if ( const auto k = merge_operand( inst.op ); k && local_def( operand( inst, *k ) ) )
                        ++m_merge_uses[ operand( inst, *k ).id ];
                }
            }

            const auto visit_uses = [ & ]( const uint32_t i, auto&& f )
            {
                m_at = m_block_of[ i ];
                for_each_reg_use( fn.insts[ i ], f );
            };

            std::vector< uint32_t > work;
            for ( uint32_t i { 0 }; i < fn.insts.size( ); ++i )
                if ( m_block_of[ i ] != ~0u )
                    visit_uses( i,
                                [ & ]( const ir::ValueRef v )
                                {
                                    ++m_reg_uses[ v.id ];
                                } );

            const auto unneeded = [ & ]( const uint32_t i )
            {
                return i < fn.insts.size( ) && m_block_of[ i ] != ~0u && is_pure( fn.insts[ i ].op )
                    && m_reg_uses[ fn.insts[ i ].result.id ] == 0;
            };

            for ( uint32_t i { 0 }; i < fn.insts.size( ); ++i )
                if ( unneeded( i ) ) work.push_back( i );

            while ( !work.empty( ) )
            {
                const auto i = work.back( );
                work.pop_back( );
                m_skip[ i ] = true;
                visit_uses( i,
                            [ & ]( const ir::ValueRef v )
                            {
                                if ( --m_reg_uses[ v.id ] == 0 && unneeded( fn.values[ v.id ].inst.id ) )
                                    work.push_back( fn.values[ v.id ].inst.id );
                            } );
            }
        }

        void push_cmp_imm( const Reg r, const ir::Type ty, const int32_t imm )
        {
            if ( imm == 0 ) return push_test( r, ty );

            const GprMem dst { r };
            switch ( ir::bit_width( ty ) )
            {
                case 8: m_builder.push( inst::cmpb_mi8 { dst, static_cast< int8_t >( imm ) } ); break;
                case 16: push_imm< inst::cmpw_mi8, inst::cmpw_mi16 >( dst, imm ); break;
                case 32: push_imm< inst::cmpl_mi8, inst::cmpl_mi32 >( dst, imm ); break;
                default: push_imm< inst::cmpq_mi8, inst::cmpq_mi32 >( dst, imm ); break;
            }
        }

        void push_cmp( const Reg a, const Reg b, const ir::Type ty )
        {
            switch ( ir::bit_width( ty ) )
            {
                case 8: m_builder.push( inst::cmpb_mr { GprMem { a }, b } ); break;
                case 16: m_builder.push( inst::cmpw_mr { GprMem { a }, b } ); break;
                case 32: m_builder.push( inst::cmpl_mr { GprMem { a }, b } ); break;
                default: m_builder.push( inst::cmpq_mr { GprMem { a }, b } ); break;
            }
        }

        void push_test_and( const ir::IRInst& masked, const ir::Type ty )
        {
            using ByReg = Sized< inst::testb_mr, inst::testw_mr, inst::testl_mr, inst::testq_mr >;

            const auto imm_rhs = fold_operand( masked, 1 );
            const auto imm     = imm_rhs ? imm_rhs : fold_operand( masked, 0 );
            const auto lhs     = GprMem { reg_for( operand( masked, imm && !imm_rhs ? 1 : 0 ) ) };
            if ( !imm ) return push_sized< ByReg >( ty, lhs, reg_for( operand( masked, 1 ) ) );

            switch ( ir::bit_width( ty ) )
            {
                case 8: m_builder.push( inst::testb_mi8 { lhs, static_cast< int8_t >( *imm ) } ); break;
                case 16: m_builder.push( inst::testw_mi16 { lhs, static_cast< int16_t >( *imm ) } ); break;
                case 32: m_builder.push( inst::testl_mi32 { lhs, *imm } ); break;
                default: m_builder.push( inst::testq_mi32 { lhs, *imm } ); break;
            }
        }

        [[nodiscard]] static CC invert( const CC cc ) noexcept
        {
            switch ( cc )
            {
                case CC::E: return CC::NE;
                case CC::NE: return CC::E;
                case CC::L: return CC::GE;
                case CC::LE: return CC::G;
                case CC::G: return CC::LE;
                case CC::GE: return CC::L;
                case CC::B: return CC::AE;
                case CC::BE: return CC::A;
                case CC::A: return CC::BE;
                case CC::AE: return CC::B;
                case CC::O: return CC::NO;
                case CC::NO: return CC::O;
                case CC::P: return CC::NP;
                case CC::NP: return CC::P;
            }
            std::unreachable( );
        }

        [[nodiscard]] CC emit_cond( const ir::ValueRef cond )
        {
            const auto cmp = match_compare( cond );
            if ( !cmp.inst )
            {
                push_test( reg_for( cond ), type_of( cond ) );
                return CC::NE;
            }

            const auto cc = cmp.inst->op == ir::IROp::icmp ? emit_cmp( *cmp.inst ) : emit_fcmp( *cmp.inst );
            return cmp.negate ? invert( cc ) : cc;
        }

        CC emit_cmp( const ir::IRInst& inst )
        {
            const auto ty = type_of( operand( inst, 0 ) );

            if ( const auto* masked = tested_and( inst ) )
            {
                push_test_and( *masked, ty );
                return icmp_cc( inst.cc );
            }

            if ( const auto imm = fold_operand( inst, 1 ) )
            {
                push_cmp_imm( reg_for( operand( inst, 0 ) ), ty, *imm );
                return icmp_cc( inst.cc );
            }

            if ( const auto imm = fold_operand( inst, 0 ) )
            {
                push_cmp_imm( reg_for( operand( inst, 1 ) ), ty, *imm );
                return icmp_cc( swap_cc( inst.cc ) );
            }

            push_cmp( reg_for( operand( inst, 0 ) ), reg_for( operand( inst, 1 ) ), ty );
            return icmp_cc( inst.cc );
        }

        void lower_icmp( const ir::IRInst& inst )
        {
            const auto dst = reg_for( inst.result );
            const auto cc  = emit_cmp( inst );
            m_builder.push( inst::setcc_m8 { GprMem { dst }, cc } );
            m_builder.push( inst::movzxq_rm8 { dst, GprMem { dst } } );
        }

        void lower_br( ir::IRBlock& block, const ir::IRInst& inst )
        {
            const auto [ id ]  = m_fn->succs[ block.succs_offset ];
            const auto& target = m_fn->blocks[ id ];
            const auto  ref    = m_block_map[ id ];

            lower_block_args( ir::branch_args( *m_fn, block, inst ).then_args, target );
            m_builder.push( inst::Jmp { .target = ref } );
            m_term_succs.push_back( ref );
        }

        void reserve_edges( const ir::IRFunction& fn, const uint32_t i )
        {
            const auto& b = fn.blocks[ i ];
            if ( b.insts_count == 0 ) return;

            const auto& term = fn.insts[ b.insts_offset + b.insts_count - 1 ];
            if ( term.op == ir::IROp::br_table )
            {
                auto& edges = m_edges[ i ];
                edges.assign( b.succs_count, std::nullopt );
                std::unordered_map< uint32_t, BlockId > made;
                for ( uint32_t k { 0 }; k < b.succs_count; ++k )
                    if ( const auto target = fn.succs[ b.succs_offset + k ].id; m_pred_count[ target ] > 1 )
                    {
                        auto [ it, fresh ] = made.try_emplace( target );
                        if ( fresh ) it->second = m_builder.start_block( );
                        edges[ k ] = it->second;
                    }
                return;
            }
            if ( term.op != ir::IROp::brif ) return;

            m_edges[ i ].assign( 2, std::nullopt );

            const auto [ then_args, else_args ] = ir::branch_args( fn, b, term );
            for ( const uint32_t side : { 1u, 0u } )
            {
                const auto  target = fn.succs[ b.succs_offset + side ].id;
                const auto& params = fn.blocks[ target ];
                const auto  args   = side ? else_args : then_args;

                bool copies { false };
                for ( uint16_t j { 0 }; j < args.size( ); ++j ) copies |= args[ j ].id != fn.block_params[ params.params_offset + j ].id;

                if ( copies || m_pred_count[ target ] > 1 ) m_edges[ i ][ side ] = m_builder.start_block( );
            }
        }

        void lower_brif( ir::IRBlock& block, const ir::IRInst& inst )
        {
            const auto [ then_args, else_args ] = ir::branch_args( *m_fn, block, inst );
            const auto  cond                    = m_fn->operands[ inst.ops_offset ];
            const auto& edges                   = m_edges[ m_cur_block - 1 ];

            std::array< BlockId, 2 > targets;
            for ( const uint32_t side : { 1u, 0u } )
            {
                const auto id   = m_fn->succs[ block.succs_offset + side ].id;
                targets[ side ] = edges[ side ].value_or( m_block_map[ id ] );
                if ( edges[ side ] )
                    m_pending_edges.push_back( { .block     = *edges[ side ],
                                                 .args      = side ? else_args : then_args,
                                                 .target    = &m_fn->blocks[ id ],
                                                 .target_id = m_block_map[ id ] } );
            }

            const auto cc = emit_cond( cond );
            m_builder.push( inst::Jcc { .cc = cc, .taken = targets[ 0 ], .not_taken = targets[ 1 ] } );

            m_term_succs.push_back( targets[ 0 ] );
            m_term_succs.push_back( targets[ 1 ] );
        }

        void lower_br_table( const ir::IRBlock& block, const ir::IRInst& inst )
        {
            const auto  succs = m_fn->succs.subspan( block.succs_offset, block.succs_count );
            const auto& edges = m_edges[ m_cur_block - 1 ];
            const auto  n     = static_cast< int64_t >( succs.size( ) - 1 );

            const auto idx   = Reg::from_vreg( alloc_vreg( ir::Type::i64 ) );
            const auto bound = Reg::from_vreg( alloc_vreg( ir::Type::i64 ) );
            extend_to_64( idx, reg_for( operand( inst, 0 ) ), type_of( operand( inst, 0 ) ), false );
            m_builder.push( inst::MovImm { .dst = bound, .imm = n } );
            m_builder.push( inst::cmpq_rm { idx, GprMem { bound } } );
            m_builder.push( inst::cmovq_rm { idx, GprMem { bound }, CC::AE } );

            std::vector< BlockId > targets;
            targets.reserve( succs.size( ) );
            for ( auto k = 0uz; k < succs.size( ); ++k )
            {
                const auto id = succs[ k ].id;
                targets.push_back( edges[ k ].value_or( m_block_map[ id ] ) );
            }

            std::vector< uint32_t > queued;
            for ( auto k = 0uz; k < succs.size( ); ++k )
                if ( edges[ k ] && std::ranges::find( queued, edges[ k ]->id ) == queued.end( ) )
                {
                    queued.push_back( edges[ k ]->id );
                    const auto id = succs[ k ].id;
                    m_pending_edges.push_back(
                        { .block = *edges[ k ], .args = { }, .target = &m_fn->blocks[ id ], .target_id = m_block_map[ id ] } );
                }

            auto unique = targets;
            std::ranges::sort( unique, { }, &BlockId::id );
            const auto [ first, last ] = std::ranges::unique( unique, { }, &BlockId::id );
            unique.erase( first, last );
            m_term_succs.insert( m_term_succs.end( ), unique.begin( ), unique.end( ) );

            m_builder.push(
                inst::JmpTable { .index = idx, .tmp = Reg::from_vreg( alloc_vreg( ir::Type::i64 ) ), .targets = std::move( targets ) } );
        }

        void lower_func_addr( const ir::IRInst& inst )
        {
            const auto& ext = m_fn->ext_funcs[ inst.imm ];
            m_builder.push( inst::LoadExtName {
                .dst      = reg_for( inst.result ),
                .name     = ext.name,
                .distance = ext.colocated ? RelocDistance::Near : RelocDistance::Far,
            } );
        }

        void lower_symbol_value( const ir::IRInst& inst )
        {
            const auto& gv = m_fn->global_values[ inst.imm ];
            m_builder.push( inst::LoadExtName {
                .dst      = reg_for( inst.result ),
                .name     = gv.name,
                .offset   = gv.offset,
                .distance = gv.colocated ? RelocDistance::Near : RelocDistance::Far,
            } );
        }

        void lower_stack_addr( const ir::IRInst& inst )
        {
            const auto slot = static_cast< int32_t >( ir::slot_of( inst ).id );
            m_builder.push( inst::leaq_rm { .dst = reg_for( inst.result ), .src = stack_slot( slot, ir::slot_offset( inst ) ) } );
        }

        void lower_load( const ir::IRInst& inst )
        {
            const auto   dst = reg_for( inst.result );
            const GprMem mem { address_mode( operand( inst, 0 ), ir::mem_offset( inst ) ) };

            push_load( dst, mem, type_of( inst.result ) );
        }

        void lower_store( const ir::IRInst& inst )
        {
            const auto   src = reg_for( operand( inst, 0 ) );
            const GprMem mem { address_mode( operand( inst, 1 ), ir::mem_offset( inst ) ) };

            if ( const auto imm = store_imm( inst ) )
            {
                switch ( ir::bit_width( type_of( operand( inst, 0 ) ) ) )
                {
                    case 8: m_builder.push( inst::movb_mi8 { mem, static_cast< int8_t >( *imm ) } ); break;
                    case 16: m_builder.push( inst::movw_mi16 { mem, static_cast< int16_t >( *imm ) } ); break;
                    case 32: m_builder.push( inst::movl_mi32 { mem, *imm } ); break;
                    default: m_builder.push( inst::movq_mi32 { mem, *imm } ); break;
                }
                return;
            }

            if ( const auto ty = type_of( operand( inst, 0 ) ); ir::is_float( ty ) )
            {
                if ( ty == ir::Type::f32 ) m_builder.push( inst::movss_mr { std::get< AddressMode >( mem.value ), src } );
                else
                    m_builder.push( inst::movsd_mr { std::get< AddressMode >( mem.value ), src } );
                return;
            }

            switch ( ir::bit_width( type_of( operand( inst, 0 ) ) ) )
            {
                case 8: m_builder.push( inst::movb_mr { mem, src } ); break;
                case 16: m_builder.push( inst::movw_mr { mem, src } ); break;
                case 32: m_builder.push( inst::movl_mr { mem, src } ); break;
                default: m_builder.push( inst::movq_mr { mem, src } ); break;
            }
        }

        template < typename S >
        void push_div( const ir::Type ty, const GprMem& rm, const ir::TrapCode code )
        {
            constexpr auto rax = Reg::from_preg( RAX );
            constexpr auto rdx = Reg::from_preg( RDX );

            switch ( ir::bit_width( ty ) )
            {
                case 8: m_builder.push( typename S::b { rm, rax, code } ); break;
                case 16: m_builder.push( typename S::w { rm, rax, rdx, code } ); break;
                case 32: m_builder.push( typename S::l { rm, rax, rdx, code } ); break;
                default: m_builder.push( typename S::q { rm, rax, rdx, code } ); break;
            }
        }

        void lower_div( const ir::IRInst& inst, const bool is_signed, const bool want_rem )
        {
            using enum ir::TrapCode;
            using IDiv = Sized< inst::idivb_m, inst::idivw_m, inst::idivl_m, inst::idivq_m >;
            using UDiv = Sized< inst::divb_m, inst::divw_m, inst::divl_m, inst::divq_m >;

            constexpr auto rax = Reg::from_preg( RAX );
            constexpr auto rdx = Reg::from_preg( RDX );

            const auto ty    = type_of( inst.result );
            const auto bits  = ir::bit_width( ty );
            const auto lhs   = reg_for( operand( inst, 0 ) );
            const auto rhs   = reg_for( operand( inst, 1 ) );
            const auto res   = reg_for( inst.result );
            const auto known = const_value( operand( inst, 1 ) );
            const auto safe  = known && sext_to( ty, *known ) != 0 && sext_to( ty, *known ) != -1;
            const auto rm    = GprMem { rhs };

            if ( bits == 8 )
            {
                if ( is_signed )
                {
                    mov( rax, lhs );
                    m_builder.push( inst::cbw { rax } );
                }
                else
                    m_builder.push( inst::movzxq_rm8 { rax, GprMem { lhs } } );
            }
            else
            {
                mov( rax, lhs );
                if ( !is_signed ) m_builder.push( inst::MovImm { .dst = rdx, .imm = 0 } );
                else if ( bits == 16 )
                    m_builder.push( inst::cwd { rax, rdx } );
                else if ( bits == 32 )
                    m_builder.push( inst::cdq { rax, rdx } );
                else
                    m_builder.push( inst::cqo { rax, rdx } );
            }

            if ( is_signed && want_rem && !safe )
                m_builder.push( inst::CheckedSRem { .bits = bits, .divisor = rhs, .rax = rax, .rdx = rdx } );
            else if ( is_signed )
            {
                if ( !want_rem && !safe )
                {
                    push_test( rhs, ty );
                    m_builder.push( inst::TrapIf { .cc = CC::E, .code = integer_division_by_zero } );
                }
                push_div< IDiv >( ty, rm, want_rem ? integer_division_by_zero : integer_overflow );
            }
            else
                push_div< UDiv >( ty, rm, integer_division_by_zero );

            if ( bits == 8 )
            {
                mov( res, rax );
                if ( want_rem ) m_builder.push( inst::shrq_mi8 { GprMem { res }, 8 } );
                return;
            }
            mov( res, want_rem ? rdx : rax );
        }

        template < typename Op >
        void lower_unary( const ir::IRInst& inst )
        {
            const auto dst = reg_for( inst.result );
            mov( dst, reg_for( operand( inst, 0 ) ) );
            m_builder.push( Op { GprMem { dst } } );
        }

        template < typename ByCl, typename ByImm >
        void lower_shift( const ir::IRInst& inst )
        {
            constexpr auto rcx = Reg::from_preg( RCX );

            const auto ty  = type_of( inst.result );
            const auto dst = reg_for( inst.result );
            mov( dst, reg_for( operand( inst, 0 ) ) );

            if ( const auto imm = fold_operand( inst, 1 ) )
            {
                push_sized< ByImm >( ty, GprMem { dst }, static_cast< int8_t >( *imm ) );
                return;
            }

            mov( rcx, reg_for( operand( inst, 1 ) ) );
            if ( const auto bits = ir::bit_width( ty ); bits < 32 )
                m_builder.push( inst::andl_mi8 { GprMem { rcx }, static_cast< int8_t >( bits - 1 ) } );

            push_sized< ByCl >( ty, GprMem { dst }, rcx );
        }

        [[nodiscard]] Reg temp( ) noexcept
        { return Reg::from_vreg( alloc_vreg( ir::Type::i64 ) ); }

        void extend_to_64( const Reg dst, const Reg src, const ir::Type ty, const bool is_signed )
        {
            const GprMem from { src };
            switch ( ir::bit_width( ty ) )
            {
                case 8:
                    if ( is_signed ) m_builder.push( inst::movsxq_rm8 { dst, from } );
                    else
                        m_builder.push( inst::movzxq_rm8 { dst, from } );
                    break;
                case 16:
                    if ( is_signed ) m_builder.push( inst::movsxq_rm16 { dst, from } );
                    else
                        m_builder.push( inst::movzxq_rm16 { dst, from } );
                    break;
                case 32:
                    if ( is_signed ) m_builder.push( inst::movsxdq_rm32 { dst, from } );
                    else
                        m_builder.push( inst::movl_rm { dst, from } );
                    break;
                default: mov( dst, src ); break;
            }
        }

        void lower_bswap( const ir::IRInst& inst )
        {
            const auto dst = reg_for( inst.result );
            mov( dst, reg_for( operand( inst, 0 ) ) );

            switch ( ir::bit_width( type_of( inst.result ) ) )
            {
                case 16: m_builder.push( inst::rolw_mi8 { GprMem { dst }, 8 } ); break;
                case 32: m_builder.push( inst::bswapl_r { dst } ); break;
                default: m_builder.push( inst::bswapq_r { dst } ); break;
            }
        }

        void lower_clz( const ir::IRInst& inst )
        {
            const auto ty   = type_of( inst.result );
            const auto bits = ir::bit_width( ty );
            const auto dst  = reg_for( inst.result );
            const auto src  = reg_for( operand( inst, 0 ) );

            if ( m_flags.has_lzcnt )
            {
                if ( bits == 8 )
                {
                    const auto wide = temp( );
                    extend_to_64( wide, src, ty, false );
                    m_builder.push( inst::lzcntl_rm { dst, GprMem { wide } } );
                    m_builder.push( inst::subl_mi8 { GprMem { dst }, 24 } );
                    return;
                }

                push_sized< Sized< inst::lzcntw_rm, inst::lzcntw_rm, inst::lzcntl_rm, inst::lzcntq_rm > >( ty, dst, GprMem { src } );
                return;
            }

            auto wide = src;
            if ( bits < 64 )
            {
                wide = temp( );
                extend_to_64( wide, src, ty, false );
            }

            const auto idx = temp( );
            m_builder.push( inst::MovImm { .dst = dst, .imm = -1 } );
            m_builder.push( inst::bsrq_rm { idx, GprMem { wide } } );
            m_builder.push( inst::cmovq_rm { idx, GprMem { dst }, CC::E } );
            m_builder.push( inst::MovImm { .dst = dst, .imm = bits - 1 } );
            m_builder.push( inst::subq_mr { GprMem { dst }, idx } );
        }

        void lower_ctz( const ir::IRInst& inst )
        {
            const auto ty   = type_of( inst.result );
            const auto bits = ir::bit_width( ty );
            const auto dst  = reg_for( inst.result );
            const auto src  = reg_for( operand( inst, 0 ) );

            if ( m_flags.has_bmi1 && bits > 8 )
            {
                push_sized< Sized< inst::tzcntw_rm, inst::tzcntw_rm, inst::tzcntl_rm, inst::tzcntq_rm > >( ty, dst, GprMem { src } );
                return;
            }

            if ( bits < 64 )
            {
                const auto wide = temp( );
                extend_to_64( wide, src, ty, false );
                m_builder.push( inst::btsq_mi8 { GprMem { wide }, static_cast< int8_t >( bits ) } );
                m_builder.push( inst::bsfq_rm { dst, GprMem { wide } } );
                return;
            }

            const auto none = temp( );
            m_builder.push( inst::MovImm { .dst = none, .imm = 64 } );
            m_builder.push( inst::bsfq_rm { dst, GprMem { src } } );
            m_builder.push( inst::cmovq_rm { dst, GprMem { none }, CC::E } );
        }

        void lower_popcnt( const ir::IRInst& inst )
        {
            const auto ty   = type_of( inst.result );
            const auto bits = ir::bit_width( ty );
            const auto dst  = reg_for( inst.result );
            const auto src  = reg_for( operand( inst, 0 ) );

            if ( m_flags.has_popcnt )
            {
                if ( bits == 8 )
                {
                    const auto wide = temp( );
                    extend_to_64( wide, src, ty, false );
                    m_builder.push( inst::popcntl_rm { dst, GprMem { wide } } );
                    return;
                }

                push_sized< Sized< inst::popcntw_rm, inst::popcntw_rm, inst::popcntl_rm, inst::popcntq_rm > >( ty, dst, GprMem { src } );
                return;
            }

            const auto t = temp( );
            const auto k = temp( );
            extend_to_64( dst, src, ty, false );

            mov( t, dst );
            m_builder.push( inst::shrq_mi8 { GprMem { t }, 1 } );
            m_builder.push( inst::MovImm { .dst = k, .imm = static_cast< int64_t >( 0x5555555555555555ull ) } );
            m_builder.push( inst::andq_mr { GprMem { t }, k } );
            m_builder.push( inst::subq_mr { GprMem { dst }, t } );

            m_builder.push( inst::MovImm { .dst = k, .imm = static_cast< int64_t >( 0x3333333333333333ull ) } );
            mov( t, dst );
            m_builder.push( inst::shrq_mi8 { GprMem { t }, 2 } );
            m_builder.push( inst::andq_mr { GprMem { t }, k } );
            m_builder.push( inst::andq_mr { GprMem { dst }, k } );
            m_builder.push( inst::addq_mr { GprMem { dst }, t } );

            mov( t, dst );
            m_builder.push( inst::shrq_mi8 { GprMem { t }, 4 } );
            m_builder.push( inst::addq_mr { GprMem { dst }, t } );
            m_builder.push( inst::MovImm { .dst = k, .imm = static_cast< int64_t >( 0x0F0F0F0F0F0F0F0Full ) } );
            m_builder.push( inst::andq_mr { GprMem { dst }, k } );

            m_builder.push( inst::MovImm { .dst = k, .imm = static_cast< int64_t >( 0x0101010101010101ull ) } );
            m_builder.push( inst::imulq_rm { dst, GprMem { k } } );
            m_builder.push( inst::shrq_mi8 { GprMem { dst }, 56 } );
        }

        void lower_mulhi( const ir::IRInst& inst, const bool is_signed )
        {
            const auto ty   = type_of( inst.result );
            const auto bits = ir::bit_width( ty );
            const auto dst  = reg_for( inst.result );
            const auto lhs  = reg_for( operand( inst, 0 ) );
            const auto rhs  = reg_for( operand( inst, 1 ) );

            if ( bits == 64 )
            {
                constexpr auto rax = Reg::from_preg( RAX );
                constexpr auto rdx = Reg::from_preg( RDX );

                mov( rax, lhs );
                m_builder.push( inst::MovImm { .dst = rdx, .imm = 0 } );
                if ( is_signed ) m_builder.push( inst::imulq_m { GprMem { rhs }, rax, rdx } );
                else
                    m_builder.push( inst::mulq_m { GprMem { rhs }, rax, rdx } );
                mov( dst, rdx );
                return;
            }

            const auto t = temp( );
            extend_to_64( dst, lhs, ty, is_signed );
            extend_to_64( t, rhs, ty, is_signed );
            m_builder.push( inst::imulq_rm { dst, GprMem { t } } );
            if ( is_signed ) m_builder.push( inst::sarq_mi8 { GprMem { dst }, static_cast< int8_t >( bits ) } );
            else
                m_builder.push( inst::shrq_mi8 { GprMem { dst }, static_cast< int8_t >( bits ) } );
        }

        void lower_trap_if( const ir::IRInst& inst, const CC cc )
        {
            const auto taken = emit_cond( operand( inst, 0 ) );
            m_builder.push( inst::TrapIf { .cc = cc == CC::NE ? taken : invert( taken ), .code = ir::trap_code( inst ) } );
        }

        [[nodiscard]] Reg temp_float( ) noexcept
        { return Reg::from_vreg( alloc_vreg( ir::Type::f64 ) ); }

        void lower_fconst( const ir::IRInst& inst )
        {
            const auto t = temp( );
            m_builder.push( inst::MovImm { .dst = t, .imm = static_cast< int64_t >( inst.imm ) } );
            if ( inst.op == ir::IROp::f64const ) m_builder.push( inst::movq_a { reg_for( inst.result ), GprMem { t } } );
            else
                m_builder.push( inst::movd_a { reg_for( inst.result ), GprMem { t } } );
        }

        void lower_bitcast( const ir::IRInst& inst )
        {
            const auto dst  = reg_for( inst.result );
            const auto src  = reg_for( operand( inst, 0 ) );
            const bool wide = ir::bit_width( type_of( inst.result ) ) == 64;
            if ( ir::is_float( type_of( inst.result ) ) )
            {
                if ( wide ) m_builder.push( inst::movq_a { dst, GprMem { src } } );
                else
                    m_builder.push( inst::movd_a { dst, GprMem { src } } );
            }
            else
            {
                if ( wide ) m_builder.push( inst::movq_b { GprMem { dst }, src } );
                else
                    m_builder.push( inst::movd_b { GprMem { dst }, src } );
            }
        }

        template < typename SS, typename SD >
        void lower_fbin( const ir::IRInst& inst )
        {
            const auto   dst = reg_for( inst.result );
            const XmmMem rhs { reg_for( operand( inst, 1 ) ) };
            mov( dst, reg_for( operand( inst, 0 ) ) );
            if ( type_of( inst.result ) == ir::Type::f64 ) m_builder.push( SD { dst, rhs } );
            else
                m_builder.push( SS { dst, rhs } );
        }

        void lower_fminmax( const ir::IRInst& inst )
        {
            const auto dst = reg_for( inst.result );
            mov( dst, reg_for( operand( inst, 1 ) ) );
            m_builder.push( inst::XmmMinMax { .is_min = inst.op == ir::IROp::fmin,
                                              .f64    = type_of( inst.result ) == ir::Type::f64,
                                              .lhs    = reg_for( operand( inst, 0 ) ),
                                              .dst    = dst } );
        }

        void lower_fsign( const ir::IRInst& inst )
        {
            const bool     f64  = type_of( inst.result ) == ir::Type::f64;
            const uint64_t sign = f64 ? uint64_t { 1 } << 63 : uint64_t { 1 } << 31;
            const uint64_t bits = inst.op == ir::IROp::fneg ? sign : ( f64 ? ~sign : sign - 1 );
            const auto     g    = temp( );
            const auto     m    = temp_float( );
            const auto     dst  = reg_for( inst.result );
            m_builder.push( inst::MovImm { .dst = g, .imm = static_cast< int64_t >( bits ) } );
            m_builder.push( inst::movq_a { m, GprMem { g } } );
            mov( dst, reg_for( operand( inst, 0 ) ) );
            if ( inst.op == ir::IROp::fneg ) m_builder.push( inst::xorps { dst, XmmMem { m } } );
            else
                m_builder.push( inst::andps { dst, XmmMem { m } } );
        }

        void lower_fcopysign( const ir::IRInst& inst )
        {
            const auto dst  = reg_for( inst.result );
            const auto g    = temp( );
            const auto mask = temp_float( );
            const auto diff = temp_float( );
            const auto from = reg_for( operand( inst, 0 ) );
            const int  sign = type_of( inst.result ) == ir::Type::f64 ? 63 : 31;
            m_builder.push( inst::MovImm { .dst = g, .imm = static_cast< int64_t >( uint64_t { 1 } << sign ) } );
            m_builder.push( inst::movq_a { mask, GprMem { g } } );
            mov( diff, from );
            m_builder.push( inst::xorps { diff, XmmMem { reg_for( operand( inst, 1 ) ) } } );
            m_builder.push( inst::andps { diff, XmmMem { mask } } );
            mov( dst, from );
            m_builder.push( inst::xorps { dst, XmmMem { diff } } );
        }

        void lower_round( const ir::IRInst& inst, const inst::Rounding mode )
        {
            const auto dst = reg_for( inst.result );
            const auto src = reg_for( operand( inst, 0 ) );
            const bool f64 = type_of( inst.result ) == ir::Type::f64;

            if ( m_flags.has_sse41 )
            {
                const auto imm = static_cast< int8_t >( mode );
                if ( f64 ) m_builder.push( inst::roundsd { dst, XmmMem { src }, imm } );
                else
                    m_builder.push( inst::roundss { dst, XmmMem { src }, imm } );
                return;
            }

            mov( dst, src );
            m_builder.push( inst::XmmRound { .mode = mode, .f64 = f64, .dst = dst, .tmp_gpr = temp( ), .tmp_xmm = temp_float( ) } );
        }

        void push_ucomis( const Reg a, const Reg b, const ir::Type ty )
        {
            if ( ty == ir::Type::f64 ) m_builder.push( inst::ucomisd { a, XmmMem { b } } );
            else
                m_builder.push( inst::ucomiss { a, XmmMem { b } } );
        }

        CC emit_fcmp( const ir::IRInst& inst )
        {
            using enum ir::FloatCC;
            const auto ty = type_of( operand( inst, 0 ) );
            auto       a  = reg_for( operand( inst, 0 ) );
            auto       b  = reg_for( operand( inst, 1 ) );
            const auto cc = ir::float_cc( inst );

            CC   x { };
            bool swap { };
            switch ( cc )
            {
                case ord: x = CC::NP; break;
                case uno: x = CC::P; break;
                case eq: x = CC::E; break;
                case ne: x = CC::NE; break;
                case one: x = CC::NE; break;
                case ueq: x = CC::E; break;
                case gt: x = CC::A; break;
                case ge: x = CC::AE; break;
                case lt:
                    x    = CC::A;
                    swap = true;
                    break;
                case le:
                    x    = CC::AE;
                    swap = true;
                    break;
                case ult: x = CC::B; break;
                case ule: x = CC::BE; break;
                case ugt:
                    x    = CC::B;
                    swap = true;
                    break;
                case uge:
                    x    = CC::BE;
                    swap = true;
                    break;
            }
            if ( swap ) std::swap( a, b );

            push_ucomis( a, b, ty );
            return x;
        }

        void lower_fcmp( const ir::IRInst& inst )
        {
            using enum ir::FloatCC;
            const auto dst = reg_for( inst.result );
            const auto cc  = ir::float_cc( inst );

            m_builder.push( inst::setcc_m8 { GprMem { dst }, emit_fcmp( inst ) } );
            if ( cc == eq || cc == ne )
            {
                const auto t = temp( );
                m_builder.push( inst::setcc_m8 { GprMem { t }, cc == eq ? CC::NP : CC::P } );
                if ( cc == eq ) m_builder.push( inst::andb_mr { GprMem { dst }, t } );
                else
                    m_builder.push( inst::orb_mr { GprMem { dst }, t } );
            }
            m_builder.push( inst::movzxq_rm8 { dst, GprMem { dst } } );
        }

        void lower_fcvt_from_int( const ir::IRInst& inst, const bool is_signed )
        {
            const auto dst  = reg_for( inst.result );
            const bool f64  = type_of( inst.result ) == ir::Type::f64;
            const auto src  = reg_for( operand( inst, 0 ) );
            const auto bits = ir::bit_width( type_of( operand( inst, 0 ) ) );

            if ( !is_signed && bits == 64 )
            {
                m_builder.push( inst::CvtU64ToFloat { .f64 = f64, .src = src, .dst = dst, .tmp = temp( ) } );
                return;
            }

            auto from = src;
            bool wide = bits == 64;
            if ( is_signed && bits < 32 )
            {
                from = temp( );
                if ( bits == 8 ) m_builder.push( inst::movsxl_rm8 { from, GprMem { src } } );
                else
                    m_builder.push( inst::movsxl_rm16 { from, GprMem { src } } );
            }
            else if ( !is_signed )
            {
                from = temp( );
                wide = true;
                if ( bits == 8 ) m_builder.push( inst::movzxq_rm8 { from, GprMem { src } } );
                else if ( bits == 16 )
                    m_builder.push( inst::movzxq_rm16 { from, GprMem { src } } );
                else
                    m_builder.push( inst::movl_mr { GprMem { from }, src } );
            }

            const GprMem rm { from };
            if ( f64 )
            {
                if ( wide ) m_builder.push( inst::cvtsi2sdq { dst, rm } );
                else
                    m_builder.push( inst::cvtsi2sdl { dst, rm } );
            }
            else
            {
                if ( wide ) m_builder.push( inst::cvtsi2ssq { dst, rm } );
                else
                    m_builder.push( inst::cvtsi2ssl { dst, rm } );
            }
        }

        void lower_fcvt_to_int( const ir::IRInst& inst, const bool is_signed, const bool sat )
        {
            const auto dst  = reg_for( inst.result );
            const auto src  = reg_for( operand( inst, 0 ) );
            const bool f64  = type_of( operand( inst, 0 ) ) == ir::Type::f64;
            const auto bits = ir::bit_width( type_of( inst.result ) );

            if ( !is_signed && bits == 64 )
            {
                m_builder.push(
                    inst::CvtFloatToU64 { .f64 = f64, .sat = sat, .src = src, .dst = dst, .tmp_gpr = temp( ), .tmp_xmm = temp_float( ) } );
                return;
            }
            if ( is_signed && bits >= 32 )
            {
                m_builder.push( inst::CvtFloatToSint { .f64     = f64,
                                                       .sat     = sat,
                                                       .bits    = bits,
                                                       .src     = src,
                                                       .dst     = dst,
                                                       .tmp_gpr = temp( ),
                                                       .tmp_xmm = temp_float( ) } );
                return;
            }

            const auto wide = temp( );
            m_builder.push( inst::CvtFloatToSint { .f64     = f64,
                                                   .sat     = sat,
                                                   .bits    = 64,
                                                   .src     = src,
                                                   .dst     = wide,
                                                   .tmp_gpr = temp( ),
                                                   .tmp_xmm = temp_float( ) } );

            const int64_t hi = is_signed ? ( int64_t { 1 } << ( bits - 1 ) ) - 1 : static_cast< int64_t >( ( uint64_t { 1 } << bits ) - 1 );
            const int64_t lo = is_signed ? -( int64_t { 1 } << ( bits - 1 ) ) : 0;
            for ( const auto& [ bound, cc ] : {
                      std::pair {hi, CC::G},
                       std::pair {lo, CC::L}
            } )
            {
                const auto c = temp( );
                m_builder.push( inst::MovImm { .dst = c, .imm = bound } );
                m_builder.push( inst::cmpq_mr { GprMem { wide }, c } );
                if ( sat ) m_builder.push( inst::cmovq_rm { wide, GprMem { c }, cc } );
                else
                    m_builder.push( inst::TrapIf { .cc = cc, .code = ir::TrapCode::integer_overflow } );
            }
            mov( dst, wide );
        }

        void lower_select( const ir::IRInst& inst )
        {
            const auto dst = reg_for( inst.result );
            mov( dst, reg_for( operand( inst, 2 ) ) );
            const auto cc = emit_cond( operand( inst, 0 ) );
            if ( dst.rc( ) == RegClass::Float )
            {
                m_builder.push( inst::XmmCmove { .cc = cc, .dst = dst, .src = reg_for( operand( inst, 1 ) ) } );
                return;
            }
            m_builder.push( inst::cmovq_rm { dst, GprMem { reg_for( operand( inst, 1 ) ) }, cc } );
        }

        [[nodiscard]] bool is_zero_extended( const ir::ValueRef ref ) const noexcept
        {
            const auto id = m_fn->values[ ref.id ].inst.id;
            if ( id >= m_fn->insts.size( ) ) return false;
            const auto op = m_fn->insts[ id ].op;
            return op == ir::IROp::icmp || op == ir::IROp::fcmp || op == ir::IROp::load;
        }

        void lower_extend( const ir::IRInst& inst, const bool is_signed )
        {
            const auto   dst = reg_for( inst.result );
            const auto   reg = reg_for( operand( inst, 0 ) );
            const GprMem src { reg };

            if ( !is_signed && is_zero_extended( operand( inst, 0 ) ) ) return mov( dst, reg );

            switch ( ir::bit_width( type_of( operand( inst, 0 ) ) ) )
            {
                case 8:
                    if ( is_signed ) m_builder.push( inst::movsxq_rm8 { dst, src } );
                    else
                        m_builder.push( inst::movzxq_rm8 { dst, src } );
                    break;
                case 16:
                    if ( is_signed ) m_builder.push( inst::movsxq_rm16 { dst, src } );
                    else
                        m_builder.push( inst::movzxq_rm16 { dst, src } );
                    break;
                case 32:
                    if ( is_signed ) m_builder.push( inst::movsxdq_rm32 { dst, src } );
                    else
                        m_builder.push( inst::movl_rm { dst, src } );
                    break;
                default: mov( dst, reg ); break;
            }
        }

        void lower_ireduce( const ir::IRInst& inst )
        { mov( reg_for( inst.result ), reg_for( operand( inst, 0 ) ) ); }

        void lower_block_args( const std::span< const ir::ValueRef > args, const ir::IRBlock& target )
        {
            assert( args.size( ) == target.params_count );

            struct Copy
            {
                VReg     dst { };
                VReg     src { };
                ir::Type ty { };
            };

            std::vector< Copy > copies;
            copies.reserve( args.size( ) );
            for ( uint16_t i { 0 }; i < target.params_count; ++i )
            {
                const auto dst = vreg_for( m_fn->block_params[ target.params_offset + i ] );
                if ( const auto src = vreg_for( args[ i ] ); dst != src )
                    copies.push_back( { .dst = dst, .src = src, .ty = m_fn->values[ args[ i ].id ].type } );
            }

            const auto overlaps = std::ranges::any_of( copies,
                                                       [ & ]( const Copy& c )
                                                       {
                                                           return std::ranges::any_of( copies,
                                                                                       [ & ]( const Copy& d )
                                                                                       {
                                                                                           return c.src == d.dst;
                                                                                       } );
                                                       } );

            if ( !overlaps )
            {
                for ( const auto& c : copies ) mov( Reg::from_vreg( c.dst ), Reg::from_vreg( c.src ) );
                return;
            }

            std::vector< VReg > temps;
            temps.reserve( copies.size( ) );
            for ( const auto& c : copies )
            {
                temps.push_back( alloc_vreg( c.ty ) );
                mov( Reg::from_vreg( temps.back( ) ), Reg::from_vreg( c.src ) );
            }

            for ( std::size_t i { 0 }; i < copies.size( ); ++i ) mov( Reg::from_vreg( copies[ i ].dst ), Reg::from_vreg( temps[ i ] ) );
        }

        struct CallTarget
        {
            std::optional< ir::ExternalName > name { };
            Reg                               reg { };
        };

        void copy_byval( const Reg src, const StackStruct& dst )
        {
            for ( int32_t off { }; off < static_cast< int32_t >( dst.size ); off += 8 )
            {
                const auto tmp = Reg::from_vreg( alloc_vreg( ir::Type::i64 ) );
                m_builder.push( inst::movq_rm { tmp, GprMem { AddressMode { .base = src, .disp = off } } } );
                m_builder.push( inst::movq_mr { GprMem { outgoing_arg( dst.offset + off ) }, tmp } );
            }
        }

        void emit_call( const ir::IRInst& inst, const std::span< const ir::AbiParam > params, const ir::Type ret, const CallConv cc,
                        const uint16_t first_arg, const CallTarget target, const bool variadic )
        {
            std::vector< ir::Type > rets;
            if ( ret != ir::Type::unit ) rets.push_back( ret );

            const auto csig = m_abi.compute( cc, params, rets );

            const auto arg = [ & ]( const std::size_t idx )
            {
                return reg_for( m_fn->operands[ inst.ops_offset + first_arg + idx ] );
            };

            for ( auto i { 0uz }; i < params.size( ); ++i )
            {
                if ( const auto& loc = csig.params[ i ]; loc.is_struct( ) )
                {
                    copy_byval( arg( i ), loc.stack_struct( ) );
                    continue;
                }

                if ( const auto& loc = csig.params[ i ]; loc.is_stack( ) )
                {
                    const auto slot = outgoing_arg( loc.stack_offset( ) );
                    if ( loc.ty == ir::Type::f32 ) m_builder.push( inst::movss_mr { slot, arg( i ) } );
                    else if ( loc.ty == ir::Type::f64 )
                        m_builder.push( inst::movsd_mr { slot, arg( i ) } );
                    else
                        m_builder.push( inst::movq_mr { GprMem { slot }, arg( i ) } );
                }
            }

            std::vector< PReg > args;
            args.reserve( params.size( ) );
            for ( auto i { 0uz }; i < params.size( ); ++i )
            {
                const auto& loc = csig.params[ i ];
                if ( !loc.is_reg( ) ) continue;
                args.push_back( loc.reg( ) );
                mov( Reg::from_preg( loc.reg( ) ), arg( i ) );
            }

            if ( variadic && cc == CallConv::WindowsFastcall )
                for ( auto i { 0uz }; i < std::min( csig.params.size( ), std::size( k_win64_int_args ) ); ++i )
                    if ( const auto& l = csig.params[ i ]; l.is_reg( ) && l.reg( ).rc( ) == RegClass::Float )
                    {
                        const auto gpr = k_win64_int_args[ i ];
                        m_builder.push( inst::movq_b { GprMem { Reg::from_preg( gpr ) }, Reg::from_preg( l.reg( ) ) } );
                        args.push_back( gpr );
                    }

            if ( variadic && cc == CallConv::SystemV )
            {
                const auto vec_regs = std::ranges::count_if( csig.params,
                                                             []( const ArgLoc& l )
                                                             {
                                                                 return l.is_reg( ) && l.reg( ).rc( ) == RegClass::Float;
                                                             } );
                m_builder.push( inst::MovImm { .dst = Reg::from_preg( RAX ), .imm = vec_regs } );
                args.push_back( RAX );
            }

            const auto ret_preg = rets.empty( ) ? PReg::invalid( ) : csig.rets[ 0 ].reg( );

            std::vector< PReg > clobbers;
            for ( const auto callee_env = env_for( cc ); const auto& cls : callee_env.preferred )
                clobbers.insert( clobbers.end( ), cls.begin( ), cls.end( ) );

            support::Box info {
                inst::CallInfo { .args            = std::move( args ),
                                .ret             = ret_preg,
                                .clobbers        = std::move( clobbers ),
                                .cc              = cc,
                                .stack_arg_bytes = csig.stack_arg_bytes }
            };

            if ( target.name ) m_builder.push( inst::Call { .name = *target.name, .info = std::move( info ) } );
            else
                m_builder.push( inst::CallInd { .target = target.reg, .info = std::move( info ) } );

            if ( ret_preg.valid( ) ) mov( reg_for( inst.result ), Reg::from_preg( ret_preg ) );
        }

        void lower_call( const ir::IRInst& inst )
        {
            const auto& [ name, ret, params_offset, params_count, cc, colocated, variadic ] = m_fn->ext_funcs[ inst.imm ];
            const auto params = m_fn->ext_param_types.subspan( params_offset, params_count );

            std::vector< ir::AbiParam > all { params.begin( ), params.end( ) };
            for ( auto i = params.size( ); i < inst.ops_count; ++i )
                all.emplace_back( type_of( operand( inst, static_cast< uint16_t >( i ) ) ) );

            if ( colocated )
            {
                emit_call( inst, all, ret, cc, 0, CallTarget { .name = name }, variadic );
                return;
            }

            const auto target = Reg::from_vreg( alloc_vreg( ir::Type::i64 ) );
            m_builder.push( inst::LoadExtName { .dst = target, .name = name } );
            emit_call( inst, all, ret, cc, 0, CallTarget { .reg = target }, variadic );
        }

        void lower_call_indirect( const ir::IRInst& inst )
        {
            const auto& sig    = m_fn->signatures[ inst.imm ];
            const auto  params = m_fn->ext_param_types.subspan( sig.params_offset, sig.params_count );

            std::vector< ir::AbiParam > all { params.begin( ), params.end( ) };
            for ( auto i = params.size( ) + 1; i < inst.ops_count; ++i )
                all.emplace_back( type_of( operand( inst, static_cast< uint16_t >( i ) ) ) );

            emit_call( inst, all, sig.ret, sig.cc, 1, CallTarget { .reg = reg_for( m_fn->operands[ inst.ops_offset ] ) }, sig.variadic );
        }

        [[nodiscard]] static constexpr CC icmp_cc( const ir::ICmpCC cc ) noexcept
        {
            switch ( cc )
            {
                case ir::ICmpCC::eq: return CC::E;
                case ir::ICmpCC::ne: return CC::NE;
                case ir::ICmpCC::slt: return CC::L;
                case ir::ICmpCC::sle: return CC::LE;
                case ir::ICmpCC::sgt: return CC::G;
                case ir::ICmpCC::sge: return CC::GE;
                case ir::ICmpCC::ult: return CC::B;
                case ir::ICmpCC::ule: return CC::BE;
                case ir::ICmpCC::ugt: return CC::A;
                case ir::ICmpCC::uge: return CC::AE;
            }
            std::unreachable( );
        }
    };
} // namespace xiao::x86_64
