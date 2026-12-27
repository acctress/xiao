#pragma once

#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace xiao::object
{
    class ByteWriter
    {
    public:
        void u8( const uint8_t v )
        { m_out.push_back( v ); }

        void u16( const uint16_t v )
        { put( v ); }

        void u32( const uint32_t v )
        { put( v ); }

        void u64( const uint64_t v )
        { put( v ); }

        void bytes( const std::span< const uint8_t > b )
        { m_out.insert( m_out.end( ), b.begin( ), b.end( ) ); }

        void zeros( const std::size_t n )
        { m_out.resize( m_out.size( ) + n, 0 ); }

        void pad_to( const std::size_t offset )
        {
            assert( m_out.size( ) <= offset && "[xiao::object::ByteWriter::pad_to] layout and output disagree" );
            m_out.resize( offset, 0 );
        }

        void name8( const std::string_view v )
        {
            assert( v.size( ) <= 8 );
            bytes( { reinterpret_cast< const uint8_t* >( v.data( ) ), v.size( ) } );
            zeros( 8 - v.size( ) );
        }

        [[nodiscard]] std::size_t size( ) const noexcept
        { return m_out.size( ); }

        [[nodiscard]] std::vector< uint8_t > take( ) &&
        { return std::move( m_out ); }

    private:
        std::vector< uint8_t > m_out { };

        template < typename T >
        void put( const T v )
        {
            static_assert( std::endian::native == std::endian::little );

            uint8_t raw[ sizeof( T ) ];
            std::memcpy( raw, &v, sizeof( T ) );
            bytes( raw );
        }
    };
} // namespace xiao::object