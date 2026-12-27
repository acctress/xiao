#pragma once

#include <xiao/codegen/reg.hpp>
#include <initializer_list>
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <vector>

namespace xiao::x86_64
{
    //! @brief Builds the Windows x64 `UNWIND_INFO` of one prologue
    //! @details Each offset is where the instruction that did the step ends, counted from the start of the function
    class UnwindInfoBuilder
    {
    public:
        void push( const uint32_t offset, const codegen::PReg reg )
        { add( offset, push_nonvolatile, reg.hw( ), { } ); }

        void alloc( const uint32_t offset, const uint32_t size )
        {
            assert( size >= 8 && size % 8 == 0 && "[xiao::x86_64::UnwindInfoBuilder::alloc] size must be a multiple of 8" );
            if ( size <= 128 ) return add( offset, alloc_small, ( size - 8 ) / 8, { } );
            if ( size / 8 <= 0xFFFF ) return add( offset, alloc_large, 0, { size / 8 } );
            add( offset, alloc_large, 1, { size & 0xFFFF, size >> 16 } );
        }

        void save_xmm( const uint32_t offset, const codegen::PReg reg, const uint32_t rsp_offset )
        {
            assert( rsp_offset % 16 == 0 && "[xiao::x86_64::UnwindInfoBuilder::save_xmm] slot must be 16 aligned" );
            if ( rsp_offset / 16 <= 0xFFFF ) return add( offset, save_xmm128, reg.hw( ), { rsp_offset / 16 } );
            add( offset, save_xmm128_far, reg.hw( ), { rsp_offset & 0xFFFF, rsp_offset >> 16 } );
        }

        //! @returns The encoded info or nothing for a leaf function
        [[nodiscard]] std::vector< uint8_t > finish( ) &&
        {
            if ( m_slots.empty( ) ) return { };

            std::vector< uint8_t > out { version, static_cast< uint8_t >( m_prologue_size ), static_cast< uint8_t >( m_slots.size( ) ), 0 };
            if ( m_slots.size( ) % 2 != 0 ) m_slots.push_back( 0 );
            for ( const auto slot : m_slots )
            {
                out.push_back( static_cast< uint8_t >( slot ) );
                out.push_back( static_cast< uint8_t >( slot >> 8 ) );
            }
            return out;
        }

    private:
        enum Op : uint8_t
        {
            push_nonvolatile = 0,
            alloc_large      = 1,
            alloc_small      = 2,
            save_xmm128      = 8,
            save_xmm128_far  = 9,
        };

        static constexpr uint8_t version = 1;

        std::vector< uint16_t > m_slots { };
        uint32_t                m_prologue_size { };

        void add( const uint32_t offset, const Op op, const uint32_t info, const std::initializer_list< uint32_t > extra )
        {
            assert( offset <= 0xFF && "[xiao::x86_64::UnwindInfoBuilder::add] a prologue is set at most 255 bytes" );
            m_prologue_size = offset;
            std::vector slots { static_cast< uint16_t >( offset | op << 8 | info << 12 ) };
            for ( const auto e : extra ) slots.push_back( static_cast< uint16_t >( e ) );
            m_slots.insert( m_slots.begin( ), slots.begin( ), slots.end( ) );
        }
    };
} // namespace xiao::x86_64