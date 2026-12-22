#pragma once

#include <xiao/ir/builder.hpp>
#include <xiao/ir/function.hpp>
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <vector>

namespace xiao::opt
{
    class FuncEditor
    {
    public:
        explicit FuncEditor( ir::IRFunction& fn ) : m_fn { fn } { }

        [[nodiscard]] ir::IRFunction& func( ) noexcept
        { return m_fn; }

        [[nodiscard]] const ir::IRFunction& func( ) const noexcept
        { return m_fn; }

        [[nodiscard]] ir::ValueRef resolve( ir::ValueRef val ) const noexcept
        {
            while ( val.id < m_alias.size( ) && m_alias[ val.id ].id != ~0u ) val = m_alias[ val.id ];
            return val;
        }

        [[nodiscard]] ir::ValueRef operand( const ir::IRInst& inst, const uint16_t k ) const noexcept
        { return resolve( m_fn.operands[ inst.ops_offset + k ] ); }

        [[nodiscard]] std::optional< uint64_t > constant( const ir::ValueRef value ) const
        {
            const auto def = m_fn.values[ resolve( value ).id ].inst.id;
            if ( def == ~0u || is_removed( def ) || m_fn.insts[ def ].op != ir::IROp::iconst ) return std::nullopt;
            return m_fn.insts[ def ].imm;
        }

        ir::ValueRef insert_before( const uint32_t before, ir::IRInst inst, const ir::Type type,
                                    const std::initializer_list< ir::ValueRef > ops = { } )
        {
            const auto id = static_cast< uint32_t >( m_fn.insts.size( ) );

            inst.result     = ir::ValueRef { static_cast< uint32_t >( m_fn.values.size( ) ) };
            inst.ops_offset = static_cast< uint32_t >( m_fn.operands.size( ) );
            inst.ops_count  = static_cast< uint16_t >( ops.size( ) );

            for ( const auto op : ops ) append( m_fn.operands, m_operands, op );
            append( m_fn.values, m_values, ir::Value { .type = type, .inst = ir::InstRef { id } } );
            append( m_fn.insts, m_insts, inst );
            if ( !m_fn.srclocs.empty( ) ) append( m_fn.srclocs, m_srclocs, uint32_t { m_fn.srclocs[ before ] } );

            m_placed.push_back( { .before = before, .inst = id } );
            m_changed = true;
            return inst.result;
        }

        void move_before( const uint32_t inst, const uint32_t before )
        {
            if ( m_moved.size( ) < m_fn.insts.size( ) ) m_moved.resize( m_fn.insts.size( ), 0 );
            assert( !m_moved[ inst ] && "[xiao::opt::FuncEditor::move_before] instruction was already moved" );

            m_moved[ inst ] = 1;
            m_placed.push_back( { .before = before, .inst = inst } );
            m_changed = true;
        }

        void replace_uses( const ir::ValueRef from, const ir::ValueRef to )
        {
            const auto target = resolve( to );
            assert( target != from && "[xiao::opt::FuncEditor::replace_uses] alias would create a loop" );

            if ( m_alias.size( ) < m_fn.values.size( ) ) m_alias.resize( m_fn.values.size( ), ir::ValueRef { ~0u } );
            m_alias[ from.id ] = target;
            m_changed          = true;
        }

        void remove( const uint32_t inst )
        {
            if ( m_removed.size( ) < m_fn.insts.size( ) ) m_removed.resize( m_fn.insts.size( ), 0 );
            m_removed[ inst ] = 1;
            m_changed         = true;
        }

        [[nodiscard]] bool is_removed( const uint32_t inst ) const noexcept
        { return inst < m_removed.size( ) && m_removed[ inst ]; }

        void mark_changed( ) noexcept
        { m_changed = true; }

        [[nodiscard]] bool changed( ) const noexcept
        { return m_changed; }

