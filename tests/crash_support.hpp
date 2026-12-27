#pragma once

#include <csetjmp>
#include <cstdint>
#include <utility>

#include <xiao-jit/memory.hpp>

#if !defined( _WIN32 )
#include <csignal>
#include <ucontext.h>
#endif

namespace xt
{
    inline std::jmp_buf   crash_resume { };
    inline std::uintptr_t crash_pc { };

    [[noreturn]] inline void leave_crash( )
    { std::longjmp( crash_resume, 1 ); }

    template < typename Reg >
    void redirect_crash( Reg& pc, Reg& sp ) noexcept
    {
        crash_pc = static_cast< std::uintptr_t >( pc );
        sp       = static_cast< Reg >( ( static_cast< std::uintptr_t >( sp ) & ~std::uintptr_t { 15 } ) - 8 );
        pc       = static_cast< Reg >( reinterpret_cast< std::uintptr_t >( &leave_crash ) );
    }

#if defined( _WIN32 )
    inline LONG CALLBACK on_crash( EXCEPTION_POINTERS* info )
    {
        switch ( info->ExceptionRecord->ExceptionCode )
        {
            case EXCEPTION_ILLEGAL_INSTRUCTION:
            case EXCEPTION_INT_DIVIDE_BY_ZERO:
            case EXCEPTION_ACCESS_VIOLATION:
                redirect_crash( info->ContextRecord->Rip, info->ContextRecord->Rsp );
                return EXCEPTION_CONTINUE_EXECUTION;
            default: return EXCEPTION_CONTINUE_SEARCH;
        }
    }

    class CrashHandler
    {
    public:
        CrashHandler( ) : m_handler { AddVectoredExceptionHandler( 1, on_crash ) } { }

        ~CrashHandler( )
        { RemoveVectoredExceptionHandler( m_handler ); }

    private:
        void* m_handler;
    };
#else
    inline void on_crash( int, siginfo_t*, void* context )
    {
        auto& regs = static_cast< ucontext_t* >( context )->uc_mcontext.gregs;
        redirect_crash( regs[ REG_RIP ], regs[ REG_RSP ] );
    }

    class CrashHandler
    {
    public:
        CrashHandler( )
        {
            struct sigaction action { };
            action.sa_sigaction = on_crash;
            action.sa_flags     = SA_SIGINFO;
            for ( int i { 0 }; i < 3; ++i ) sigaction( signals[ i ], &action, &m_old[ i ] );
        }

        ~CrashHandler( )
        {
            for ( int i { 0 }; i < 3; ++i ) sigaction( signals[ i ], &m_old[ i ], nullptr );
        }

    private:
        static constexpr int signals[] { SIGILL, SIGFPE, SIGSEGV };
        struct sigaction     m_old[ 3 ] { };
    };
#endif

    template < typename Call >
    [[gnu::noinline]] const void* crash_address( Call&& call )
    {
        const CrashHandler handler;
        crash_pc = 0;
        if ( setjmp( crash_resume ) == 0 )
        {
#if defined( _WIN32 )
            reinterpret_cast< _JUMP_BUFFER* >( &crash_resume )->Frame = 0;
#endif
            std::forward< Call >( call )( );
        }
        return reinterpret_cast< const void* >( crash_pc );
    }
} // namespace xt
