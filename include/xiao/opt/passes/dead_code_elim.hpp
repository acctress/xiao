#pragma once

#include <xiao/opt/editor.hpp>
#include <cstdint>
#include <vector>

namespace xiao::opt
{
    inline void eliminate_dead_code( FuncEditor& editor )
    {
        const auto& fn = editor.func( );

        std::vector< uint32_t > uses( fn.values.size( ), 0 );
        for ( uint32_t i { }; i < fn.insts.size( ); ++i )
        {
            if ( editor.is_removed( i ) ) continue;
            for ( uint16_t k { }; k < fn.insts[ i ].ops_count; ++k ) ++uses[ editor.operand( fn.insts[ i ], k ).id ];
        }

        std::vector< uint32_t > work;
        for ( uint32_t i { }; i < fn.insts.size( ); ++i )
            if ( is_pure( fn.insts[ i ].op ) && uses[ fn.insts[ i ].result.id ] == 0 ) work.push_back( i );

        while ( !work.empty( ) )
        {
            const auto i = work.back( );
            work.pop_back( );

            if ( editor.is_removed( i ) ) continue;

            editor.remove( i );
            for ( uint16_t k { }; k < fn.insts[ i ].ops_count; ++k )
            {
                const auto [ id ] = editor.operand( fn.insts[ i ], k );
                if ( --uses[  id ] != 0 ) continue;

                if ( const auto def = fn.values[  id ].inst.id; def != ~0u && is_pure( fn.insts[ def ].op ) ) work.push_back( def );
            }
        }
    }
} // namespace xiao::opt