#pragma once

#include <xiao/opt/editor.hpp>
#include <xiao/opt/passes/constant_folding.hpp>
#include <bit>
#include <cstdint>
#include <utility>

namespace xiao::opt
{
    inline void reduce_strength( FuncEditor& editor )
    {
        using enum ir::IROp;

        auto&      fn    = editor.func( );
        const auto count = static_cast< uint32_t >( fn.insts.size( ) );

        for ( uint32_t i { }; i < count; ++i )
        {
            const auto inst = fn.insts[ i ];
            if ( editor.is_removed( i ) ) continue;
            if ( inst.op != imul && inst.op != udiv && inst.op != urem && inst.op != idiv && inst.op != srem ) continue;

            auto x = editor.operand( inst, 0 ), y = editor.operand( inst, 1 );
            if ( inst.op == imul && editor.constant( x ) ) std::swap( x, y );

            const auto k = editor.constant( y );
            if ( !k ) continue;

            const auto ty = fn.values[ inst.result.id ].type;
            const auto w  = ir::bit_width( ty );
            const auto d  = detail::mask( ty, *k );
            if ( d == 1 || !std::has_single_bit( d ) ) continue;

            const auto shift  = static_cast< uint32_t >( std::countr_zero( d ) );
            const auto number = [ & ]( const uint64_t v )
            {
                return editor.insert_before( i, { .op = iconst, .imm = detail::mask( ty, v ) }, ty );
            };
            const auto binary = [ & ]( const ir::IROp op, const ir::ValueRef a, const ir::ValueRef b )
            {
                return editor.insert_before( i, { .op = op }, ty, { a, b } );
            };
            const auto rewrite = [ & ]( const ir::IROp op, const ir::ValueRef a, const ir::ValueRef b )
            {
                fn.insts[ i ].op                   = op;
                fn.operands[ inst.ops_offset ]     = a;
                fn.operands[ inst.ops_offset + 1 ] = b;
                editor.mark_changed( );
            };

            switch ( inst.op )
            {
                case imul: rewrite( ishl, x, number( shift ) ); break;
                case udiv: rewrite( ushr, x, number( shift ) ); break;
                case urem: rewrite( band, x, number( d - 1 ) ); break;
                default:
                {
                    if ( shift == w - 1u ) break;

                    const auto sign   = binary( sshr, x, number( shift - 1 ) );
                    const auto bias   = binary( ushr, sign, number( w - shift ) );
                    const auto biased = binary( iadd, x, bias );

                    if ( inst.op == idiv ) rewrite( sshr, biased, number( shift ) );
                    else
                        rewrite( isub, x, binary( band, biased, number( uint64_t { 0 } - d ) ) );
                }
            }
        }
    }
} // namespace xiao::opt