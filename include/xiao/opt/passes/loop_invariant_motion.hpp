#pragma once

#include <xiao/ir/dominators.hpp>
#include <xiao/ir/loops.hpp>
#include <xiao/opt/editor.hpp>
#include <xiao/opt/passes/dead_code_elim.hpp>
#include <xiao/opt/passes/global_value_numbering.hpp>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace xiao::opt
{
    inline void hoist_invariants( FuncEditor& editor )
    {
        auto& fn = editor.func( );
        if ( fn.blocks.empty( ) ) return;

        const ir::DomTree  dom { fn };
        const ir::LoopTree loops { fn, dom };

        if ( loops.size( ) == 0 ) return;

        std::vector< uint32_t > home( fn.values.size( ), 0 );
        for ( uint32_t b { }; b < fn.blocks.size( ); ++b )
        {
            const auto& block = fn.blocks[ b ];
            for ( uint16_t p { }; p < block.params_count; ++p ) home[ fn.block_params[ block.params_offset + p ].id ] = b;
            for ( uint32_t i { block.insts_offset }; i < block.insts_offset + block.insts_count; ++i )
                for ( uint32_t r { }; r < ir::result_count( fn, fn.insts[ i ] ); ++r ) home[ fn.insts[ i ].result.id + r ] = b;
        }

        const auto const_def = [ & ]( const ir::ValueRef value )
        {
            const auto def = fn.values[ value.id ].inst.id;
            return def != ~0u && detail::is_constant( fn.insts[ def ].op );
        };

        std::map< std::pair< uint32_t, uint32_t >, ir::ValueRef > copies;

        for ( const auto b : dom.order( ) )
        {
            if ( loops.innermost( b ) == ir::LoopTree::NONE ) continue;

            const auto block = fn.blocks[ b ];
            for ( uint32_t i { block.insts_offset }; i < block.insts_offset + block.insts_count; ++i )
            {
                const auto inst = fn.insts[ i ];
                if ( editor.is_removed( i ) || !is_pure( inst.op ) || detail::is_constant( inst.op ) || inst.op == ir::IROp::icmp )
                    continue;

                const auto available = [ & ]( const uint32_t at )
                {
                    for ( uint16_t k { }; k < inst.ops_count; ++k )
                        if ( const auto v = editor.operand( inst, k ); !const_def( v ) && !dom.block_dominates( home[ v.id ], at ) )
                            return false;
                    return true;
                };

                auto target = ir::LoopTree::NONE;
                for ( auto l = loops.innermost( b ); l != ir::LoopTree::NONE; l = loops.parent( l ) )
                {
                    const auto before = dom.idom( loops.header( l ) );
                    if ( !available( before ) ) break;
                    if ( loops.innermost( before ) == loops.parent( l ) ) target = before;
                }
                if ( target == ir::LoopTree::NONE ) continue;

                const auto end = fn.blocks[ target ].insts_offset + fn.blocks[ target ].insts_count - 1;
                for ( uint16_t k { }; k < inst.ops_count; ++k )
                {
                    const auto v = editor.operand( inst, k );
                    if ( !const_def( v ) || dom.block_dominates( home[ v.id ], target ) ) continue;

                    const auto [ copy, fresh ] = copies.try_emplace( { target, v.id } );
                    if ( fresh ) copy->second = editor.insert_before( end, fn.insts[ fn.values[ v.id ].inst.id ], fn.values[ v.id ].type );
                    fn.operands[ inst.ops_offset + k ] = copy->second;
                }

                editor.move_before( i, end );
                home[ inst.result.id ] = target;
            }
        }
    }
} // namespace xiao::opt