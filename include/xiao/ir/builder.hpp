//
// Created by griffith on 18/10/2026.
//

#pragma once

#include <xiao/support/list_pool.hpp>
#include <xiao/support/arena.hpp>
#include <xiao/ir/function.hpp>
#include <algorithm>
#include <cassert>
#include <vector>
#include <array>
#include <span>
#include <bit>

namespace xiao::ir
{
    template < typename T >
    static std::span< T > copy_to_arena( support::Arena& arena, const std::vector< T >& src )
    {
        if ( src.empty( ) ) return { };
        auto dst = arena.alloc_array_uninit< T >( src.size( ) );
        std::ranges::copy( src, dst.begin( ) );
        return dst;
    }

    class IRBuilder
    {
    public:
        explicit IRBuilder( IRFunction& fn ) : m_fn { fn } { }

        [[nodiscard]] BlockRef add_block( std::span< const Type > param_types = { } )
        {
            const auto block_id = static_cast< uint32_t >( m_blocks.size( ) );

            IRBlock b { };
            b.succs_offset = static_cast< uint32_t >( m_succs.size( ) );

            auto& params = m_params.emplace_back( );
            for ( const auto ty : param_types ) m_value_lists.push( params, push_value( ty, InstRef { ~0u } ) );

            m_blocks.push_back( b );
            m_edge_args.emplace_back( );
            m_block_inst_starts.push_back( ~0u );
            m_block_inst_ends.push_back( ~0u );

            return BlockRef { block_id };
        }

        [[nodiscard]] BlockRef add_block( std::initializer_list< const Type > param_types )
        { return add_block( std::span { param_types.begin( ), param_types.size( ) } ); }

        [[nodiscard]] FuncRef import_function( const ExternalName name, const std::span< const AbiParam > params, const RetTypes ret,
                                               const codegen::CallConv cc, const bool colocated, const bool variadic = false )
        {
            const auto id = static_cast< uint32_t >( m_ext_funcs.size( ) );
            m_ext_funcs.push_back( ExtFunc {
                .name          = name,
                .ret           = ret,
                .params_offset = static_cast< uint32_t >( m_ext_param_types.size( ) ),
                .params_count  = static_cast< uint16_t >( params.size( ) ),
                .cc            = cc,
                .colocated     = colocated,
                .variadic      = variadic,
            } );

            m_ext_param_types.insert( m_ext_param_types.end( ), params.begin( ), params.end( ) );
            return FuncRef { id };
        }

        [[nodiscard]] FuncRef import_function( const ExternalName name, const std::initializer_list< const AbiParam > params,
                                               const RetTypes ret, const codegen::CallConv cc, const bool colocated,
                                               const bool variadic = false )
        { return import_function( name, std::span { params.begin( ), params.size( ) }, ret, cc, colocated, variadic ); }

        [[nodiscard]] SigRef import_signature( const std::span< const AbiParam > params, const RetTypes ret, const codegen::CallConv cc,
                                               const bool variadic = false )
        {
            m_signatures.push_back( ExtSig { .ret           = ret,
                                             .params_offset = static_cast< uint32_t >( m_ext_param_types.size( ) ),
                                             .params_count  = static_cast< uint16_t >( params.size( ) ),
                                             .cc            = cc,
                                             .variadic      = variadic } );
            m_ext_param_types.insert( m_ext_param_types.end( ), params.begin( ), params.end( ) );
            return SigRef { static_cast< uint32_t >( m_signatures.size( ) - 1 ) };
        }

        [[nodiscard]] SigRef import_signature( const std::initializer_list< const AbiParam > params, const RetTypes ret,
                                               const codegen::CallConv cc, const bool variadic = false )
        { return import_signature( std::span { params.begin( ), params.size( ) }, ret, cc, variadic ); }

        [[nodiscard]] ValueRef func_addr( const Type ty, const FuncRef func )
        { return emit( IROp::func_addr, ty, { }, func.id ); }

        ValueRef call_indirect( const SigRef sig, const ValueRef callee, const std::span< const ValueRef > args )
        {
            std::vector ops { callee };
            ops.insert( ops.end( ), args.begin( ), args.end( ) );
            return emit_call( IROp::call_indirect, m_signatures[ sig.id ].ret, ops, sig.id );
        }

