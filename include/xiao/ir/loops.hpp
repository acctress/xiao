#pragma once

#include <xiao/ir/dominators.hpp>
#include <cstdint>
#include <vector>

namespace xiao::ir
{
    struct Loop
    {
        uint32_t header { };
        uint32_t parent { };
    };

    class LoopTree
    {
    public:
        static constexpr uint32_t NONE = ~0u;

        LoopTree( const IRFunction& fn, const DomTree& dom )
        {
            const auto n = static_cast< uint32_t >( fn.blocks.size( ) );
            m_innermost.assign( n, NONE );

            std::vector< std::vector< uint32_t > > preds( n );
            for ( uint32_t b { }; b < n; ++b )
            {
                if ( !dom.is_reachable( b ) ) continue;
                const auto& block = fn.blocks[ b ];
                for ( uint32_t k { }; k < block.succs_count; ++k ) preds[ fn.succs[ block.succs_offset + k ].id ].push_back( b );
            }

            std::vector< uint32_t > work;
            for ( const auto header : dom.order( ) )
            {
                for ( const auto p : preds[ header ] )
                    if ( dom.block_dominates( header, p ) ) work.push_back( p );

                if ( work.empty( ) ) continue;

                const auto loop = static_cast< uint32_t >( m_loops.size( ) );
                m_loops.push_back( { .header = header, .parent = m_innermost[ header ] } );
                m_innermost[ header ] = loop;

                while ( !work.empty( ) )
                {
                    const auto b = work.back( );
                    work.pop_back( );

                    if ( m_innermost[ b ] == loop ) continue;
                    m_innermost[ b ] = loop;
                    work.insert( work.end( ), preds[ b ].begin( ), preds[ b ].end( ) );
                }
            }
        }

        [[nodiscard]] uint32_t size( ) const noexcept
        { return static_cast< uint32_t >( m_loops.size( ) ); }

        [[nodiscard]] uint32_t innermost( const uint32_t block ) const noexcept
        { return m_innermost[ block ]; }

        [[nodiscard]] uint32_t header( const uint32_t loop ) const noexcept
        { return m_loops[ loop ].header; }

        [[nodiscard]] uint32_t parent( const uint32_t loop ) const noexcept
        { return m_loops[ loop ].parent; }

    private:
        std::vector< Loop >     m_loops { };
        std::vector< uint32_t > m_innermost { };
    };
} // namespace xiao::ir