        void commit( )
        {
            const auto n = m_fn.blocks.size( );

            std::vector< uint8_t >  reached( n, 0 );
            std::vector< uint32_t > stack { 0 };
            reached[ 0 ] = 1;

            while ( !stack.empty( ) )
            {
                const auto& b = m_fn.blocks[ stack.back( ) ];
                stack.pop_back( );

                for ( uint32_t s { }; s < b.succs_count; ++s )
                {
                    if ( const auto t = m_fn.succs[ b.succs_offset + s ].id; !reached[ t ] )
                    {
                        reached[ t ] = 1;
                        stack.push_back( t );
                    }
                }
            }

            std::vector block_map( n, ~0u );
            uint32_t    kept { 0 };
            for ( uint32_t b { 0 }; b < n; ++b )
                if ( reached[ b ] ) block_map[ b ] = kept++;

            std::vector< ir::IRBlock >  blocks;
            std::vector< ir::IRInst >   insts;
            std::vector< ir::ValueRef > ops;
            std::vector< ir::BlockRef > succs;
            std::vector< ir::ValueRef > params;
            std::vector< uint32_t >     srclocs;
            std::vector                 inst_map( m_fn.insts.size( ), ~0u );

            const auto emit = [ & ]( const uint32_t i )
            {
                if ( is_removed( i ) ) return;

                auto       in    = m_fn.insts[ i ];
                const auto first = static_cast< uint32_t >( ops.size( ) );
                for ( uint16_t k { 0 }; k < in.ops_count; ++k ) ops.push_back( operand( in, k ) );
                in.ops_offset = first;

                inst_map[ i ] = static_cast< uint32_t >( insts.size( ) );
                insts.push_back( in );
                if ( !m_fn.srclocs.empty( ) ) srclocs.push_back( m_fn.srclocs[ i ] );
            };

            std::ranges::stable_sort( m_placed, { }, &Placement::before );

            for ( uint32_t b { 0 }; b < n; ++b )
            {
                if ( !reached[ b ] ) continue;

                const auto& old = m_fn.blocks[ b ];
                auto        blk = old;

                blk.insts_offset = static_cast< uint32_t >( insts.size( ) );

                for ( uint32_t i { old.insts_offset }; i < old.insts_offset + old.insts_count; ++i )
                {
                    for ( const auto& [ before, inst ] : std::ranges::equal_range( m_placed, i, { }, &Placement::before ) ) emit( inst );
                    if ( i >= m_moved.size( ) || !m_moved[ i ] ) emit( i );
                }

                blk.insts_count = static_cast< uint32_t >( insts.size( ) ) - blk.insts_offset;

                blk.succs_offset = static_cast< uint32_t >( succs.size( ) );
                for ( uint32_t s { 0 }; s < old.succs_count; ++s )
                    succs.push_back( ir::BlockRef { block_map[ m_fn.succs[ old.succs_offset + s ].id ] } );

                blk.params_offset = static_cast< uint32_t >( params.size( ) );
                for ( uint16_t p { 0 }; p < old.params_count; ++p ) params.push_back( m_fn.block_params[ old.params_offset + p ] );

                blocks.push_back( blk );
            }

            std::vector< uint8_t > dead( m_fn.values.size( ), 0 );
            for ( auto i { 0uz }; i < m_fn.values.size( ); ++i )
            {
                auto& v = m_fn.values[ i ];
                if ( v.inst.id == ~0u ) continue;
                v.inst    = ir::InstRef { inst_map[ v.inst.id ] };
                dead[ i ] = v.inst.id == ~0u;
            }

            for ( [[maybe_unused]] const auto [ id ] : ops )
                assert( !dead[ id ] && "[xiao::opt::FuncEditor::commit] a removed instruction's result is still used" );

            auto& arena       = *m_fn.arena;
            m_fn.blocks       = ir::copy_to_arena( arena, blocks );
            m_fn.insts        = ir::copy_to_arena( arena, insts );
            m_fn.values       = m_values.empty( ) ? m_fn.values : ir::copy_to_arena( arena, m_values );
            m_fn.operands     = ir::copy_to_arena( arena, ops );
            m_fn.succs        = ir::copy_to_arena( arena, succs );
            m_fn.block_params = ir::copy_to_arena( arena, params );
            m_fn.srclocs      = ir::copy_to_arena( arena, srclocs );

            m_alias.clear( );
            m_removed.clear( );
            m_moved.clear( );
            m_placed.clear( );
            m_insts.clear( );
            m_operands.clear( );
            m_values.clear( );
            m_srclocs.clear( );
            m_changed = false;
        }

    private:
        struct Placement
        {
            uint32_t before { };
            uint32_t inst { };
        };

        ir::IRFunction&             m_fn;
        std::vector< ir::ValueRef > m_alias { };
        std::vector< uint8_t >      m_removed { };
        std::vector< uint8_t >      m_moved { };
        std::vector< Placement >    m_placed { };
        std::vector< ir::IRInst >   m_insts { };
        std::vector< ir::ValueRef > m_operands { };
        std::vector< ir::Value >    m_values { };
        std::vector< uint32_t >     m_srclocs { };
        bool                        m_changed { };

        template < typename T >
        static void append( std::span< T >& pool, std::vector< T >& storage, const T& item )
        {
            if ( storage.empty( ) ) storage.assign( pool.begin( ), pool.end( ) );
            storage.push_back( item );
            pool = storage;
        }
    };
} // namespace xiao::opt