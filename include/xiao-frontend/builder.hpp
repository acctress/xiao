#pragma once

#include <xiao/ir/builder.hpp>
#include <xiao/support/list_pool.hpp>

#include <cassert>
#include <cstdint>
#include <map>
#include <span>
#include <utility>
#include <vector>

namespace xiao::frontend
{
    struct Variable
    {
        uint32_t id { };
    };

    class FunctionBuilder
    {
    public:
        explicit FunctionBuilder( ir::IRBuilder& ir ) : m_ir { ir } { }

        [[nodiscard]] ir::IRBuilder& ins( ) noexcept
        { return m_ir; }

        [[nodiscard]] ir::BlockRef add_block( std::span< const ir::Type > params = { } )
        {
            const auto b = m_ir.add_block( params );
            m_blocks.emplace_back( );
            return b;
        }

        void switch_to_block( const ir::BlockRef b )
        { m_ir.switch_to_block( b ); }

        void set_srcloc( const uint32_t loc )
        { m_ir.set_srcloc( loc ); }

        [[nodiscard]] Variable declare_var( const ir::Type ty )
        {
            m_var_types.push_back( ty );
            m_defs.emplace_back( );
            return Variable { static_cast< uint32_t >( m_var_types.size( ) - 1 ) };
        }

        void def_var( const Variable var, const ir::ValueRef value )
        { def( var, m_ir.current_block( ), value ); }

        [[nodiscard]] ir::ValueRef use_var( const Variable var )
        {
            use_var_nonlocal( var, m_ir.current_block( ) );
            return run( var );
        }

        void br( const ir::BlockRef target, std::span< const ir::ValueRef > args = { } )
        {
            m_ir.br( target, args );
            declare_pred( target );
        }

        void brif( const ir::ValueRef cond, const ir::BlockRef then_b, std::span< const ir::ValueRef > then_args, const ir::BlockRef else_b,
                   std::span< const ir::ValueRef > else_args )
        {
            m_ir.brif( cond, then_b, then_args, else_b, else_args );
            declare_pred( then_b );
            if ( else_b != then_b ) declare_pred( else_b );
        }

        void br_table( const ir::ValueRef index, const ir::BlockRef default_block, const std::span< const ir::BlockRef > targets )
        {
            std::map< uint32_t, ir::BlockRef > via;
            const auto                         trampoline = [ & ]( const ir::BlockRef t )
            {
                auto [ it, fresh ] = via.try_emplace( t.id );
                if ( fresh )
                {
                    it->second = add_block( );
                    declare_pred( it->second );
                }
                return it->second;
            };

            std::vector< ir::BlockRef > table;
            table.reserve( targets.size( ) );
            for ( const auto t : targets ) table.push_back( trampoline( t ) );
            const auto dflt = trampoline( default_block );

            m_ir.br_table( index, dflt, table );

            for ( const auto& [ id, tramp ] : via )
            {
                switch_to_block( tramp );
                seal_block( tramp );
                br( ir::BlockRef { id } );
            }
        }

        void seal_block( const ir::BlockRef b )
        {
            assert( !m_blocks[ b.id ].sealed && "[xiao::frontend::FunctionBuilder::seal_block] block already sealed" );
            seal_one( b );
        }

        void seal_all_blocks( )
        {
            for ( uint32_t b = 0; b < m_blocks.size( ); ++b ) seal_one( ir::BlockRef { b } );
        }

    private:
        struct SSABlock
        {
            support::EntityList< ir::BlockRef > preds { };
            support::EntityList< Variable >     undef { };
            ir::BlockRef                        single_pred { ~0u };
            bool                                sealed { };
        };

        struct Call
        {
            enum class Kind : uint8_t
            {
                use_var,
                finish_lookup
            };

            Kind         kind { };
            ir::BlockRef block { };
            ir::ValueRef sentinel { };
        };

        ir::IRBuilder&                             m_ir;
        std::vector< ir::Type >                    m_var_types;
        std::vector< std::vector< ir::ValueRef > > m_defs;
        std::vector< SSABlock >                    m_blocks;
        support::ListPool< ir::BlockRef >          m_pred_pool;
        support::ListPool< Variable >              m_var_pool;
        std::vector< Call >                        m_calls;
        std::vector< ir::ValueRef >                m_results;
        std::vector< uint32_t >                    m_visited;
        uint32_t                                   m_epoch { };

        void declare_pred( const ir::BlockRef target )
        {
            assert( !m_blocks[ target.id ].sealed && "[xiao::frontend::FunctionBuilder] branch to a sealed block" );
            m_pred_pool.push( m_blocks[ target.id ].preds, m_ir.current_block( ) );
        }

