#pragma once

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstdint>
#include <span>
#include <vector>

namespace xiao::support
{
    template < typename T >
    struct EntityList
    {
        uint32_t idx { };

        [[nodiscard]] bool empty( ) const noexcept
        { return idx == 0; }
    };

    template < typename T >
    class ListPool
    {
    public:
        [[nodiscard]] uint32_t size( const EntityList< T > list ) const noexcept
        { return list.idx == 0 ? 0 : m_data[ list.idx - 1 ].id; }

        [[nodiscard]] std::span< const T > slice( const EntityList< T > list ) const noexcept
        { return { m_data.data( ) + list.idx, size( list ) }; }

        [[nodiscard]] std::span< T > slice( const EntityList< T > list ) noexcept
        { return { m_data.data( ) + list.idx, size( list ) }; }

        uint32_t push( EntityList< T >& list, const T value )
        {
            const auto len = size( list );
            uint32_t   block;
            if ( len == 0 ) block = alloc( 0 );
            else if ( is_class_start( len + 1 ) )
                block = realloc( list.idx - 1, class_for( len ), class_for( len ) + 1, len + 1 );
            else
                block = list.idx - 1;

            list.idx                  = block + 1;
            m_data[ block + 1 + len ] = value;
            m_data[ block ]           = T { len + 1 };
            return len;
        }

        void remove( EntityList< T >& list, const uint32_t i )
        {
            const auto len = size( list );
            assert( i < len && "[xiao::support::ListPool::remove] index out of range" );
            const auto s = slice( list );
            std::copy( s.begin( ) + i + 1, s.end( ), s.begin( ) + i );

            if ( len == 1 )
            {
                release( list.idx - 1, 0 );
                list.idx = 0;
                return;
            }

            auto block = list.idx - 1;
            if ( is_class_start( len ) )
            {
                block    = realloc( block, class_for( len ), class_for( len ) - 1, len );
                list.idx = block + 1;
            }

            m_data[ block ] = T { len - 1 };
        }

        void clear( EntityList< T >& list )
        {
            if ( list.idx != 0 ) release( list.idx - 1, class_for( size( list ) ) );
            list.idx = 0;
        }

        void reset( ) noexcept
        {
            m_data.clear( );
            m_free.clear( );
        }

    private:
        std::vector< T >        m_data;
        std::vector< uint32_t > m_free;

        [[nodiscard]] static constexpr uint32_t class_size( const uint8_t c ) noexcept
        { return 4u << c; }

        [[nodiscard]] static constexpr uint8_t class_for( const uint32_t len ) noexcept
        { return static_cast< uint8_t >( 30 - std::countl_zero( len | 3u ) ); }

        [[nodiscard]] static constexpr bool is_class_start( const uint32_t len ) noexcept
        { return len > 3 && std::has_single_bit( len ); }

        uint32_t alloc( const uint8_t c )
        {
            if ( c < m_free.size( ) && m_free[ c ] != 0 )
            {
                const auto head = m_free[ c ];
                m_free[ c ]     = m_data[ head ].id;
                return head - 1;
            }

            const auto block = static_cast< uint32_t >( m_data.size( ) );
            m_data.resize( block + class_size( c ), T { ~0u } );
            return block;
        }

        void release( const uint32_t block, const uint8_t c )
        {
            if ( m_free.size( ) <= c ) m_free.resize( c + 1, 0 );
            m_data[ block ]     = T { 0 };
            m_data[ block + 1 ] = T { m_free[ c ] };
            m_free[ c ]         = block + 1;
        }

        uint32_t realloc( const uint32_t block, const uint8_t from, const uint8_t to, const uint32_t count )
        {
            const auto fresh = alloc( to );
            std::copy_n( m_data.begin( ) + block, count, m_data.begin( ) + fresh );
            release( block, from );
            return fresh;
        }
    };
} // namespace xiao::support