        [[nodiscard]] GlobalValueRef create_global_value( const GlobalValueData& data )
        {
            m_global_values.push_back( data );
            return GlobalValueRef { static_cast< uint32_t >( m_global_values.size( ) - 1 ) };
        }

        [[nodiscard]] StackSlotRef create_stack_slot( const uint32_t size, const uint32_t align )
        {
            assert( std::has_single_bit( align ) && "[xiao::IRBuilder::create_stack_slot] alignment must be n^2" );
            m_stack_slots.push_back(
                StackSlotData { .size = size, .align_shift = static_cast< uint8_t >( std::countr_zero( std::bit_ceil( align ) ) ) } );
            return StackSlotRef { static_cast< uint32_t >( m_stack_slots.size( ) - 1 ) };
        }

        [[nodiscard]] ValueRef symbol_value( const Type ty, const GlobalValueRef gv )
        { return emit( IROp::symbol_value, ty, { }, gv.id ); }

        [[nodiscard]] std::span< const ValueRef > block_params( const BlockRef block ) const
        { return m_value_lists.slice( m_params[ block.id ] ); }

        [[nodiscard]] ValueRef block_param( const BlockRef block, const uint16_t n ) const
        { return block_params( block )[ n ]; }

        ValueRef append_block_param( const BlockRef block, const Type ty )
        {
            const auto v = push_value( ty, InstRef { ~0u } );
            m_value_lists.push( m_params[ block.id ], v );
            return v;
        }

        void remove_block_param( const BlockRef block, const ValueRef param )
        {
            const auto params = block_params( block );
            const auto it     = std::ranges::find( params, param );
            assert( it != params.end( ) && "[IRBuilder::remove_block_param] not a parameter of this block" );
            m_value_lists.remove( m_params[ block.id ], static_cast< uint32_t >( it - params.begin( ) ) );
        }

        void append_branch_arg( const BlockRef pred, const BlockRef target, const ValueRef value )
        {
            const auto& blk = m_blocks[ pred.id ];
            assert( blk.succs_count <= 2 && "[IRBuilder::append_branch_arg] br_table targets take no arguments" );
            for ( uint32_t k = 0; k < blk.succs_count; ++k )
                if ( m_succs[ blk.succs_offset + k ] == target ) m_value_lists.push( m_edge_args[ pred.id ][ k ], value );
        }

        void change_to_alias( const ValueRef from, const ValueRef to )
        {
            const auto original = resolve_aliases( to );
            assert( original != from && "[IRBuilder::change_to_alias] alias would create a loop" );
            if ( m_alias.size( ) < m_values.size( ) ) m_alias.resize( m_values.size( ), ValueRef { ~0u } );
            m_alias[ from.id ] = original;
        }

        [[nodiscard]] ValueRef resolve_aliases( ValueRef v ) const
        {
            while ( v.id < m_alias.size( ) && m_alias[ v.id ].id != ~0u ) v = m_alias[ v.id ];
            return v;
        }

        void set_srcloc( const uint32_t loc )
        {
            if ( !m_srclocs_on ) m_srclocs.assign( m_insts.size( ), ~0u );
            m_srcloc     = loc;
            m_srclocs_on = true;
        }

        [[nodiscard]] BlockRef current_block( ) const noexcept
        { return m_cur; }

        //! @brief Get the n-th parameter of the entry block.
        [[nodiscard]] ValueRef param( const uint16_t n ) const
        { return block_param( BlockRef { 0 }, n ); }

        void switch_to_block( const BlockRef block )
        {
            if ( m_block_inst_starts[ m_cur.id ] != ~0u )
                assert( m_block_inst_ends[ m_cur.id ] != ~0u && "[IRBuilder::switch_to_block] current block not terminated" );

            m_cur = block;
            if ( m_block_inst_starts[ block.id ] == ~0u ) m_block_inst_starts[ block.id ] = static_cast< uint32_t >( m_insts.size( ) );
        }

        [[nodiscard]] ValueRef fadd( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::fadd, a, b ); }

