#pragma once

#include <xiao/opt/editor.hpp>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace xiao::opt
{
    namespace detail
    {
        struct KnownMem
        {
            ir::ValueRef addr { };
            int64_t      offset { };
            int64_t      size { };
            ir::ValueRef value { };
        };

        inline constexpr std::size_t MAX_KNOWN_MEM = 32;
    } // namespace detail

    inline void eliminate_redundant_loads( FuncEditor& editor )
    {
        const auto& fn = editor.func( );

        std::vector< detail::KnownMem > known_mems;
        const auto                      remember = [ & ]( const detail::KnownMem& e )
        {
            if ( known_mems.size( ) == detail::MAX_KNOWN_MEM ) known_mems.erase( known_mems.begin( ) );
            known_mems.push_back( e );
        };

        const auto type = [ & ]( const ir::ValueRef value )
        {
            return fn.values[ value.id ].type;
        };

        const auto size = [ & ]( const ir::ValueRef value )
        {
            return int64_t { ir::bit_width( type( value ) ) } / 8;
        };

        for ( const auto& block : fn.blocks )
        {
            known_mems.clear( );

            for ( uint32_t i { block.insts_offset }; i < block.insts_offset + block.insts_count; ++i )
            {
                if ( editor.is_removed( i ) ) continue;

                const auto& inst = fn.insts[ i ];
                switch ( inst.op )
                {
                    case ir::IROp::load:
                    {
                        const auto addr   = editor.operand( inst, 0 );
                        const auto offset = int64_t { ir::mem_offset( inst ) };
                        const auto found  = std::ranges::find_if( known_mems,
                                                                  [ & ]( const detail::KnownMem& m )
                                                                  {
                                                                     return m.addr == addr && m.offset == offset
                                                                         && type( m.value ) == type( inst.result );
                                                                 } );

                        if ( found == known_mems.end( ) )
                        {
                            remember( { addr, offset, size( inst.result ), inst.result } );
                            break;
                        }

                        editor.replace_uses( inst.result, found->value );
                        editor.remove( i );
                        break;
                    }

                    case ir::IROp::store:
                    {
                        const auto value  = editor.operand( inst, 0 );
                        const auto addr   = editor.operand( inst, 1 );
                        const auto offset = int64_t { ir::mem_offset( inst ) };
                        const auto bytes  = size( value );

                        std::erase_if( known_mems,
                                       [ & ]( const detail::KnownMem& m )
                                       {
                                           return m.addr != addr || ( m.offset < offset + bytes && offset < m.offset + m.size );
                                       } );

                        remember( { addr, offset, bytes, value } );
                        break;
                    }

                    case ir::IROp::call:
                    case ir::IROp::call_indirect: known_mems.clear( ); break;
                    default: break;
                }
            }
        }
    }
} // namespace xiao::opt