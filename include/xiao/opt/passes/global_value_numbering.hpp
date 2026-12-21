#pragma once

#include <xiao/ir/dominators.hpp>
#include <xiao/opt/editor.hpp>
#include <xiao/opt/passes/dead_code_elim.hpp>
#include <array>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

namespace xiao::opt
{
    namespace detail
    {
        struct GVNKey
        {
            ir::IROp                  op { };
            ir::ICmpCC                cc { };
            ir::Type                  type { };
            uint16_t                  count { };
            uint32_t                  block { };
            uint64_t                  imm { };
            std::array< uint32_t, 3 > ops { };

            bool operator== ( const GVNKey& ) const = default;
        };

        struct GVNKeyHash
        {
            [[nodiscard]] std::size_t operator( ) ( const GVNKey& key ) const noexcept
            {
                auto hash = std::hash< uint64_t > { }( key.imm );
                for ( const uint64_t part :
                      { static_cast< uint64_t >( key.op ), static_cast< uint64_t >( key.cc ), static_cast< uint64_t >( key.type ),
                        static_cast< uint64_t >( key.block ), static_cast< uint64_t >( key.ops[ 0 ] ),
                        static_cast< uint64_t >( key.ops[ 1 ] ), static_cast< uint64_t >( key.ops[ 2 ] ) } )
                    hash = ( hash ^ part ) * 0x100000001B3ull;
                return hash;
            }
        };

        [[nodiscard]] constexpr bool is_commutative( const ir::IRInst& inst ) noexcept
        {
            using enum ir::IROp;
            switch ( inst.op )
            {
                case iadd:
                case imul:
                case band:
                case bor:
                case bxor: return true;
                case icmp: return inst.cc == ir::ICmpCC::eq || inst.cc == ir::ICmpCC::ne;
                default: return false;
            }
        }

        [[nodiscard]] constexpr bool is_constant( const ir::IROp op ) noexcept
        { return op == ir::IROp::iconst || op == ir::IROp::f32const || op == ir::IROp::f64const; }
    } // namespace detail

    struct Frame
    {
        uint32_t    block;
        uint32_t    next;
        std::size_t mark;
    };

    inline void number_values( FuncEditor& editor )
    {
        const auto& fn = editor.func( );
        const auto  n  = static_cast< uint32_t >( fn.blocks.size( ) );
        if ( n == 0 ) return;

        const ir::DomTree                      dom { fn };
        std::vector< std::vector< uint32_t > > children( n );
        for ( uint32_t b { 1 }; b < n; ++b )
            if ( dom.is_reachable( b ) ) children[ dom.idom( b ) ].push_back( b );

        std::unordered_map< detail::GVNKey, ir::ValueRef, detail::GVNKeyHash > table;
        std::vector< detail::GVNKey >                                          added;

        const auto visit = [ & ]( const uint32_t b )
        {
            const auto& block = fn.blocks[ b ];
            for ( uint32_t i { block.insts_offset }; i < block.insts_offset + block.insts_count; ++i )
            {
                const auto& inst = fn.insts[ i ];
                if ( editor.is_removed( i ) || !is_pure( inst.op ) || inst.ops_count > 3 ) continue;
                if ( editor.resolve( inst.result ) != inst.result ) continue;

                detail::GVNKey key { .op    = inst.op,
                                     .cc    = inst.cc,
                                     .type  = fn.values[ inst.result.id ].type,
                                     .count = inst.ops_count,
                                     .block = detail::is_constant( inst.op ) ? b : ~0u,
                                     .imm   = inst.imm };

                for ( uint16_t k { }; k < inst.ops_count; ++k ) key.ops[ k ] = editor.operand( inst, k ).id;
                if ( detail::is_commutative( inst ) && key.ops[ 1 ] < key.ops[ 0 ] ) std::swap( key.ops[ 0 ], key.ops[ 1 ] );

                if ( const auto found = table.find( key ); found != table.end( ) )
                {
                    editor.replace_uses( inst.result, found->second );
                    editor.remove( i );
                    continue;
                }

                table.emplace( key, inst.result );
                added.push_back( key );
            }
        };

        std::vector< Frame > stack {
            { 0, 0, 0 }
        };

        visit( 0 );

        while ( !stack.empty( ) )
        {
            auto& [ block, next, mark ] = stack.back( );
            if ( next < children[  block ].size( ) )
            {
                const auto child = children[  block ][ next++ ];
                stack.push_back( { child, 0, added.size( ) } );
                visit( child );
                continue;
            }

            for ( ; added.size( ) > mark; added.pop_back( ) ) table.erase( added.back( ) );
            stack.pop_back( );
        }
    }
} // namespace xiao::opt