        [[nodiscard]] ValueRef fsub( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::fsub, a, b ); }

        [[nodiscard]] ValueRef fmul( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::fmul, a, b ); }

        [[nodiscard]] ValueRef fdiv( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::fdiv, a, b ); }

        [[nodiscard]] ValueRef fmin( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::fmin, a, b ); }

        [[nodiscard]] ValueRef fmax( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::fmax, a, b ); }

        [[nodiscard]] ValueRef fcopysign( const ValueRef magnitude, const ValueRef sign )
        { return emit_binop( IROp::fcopysign, magnitude, sign ); }

        [[nodiscard]] ValueRef fneg( const ValueRef a )
        { return emit_unary( IROp::fneg, m_values[ a.id ].type, a ); }

        [[nodiscard]] ValueRef fabs( const ValueRef a )
        { return emit_unary( IROp::fabs, m_values[ a.id ].type, a ); }

        [[nodiscard]] ValueRef sqrt( const ValueRef a )
        { return emit_unary( IROp::sqrt, m_values[ a.id ].type, a ); }

        [[nodiscard]] ValueRef ceil( const ValueRef a )
        { return emit_unary( IROp::ceil, m_values[ a.id ].type, a ); }

        [[nodiscard]] ValueRef floor( const ValueRef a )
        { return emit_unary( IROp::floor, m_values[ a.id ].type, a ); }

        [[nodiscard]] ValueRef trunc( const ValueRef a )
        { return emit_unary( IROp::trunc, m_values[ a.id ].type, a ); }

        //! @brief Round to the nearest whole number, halves to even: 2.5 becomes 2. C's `round` gives 3.
        [[nodiscard]] ValueRef nearest( const ValueRef a )
        { return emit_unary( IROp::nearest, m_values[ a.id ].type, a ); }

        [[nodiscard]] ValueRef fcvt_from_sint( const Type ty, const ValueRef a )
        { return emit_unary( IROp::fcvt_from_sint, ty, a ); }

        [[nodiscard]] ValueRef fcvt_from_uint( const Type ty, const ValueRef a )
        { return emit_unary( IROp::fcvt_from_uint, ty, a ); }

        [[nodiscard]] ValueRef fcvt_to_sint( const Type ty, const ValueRef a )
        { return emit_unary( IROp::fcvt_to_sint, ty, a ); }

        [[nodiscard]] ValueRef fcvt_to_uint( const Type ty, const ValueRef a )
        { return emit_unary( IROp::fcvt_to_uint, ty, a ); }

        [[nodiscard]] ValueRef fcvt_to_sint_sat( const Type ty, const ValueRef a )
        { return emit_unary( IROp::fcvt_to_sint_sat, ty, a ); }

        [[nodiscard]] ValueRef fcvt_to_uint_sat( const Type ty, const ValueRef a )
        { return emit_unary( IROp::fcvt_to_uint_sat, ty, a ); }

        [[nodiscard]] Type value_type( const ValueRef v ) const
        { return m_values[ v.id ].type; }

        [[nodiscard]] ValueRef fpromote( const ValueRef a )
        { return emit_unary( IROp::fpromote, Type::f64, a ); }

        [[nodiscard]] ValueRef fdemote( const ValueRef a )
        { return emit_unary( IROp::fdemote, Type::f32, a ); }

        [[nodiscard]] ValueRef fcmp( const FloatCC cc, const ValueRef a, const ValueRef b )
        {
            const ValueRef ops[] = { a, b };
            return emit( IROp::fcmp, Type::i8, ops, static_cast< uint64_t >( cc ) );
        }

        [[nodiscard]] ValueRef f32const( const float v )
        { return emit( IROp::f32const, Type::f32, { }, std::bit_cast< uint32_t >( v ) ); }

        [[nodiscard]] ValueRef f64const( const double v )
        { return emit( IROp::f64const, Type::f64, { }, std::bit_cast< uint64_t >( v ) ); }

        [[nodiscard]] ValueRef bitcast( const Type ty, const ValueRef a )
        { return emit_unary( IROp::bitcast, ty, a ); }

        [[nodiscard]] ValueRef iconst( const Type ty, const uint64_t imm )
        {
            const auto bits = bit_width( ty );
            const auto mask = bits >= 64 ? ~uint64_t { } : ( uint64_t { 1 } << bits ) - 1;
            return emit( IROp::iconst, ty, { }, imm & mask );
        }

        [[nodiscard]] ValueRef i8const( const int8_t v )
        { return iconst( Type::i8, static_cast< uint64_t >( v ) ); }

        [[nodiscard]] ValueRef i16const( const int16_t v )
        { return iconst( Type::i16, static_cast< uint64_t >( v ) ); }

        [[nodiscard]] ValueRef i32const( const int32_t v )
        { return iconst( Type::i32, static_cast< uint64_t >( v ) ); }

        [[nodiscard]] ValueRef i64const( const int64_t v )
        { return iconst( Type::i64, static_cast< uint64_t >( v ) ); }

        [[nodiscard]] ValueRef iconst_like( const ValueRef a, const int64_t imm )
        { return iconst( m_values[ a.id ].type, static_cast< uint64_t >( imm ) ); }

        [[nodiscard]] ValueRef iadd_imm( const ValueRef a, const int64_t imm )
        { return iadd( a, iconst_like( a, imm ) ); }

        [[nodiscard]] ValueRef isub_imm( const ValueRef a, const int64_t imm )
        { return isub( a, iconst_like( a, imm ) ); }

        [[nodiscard]] ValueRef imul_imm( const ValueRef a, const int64_t imm )
        { return imul( a, iconst_like( a, imm ) ); }

        [[nodiscard]] ValueRef idiv_imm( const ValueRef a, const int64_t imm )
        { return idiv( a, iconst_like( a, imm ) ); }

        [[nodiscard]] ValueRef udiv_imm( const ValueRef a, const int64_t imm )
        { return udiv( a, iconst_like( a, imm ) ); }

        [[nodiscard]] ValueRef srem_imm( const ValueRef a, const int64_t imm )
        { return srem( a, iconst_like( a, imm ) ); }

        [[nodiscard]] ValueRef urem_imm( const ValueRef a, const int64_t imm )
        { return urem( a, iconst_like( a, imm ) ); }

        [[nodiscard]] ValueRef band_imm( const ValueRef a, const int64_t imm )
        { return band( a, iconst_like( a, imm ) ); }

        [[nodiscard]] ValueRef bor_imm( const ValueRef a, const int64_t imm )
        { return bor( a, iconst_like( a, imm ) ); }

        [[nodiscard]] ValueRef bxor_imm( const ValueRef a, const int64_t imm )
        { return bxor( a, iconst_like( a, imm ) ); }

        [[nodiscard]] ValueRef ishl_imm( const ValueRef a, const int64_t imm )
        { return ishl( a, iconst_like( a, imm ) ); }

        [[nodiscard]] ValueRef ushr_imm( const ValueRef a, const int64_t imm )
        { return ushr( a, iconst_like( a, imm ) ); }

        [[nodiscard]] ValueRef sshr_imm( const ValueRef a, const int64_t imm )
        { return sshr( a, iconst_like( a, imm ) ); }

        [[nodiscard]] ValueRef rotl_imm( const ValueRef a, const int64_t imm )
        { return rotl( a, iconst_like( a, imm ) ); }

        [[nodiscard]] ValueRef rotr_imm( const ValueRef a, const int64_t imm )
        { return rotr( a, iconst_like( a, imm ) ); }

        [[nodiscard]] ValueRef icmp_imm( const ICmpCC cc, const ValueRef a, const int64_t imm )
        { return icmp( cc, a, iconst_like( a, imm ) ); }

        [[nodiscard]] ValueRef iadd( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::iadd, a, b ); }

        [[nodiscard]] ValueRef isub( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::isub, a, b ); }

        [[nodiscard]] ValueRef imul( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::imul, a, b ); }

        [[nodiscard]] ValueRef idiv( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::idiv, a, b ); }

        [[nodiscard]] ValueRef udiv( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::udiv, a, b ); }

        [[nodiscard]] ValueRef srem( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::srem, a, b ); }

        [[nodiscard]] ValueRef urem( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::urem, a, b ); }

        [[nodiscard]] ValueRef band( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::band, a, b ); }

        [[nodiscard]] ValueRef bor( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::bor, a, b ); }

        [[nodiscard]] ValueRef bxor( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::bxor, a, b ); }

        [[nodiscard]] ValueRef ishl( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::ishl, a, b ); }

        [[nodiscard]] ValueRef ushr( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::ushr, a, b ); }

        [[nodiscard]] ValueRef sshr( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::sshr, a, b ); }

        [[nodiscard]] ValueRef rotl( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::rotl, a, b ); }

        [[nodiscard]] ValueRef rotr( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::rotr, a, b ); }

        [[nodiscard]] ValueRef umulhi( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::umulhi, a, b ); }

        [[nodiscard]] ValueRef smulhi( const ValueRef a, const ValueRef b )
        { return emit_binop( IROp::smulhi, a, b ); }

        [[nodiscard]] ValueRef bswap( const ValueRef a )
        { return emit_unary( IROp::bswap, m_values[ a.id ].type, a ); }

        [[nodiscard]] ValueRef clz( const ValueRef a )
        { return emit_unary( IROp::clz, m_values[ a.id ].type, a ); }

        [[nodiscard]] ValueRef ctz( const ValueRef a )
        { return emit_unary( IROp::ctz, m_values[ a.id ].type, a ); }

        [[nodiscard]] ValueRef popcnt( const ValueRef a )
        { return emit_unary( IROp::popcnt, m_values[ a.id ].type, a ); }

        [[nodiscard]] ValueRef bnot( const ValueRef a )
        { return emit_unary( IROp::bnot, m_values[ a.id ].type, a ); }

        [[nodiscard]] ValueRef ineg( const ValueRef a )
        { return emit_unary( IROp::ineg, m_values[ a.id ].type, a ); }

        [[nodiscard]] ValueRef uextend( const Type ty, const ValueRef a )
        { return emit_unary( IROp::uextend, ty, a ); }

        [[nodiscard]] ValueRef sextend( const Type ty, const ValueRef a )
        { return emit_unary( IROp::sextend, ty, a ); }

        [[nodiscard]] ValueRef ireduce( const Type ty, const ValueRef a )
        { return emit_unary( IROp::ireduce, ty, a ); }

        [[nodiscard]] ValueRef select( const ValueRef cond, const ValueRef a, const ValueRef b )
        {
            const ValueRef ops[] = { cond, a, b };
            return emit( IROp::select, m_values[ a.id ].type, ops );
        }

        [[nodiscard]] ValueRef icmp( const ICmpCC cc, const ValueRef a, const ValueRef b )
        {
            const ValueRef ops[] = { a, b };
            return emit( IROp::icmp, Type::i8, ops, 0, cc );
        }

        void br( const BlockRef target, const std::span< const ValueRef > args = { } )
        { emit_terminator( IROp::br, target, { }, ValueRef { ~0u }, args, { } ); }

        void br_table( const ValueRef idx, const BlockRef def_block, const std::span< const BlockRef > targets )
        {
            auto& block        = m_blocks[ m_cur.id ];
            block.succs_offset = static_cast< uint32_t >( m_succs.size( ) );

            m_succs.insert( m_succs.end( ), targets.begin( ), targets.end( ) );
            m_succs.push_back( def_block );

            block.succs_count = static_cast< uint32_t >( targets.size( ) + 1 );

            emit( IROp::br_table, Type::unit, std::span { &idx, 1 } );
            m_block_inst_ends[ m_cur.id ] = static_cast< uint32_t >( m_insts.size( ) );
        }

        void brif( const ValueRef cond, const BlockRef then_block, const std::span< const ValueRef > then_args, const BlockRef else_block,
                   const std::span< const ValueRef > else_args )
        { emit_terminator( IROp::brif, then_block, else_block, cond, then_args, else_args ); }

        void ret( const ValueRef val = ValueRef { ~0u } )
        { ret( std::span { &val, val.id != ~0u ? 1uz : 0uz } ); }

        void ret( const std::initializer_list< const ValueRef > vals )
        { ret( std::span { vals.begin( ), vals.size( ) } ); }

        void ret( const std::span< const ValueRef > vals )
        {
            emit( IROp::ret, Type::unit, vals );
            m_block_inst_ends[ m_cur.id ] = static_cast< uint32_t >( m_insts.size( ) );
        }

        void trap( const TrapCode code )
        {
            emit( IROp::trap, Type::unit, { }, static_cast< uint64_t >( code ) );
            m_block_inst_ends[ m_cur.id ] = static_cast< uint32_t >( m_insts.size( ) );
        }

        void trapz( const ValueRef cond, const TrapCode code )
        {
            const ValueRef ops[] = { cond };
            emit( IROp::trapz, Type::unit, ops, static_cast< uint64_t >( code ) );
        }

        void trapnz( const ValueRef cond, const TrapCode code )
        {
            const ValueRef ops[] = { cond };
            emit( IROp::trapnz, Type::unit, ops, static_cast< uint64_t >( code ) );
        }

        [[nodiscard]] ValueRef call( const FuncRef callee, const std::span< const ValueRef > args )
        { return emit_call( IROp::call, m_ext_funcs[ callee.id ].ret, args, callee.id ); }

        [[nodiscard]] ValueRef call_result( const ValueRef first, const uint32_t n ) const
        {
            const ValueRef v { first.id + n };
            assert( v.id < m_values.size( ) && m_values[ v.id ].inst.id == m_values[ first.id ].inst.id
                    && "[xiao::ir::IRBuilder::call_result] the call has fewer results" );
            return v;
        }

        [[nodiscard]] ValueRef load( const Type ty, const ValueRef addr, const int32_t offset = 0 )
        {
            const ValueRef ops[] = { addr };
            return emit( IROp::load, ty, ops, static_cast< uint64_t >( static_cast< int64_t >( offset ) ) );
        }

        [[nodiscard]] ValueRef stack_addr( const Type ty, const StackSlotRef ref, const int32_t offset = 0 )
        { return emit( IROp::stack_addr, ty, { }, slot_imm( ref, offset ) ); }

        void store( const ValueRef value, const ValueRef addr, const int32_t offset = 0 )
        {
            const ValueRef ops[] = { value, addr };
            emit( IROp::store, Type::unit, ops, static_cast< uint64_t >( static_cast< int64_t >( offset ) ) );
        }

        void finalise( )
        {
            auto& arena = *m_fn.arena;

            std::vector< ValueRef > ops;
            std::vector< ValueRef > params;
            ops.reserve( m_operands.size( ) );

            for ( std::size_t b = 0; b < m_blocks.size( ); ++b )
            {
                auto&      blk   = m_blocks[ b ];
                const auto start = m_block_inst_starts[ b ] == ~0u ? 0u : m_block_inst_starts[ b ];
                const auto end   = m_block_inst_ends[ b ] == ~0u ? start : m_block_inst_ends[ b ];
                blk.insts_offset = start;
                blk.insts_count  = end - start;

                const auto block_ps = m_value_lists.slice( m_params[ b ] );
                blk.params_offset   = static_cast< uint32_t >( params.size( ) );
                blk.params_count    = static_cast< uint16_t >( block_ps.size( ) );
                params.insert( params.end( ), block_ps.begin( ), block_ps.end( ) );

                for ( auto i = start; i < end; ++i )
                {
                    auto&      inst  = m_insts[ i ];
                    const auto first = static_cast< uint32_t >( ops.size( ) );
                    for ( uint16_t k = 0; k < inst.ops_count; ++k ) ops.push_back( resolve_aliases( m_operands[ inst.ops_offset + k ] ) );
                    if ( inst.op == IROp::br || inst.op == IROp::brif )
                        for ( const auto edge : m_edge_args[ b ] )
                            for ( const auto a : m_value_lists.slice( edge ) ) ops.push_back( resolve_aliases( a ) );
                    inst.ops_offset = first;
                    inst.ops_count  = static_cast< uint16_t >( ops.size( ) - first );
                }
            }

            m_operands = std::move( ops );

            m_fn.blocks          = copy_to_arena< IRBlock >( arena, m_blocks );
            m_fn.insts           = copy_to_arena< IRInst >( arena, m_insts );
            m_fn.operands        = copy_to_arena< ValueRef >( arena, m_operands );
            m_fn.succs           = copy_to_arena< BlockRef >( arena, m_succs );
            m_fn.values          = copy_to_arena< Value >( arena, m_values );
            m_fn.block_params    = copy_to_arena< ValueRef >( arena, params );
            m_fn.ext_funcs       = copy_to_arena< ExtFunc >( arena, m_ext_funcs );
            m_fn.ext_param_types = copy_to_arena< AbiParam >( arena, m_ext_param_types );
            m_fn.global_values   = copy_to_arena< GlobalValueData >( arena, m_global_values );
            m_fn.signatures      = copy_to_arena< ExtSig >( arena, m_signatures );
            m_fn.stack_slots     = copy_to_arena< StackSlotData >( arena, m_stack_slots );
            m_fn.srclocs         = copy_to_arena< uint32_t >( arena, m_srclocs );
        }

    private:
        IRFunction& m_fn;
        BlockRef    m_cur { };

        std::vector< IRBlock >                                          m_blocks;
        std::vector< IRInst >                                           m_insts;
        std::vector< ValueRef >                                         m_operands;
        std::vector< BlockRef >                                         m_succs;
        std::vector< Value >                                            m_values;
        support::ListPool< ValueRef >                                   m_value_lists;
        std::vector< support::EntityList< ValueRef > >                  m_params;
        std::vector< std::array< support::EntityList< ValueRef >, 2 > > m_edge_args;
        std::vector< ValueRef >                                         m_alias;
        std::vector< uint32_t >                                         m_block_inst_starts;
        std::vector< uint32_t >                                         m_block_inst_ends;
        std::vector< ExtFunc >                                          m_ext_funcs;
        std::vector< AbiParam >                                         m_ext_param_types;
        std::vector< GlobalValueData >                                  m_global_values;
        std::vector< ExtSig >                                           m_signatures;
        std::vector< StackSlotData >                                    m_stack_slots;
        std::vector< uint32_t >                                         m_srclocs;
        uint32_t                                                        m_srcloc { ~0u };
        bool                                                            m_srclocs_on { };

        [[nodiscard]] ValueRef push_value( const Type ty, const InstRef inst )
        {
            const auto id = static_cast< uint32_t >( m_values.size( ) );
            m_values.push_back( Value { .type = ty, .inst = inst } );
            return ValueRef { id };
        }

        ValueRef emit( const IROp op, const Type ty, const std::span< const ValueRef > ops, const uint64_t imm = 0, const ICmpCC cc = { } )
        {
            const auto inst_id = static_cast< uint32_t >( m_insts.size( ) );
            const auto vref    = push_value( ty, InstRef { inst_id } );

            IRInst inst { };
            inst.op         = op;
            inst.cc         = cc;
            inst.result     = vref;
            inst.ops_offset = static_cast< uint32_t >( m_operands.size( ) );
            inst.ops_count  = static_cast< uint16_t >( ops.size( ) );
            inst.imm        = imm;

            for ( const auto op_ref : ops ) m_operands.push_back( op_ref );
            m_insts.push_back( inst );
            if ( m_srclocs_on ) m_srclocs.push_back( m_srcloc );
            return vref;
        }

        ValueRef emit_call( const IROp op, const RetTypes ret, const std::span< const ValueRef > args, const uint64_t callee )
        {
            const auto inst  = InstRef { static_cast< uint32_t >( m_insts.size( ) ) };
            const auto first = emit( op, ret.empty( ) ? Type::unit : ret[ 0 ], args, callee );
            for ( auto i { 1uz }; i < ret.size( ); ++i ) ( void ) push_value( ret[ i ], inst );
            return first;
        }

        [[nodiscard]] ValueRef emit_binop( const IROp op, const ValueRef a, const ValueRef b )
        {
            const ValueRef ops[] = { a, b };
            return emit( op, m_values[ a.id ].type, ops );
        }

        [[nodiscard]] ValueRef emit_unary( const IROp op, const Type ty, const ValueRef a )
        {
            const ValueRef ops[] = { a };
            return emit( op, ty, ops );
        }

        void emit_terminator( const IROp op, const BlockRef primary, const BlockRef secondary, const ValueRef cond,
                              const std::span< const ValueRef > primary_args, const std::span< const ValueRef > secondary_args )
        {
            auto& blk        = m_blocks[ m_cur.id ];
            blk.succs_offset = static_cast< uint32_t >( m_succs.size( ) );

            auto& edges = m_edge_args[ m_cur.id ];
            for ( const auto a : primary_args ) m_value_lists.push( edges[ 0 ], a );
            for ( const auto a : secondary_args ) m_value_lists.push( edges[ 1 ], a );

            m_succs.push_back( primary );
            if ( op == IROp::brif )
            {
                m_succs.push_back( secondary );
                blk.succs_count = 2;
            }
            else
            {
                blk.succs_count = 1;
            }

            if ( cond.id != ~0u ) emit( op, Type::unit, std::span { &cond, 1 } );
            else
                emit( op, Type::unit, { } );
            m_block_inst_ends[ m_cur.id ] = static_cast< uint32_t >( m_insts.size( ) );
        }
    };
} // namespace xiao::ir