        [[nodiscard]] ir::ValueRef get( const Variable var, const ir::BlockRef b ) const
        {
            const auto& defs = m_defs[ var.id ];
            return b.id < defs.size( ) ? defs[ b.id ] : ir::ValueRef { ~0u };
        }

        void def( const Variable var, const ir::BlockRef b, const ir::ValueRef v )
        {
            auto& defs = m_defs[ var.id ];
            if ( defs.size( ) <= b.id ) defs.resize( m_blocks.size( ), ir::ValueRef { ~0u } );
            defs[ b.id ] = v;
        }

        void use_var_nonlocal( const Variable var, ir::BlockRef block )
        {
            if ( const auto v = get( var, block ); v.id != ~0u )
            {
                m_results.push_back( v );
                return;
            }

            const auto [ val, from ] = find_var( var, block );
            while ( block != from )
            {
                def( var, block, val );
                block = m_blocks[ block.id ].single_pred;
            }
        }

        std::pair< ir::ValueRef, ir::BlockRef > find_var( const Variable var, ir::BlockRef block )
        {
            ++m_epoch;
            if ( m_visited.size( ) < m_blocks.size( ) ) m_visited.resize( m_blocks.size( ), 0 );

            while ( m_blocks[ block.id ].single_pred.id != ~0u )
            {
                if ( m_visited[ block.id ] == m_epoch ) break;
                m_visited[ block.id ] = m_epoch;
                block                 = m_blocks[ block.id ].single_pred;
                if ( const auto v = get( var, block ); v.id != ~0u )
                {
                    m_results.push_back( v );
                    return { v, block };
                }
            }

            assert( block.id != 0 && "[xiao::frontend::FunctionBuilder] variable used before it is defined" );
            const auto val = m_ir.append_block_param( block, m_var_types[ var.id ] );
            def( var, block, val );

            if ( auto& data = m_blocks[ block.id ]; data.sealed ) begin_lookup( val, block );
            else
            {
                m_var_pool.push( data.undef, var );
                m_results.push_back( val );
            }
            return { val, block };
        }

        void seal_one( const ir::BlockRef b )
        {
            auto& data = m_blocks[ b.id ];
            if ( data.sealed ) return;
            data.sealed = true;

            auto undef = std::exchange( data.undef, { } );
            if ( m_pred_pool.size( data.preds ) == 1 ) data.single_pred = m_pred_pool.slice( data.preds )[ 0 ];

            const auto count = m_var_pool.size( undef );
            for ( uint32_t i = 0; i < count; ++i )
            {
                const auto var    = m_var_pool.slice( undef )[ i ];
                const auto params = m_ir.block_params( b );
                const auto val    = params[ params.size( ) - ( count - i ) ];
                begin_lookup( val, b );
                ( void ) run( var );
            }
            m_var_pool.clear( undef );
        }

        void begin_lookup( const ir::ValueRef sentinel, const ir::BlockRef dest )
        {
            m_calls.push_back( { Call::Kind::finish_lookup, dest, sentinel } );
            const auto preds = m_pred_pool.slice( m_blocks[ dest.id ].preds );
            for ( auto it = preds.rbegin( ); it != preds.rend( ); ++it ) m_calls.push_back( { Call::Kind::use_var, *it, { } } );
        }

        ir::ValueRef finish_lookup( const ir::ValueRef sentinel, const ir::BlockRef dest )
        {
            const auto preds = m_pred_pool.slice( m_blocks[ dest.id ].preds );
            const auto first = m_results.size( ) - preds.size( );

            auto same = ir::ValueRef { ~0u };
            bool many = false;
            for ( auto i = first; i < m_results.size( ); ++i )
            {
                const auto v   = m_ir.resolve_aliases( m_results[ i ] );
                m_results[ i ] = v;
                if ( v == sentinel || v == same ) continue;
                if ( same.id != ~0u ) many = true;
                same = v;
            }

            if ( !many && same.id != ~0u )
            {
                m_results.resize( first );
                m_ir.remove_block_param( dest, sentinel );
                m_ir.change_to_alias( sentinel, same );
                return same;
            }

            for ( std::size_t i = 0; i < preds.size( ); ++i ) m_ir.append_branch_arg( preds[ i ], dest, m_results[ first + i ] );
            m_results.resize( first );
            return sentinel;
        }

        ir::ValueRef run( const Variable var )
        {
            while ( !m_calls.empty( ) )
            {
                const auto [kind, block, sentinel ] = m_calls.back( );
                m_calls.pop_back( );
                if ( kind == Call::Kind::use_var ) use_var_nonlocal( var, block );
                else
                    m_results.push_back( finish_lookup( sentinel, block ) );
            }
            assert( m_results.size( ) == 1 );
            const auto v = m_results.back( );
            m_results.pop_back( );
            return v;
        }
    };
} // namespace xiao::frontend
