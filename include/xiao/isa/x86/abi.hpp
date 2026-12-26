#pragma once

#include <xiao/codegen/abi.hpp>
#include <xiao/codegen/machenv.hpp>
#include <xiao/isa/x86/inst/regs.hpp>
#include <algorithm>
#include <iterator>
#include <utility>

namespace xiao::x86_64
{

    using namespace codegen;

    inline constexpr PReg k_sysv_int_args[]    = { RDI, RSI, RDX, RCX, R8, R9 };
    inline constexpr PReg k_sysv_float_args[]  = { XMM0, XMM1, XMM2, XMM3, XMM4, XMM5, XMM6, XMM7 };
    inline constexpr PReg k_sysv_int_rets[]    = { RAX, RDX };
    inline constexpr PReg k_sysv_float_rets[]  = { XMM0, XMM1 };
    inline constexpr PReg k_win64_int_args[]   = { RCX, RDX, R8, R9 };
    inline constexpr PReg k_win64_float_args[] = { XMM0, XMM1, XMM2, XMM3 };
    inline constexpr PReg k_win64_int_rets[]   = { RAX, RDX };
    inline constexpr PReg k_win64_float_rets[] = { XMM0, XMM1 };

    //! @brief Whether every value fits in a return register. Both conventions have two of each class.
    [[nodiscard]] inline bool returns_fit( const ir::RetTypes& rets ) noexcept
    {
        const auto floats = static_cast< std::size_t >( std::ranges::count_if( rets, ir::is_float ) );
        return floats <= std::size( k_sysv_float_rets ) && rets.size( ) - floats <= std::size( k_sysv_int_rets );
    }

    struct X86ABISpec final : ABISpec
    {
        [[nodiscard]] ABISig compute( const CallConv cc, const std::span< const ir::AbiParam > params, std::span< const ir::Type > rets ) const override
        {
            switch ( cc )
            {
                case CallConv::SystemV: return compute_sysv( params, rets );
                case CallConv::WindowsFastcall: return compute_fastcall( params, rets );
            }

            std::unreachable( );
        }

    private:
        static void assign_rets( ABISig& sig, const std::span< const ir::Type > rets, const std::span< const PReg > ints,
                                 const std::span< const PReg > floats )
        {
            std::size_t next_int { }, next_float { };
            for ( const auto ty : rets )
            {
                const auto reg = ir::is_float( ty ) ? floats[ next_float++ ] : ints[ next_int++ ];
                sig.rets.push_back( { reg, ty } );
            }
        }

        [[nodiscard]] static ABISig compute_sysv( const std::span< const ir::AbiParam > params, const std::span< const ir::Type > rets )
        {
            ABISig sig;
            sig.stack_align = 16;

            uint32_t next_int   = 0;
            uint32_t next_float = 0;
            int32_t  stack_off  = 0;

            for ( const auto& p : params )
            {
                const auto ty = p.ty;

                if ( p.purpose == ir::ParamPurpose::byval )
                {
                    sig.params.push_back( {
                        StackStruct { stack_off, p.size },
                         ty
                    } );

                    stack_off += static_cast< int32_t >( p.size );
                    continue;
                }

                if ( ir::is_float( ty ) )
                {
                    if ( next_float < std::size( k_sysv_float_args ) )
                    {
                        sig.params.push_back( { k_sysv_float_args[ next_float++ ], ty } );
                    }
                    else
                    {
                        sig.params.push_back( { stack_off, ty } );
                        stack_off += 8;
                    }
                }
                else
                {
                    if ( next_int < std::size( k_sysv_int_args ) ) { sig.params.push_back( { k_sysv_int_args[ next_int++ ], ty } ); }
                    else
                    {
                        sig.params.push_back( { stack_off, ty } );
                        stack_off += 8;
                    }
                }
            }

            sig.stack_arg_bytes = static_cast< uint32_t >( stack_off );

            assign_rets( sig, rets, k_sysv_int_rets, k_sysv_float_rets );

            return sig;
        }

        [[nodiscard]] static ABISig compute_fastcall( std::span< const ir::AbiParam > params, std::span< const ir::Type > rets )
        {
            ABISig sig;
            sig.stack_align = 16;

            int32_t stack_off = 32;
            for ( uint32_t i = 0; i < params.size( ); ++i )
            {
                const auto ty = params[ i ].ty;
                if ( i < 4 )
                {
                    const auto preg = ir::is_float( ty ) ? k_win64_float_args[ i ] : k_win64_int_args[ i ];
                    sig.params.push_back( { preg, ty } );
                }
                else
                {
                    sig.params.push_back( { stack_off, ty } );
                    stack_off += 8;
                }
            }

            sig.stack_arg_bytes = static_cast< uint32_t >( stack_off );

            assign_rets( sig, rets, k_win64_int_rets, k_win64_float_rets );

            return sig;
        }
    };

    [[nodiscard]] inline MachineEnv host_machine_env( ) noexcept
    {
#if defined( _WIN64 )
        return win64_env( );
#else
        return sysv_env( );
#endif
    }

    [[nodiscard]] inline const X86ABISpec& host_abi( ) noexcept
    {
        static constexpr X86ABISpec k_spec;
        return k_spec;
    }

    [[nodiscard]] inline const ABISpec& host_abi_spec( ) noexcept
    { return host_abi( ); }

} // namespace xiao::x86_64