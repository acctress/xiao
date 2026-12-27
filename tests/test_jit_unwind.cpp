#include "support.hpp"

#include <xiao/isa/x86/isa.hpp>

#include <cstdint>
#include <stdexcept>
#include <vector>

using namespace xt;
using Bytes = std::vector< uint8_t >;

namespace
{
    int64_t half( const int64_t x )
    {
        if ( x % 2 != 0 ) throw std::runtime_error { "odd" };
        return x / 2;
    }

    [[nodiscard]] module::FuncId define_busy( Jit& j, const module::FuncId callee )
    {
        return j.define( "busy", Type::f64, { Type::i64, Type::f64 },
                         [ & ]( ir::IRBuilder& b, const Args& a )
                         {
                             std::vector< ValueRef > ints, floats;
                             for ( int64_t i { 1 }; i < 9; ++i )
                             {
                                 ints.push_back( b.iadd( a[ 0 ], b.iconst( Type::i64, i ) ) );
                                 floats.push_back( b.fadd( a[ 1 ], b.f64const( static_cast< double >( i ) ) ) );
                             }
                             auto n = b.call( j.mod.declare_func_in_func( callee, b ), Args { a[ 0 ] } );
                             auto f = a[ 1 ];
                             for ( const auto v : ints ) n = b.iadd( n, v );
                             for ( const auto v : floats ) f = b.fadd( f, v );
                             b.ret( b.fadd( b.fcvt_from_sint( Type::f64, n ), f ) );
                         } );
    }

    [[nodiscard]] Jit jit_with_half( )
    {
        jit::JITBuilder builder { isa::lookup_host( ) };
        builder.symbol( "half", reinterpret_cast< const void* >( &half ) );
        return Jit { std::move( builder ) };
    }

    [[nodiscard]] Bytes unwind_of( const x86_64::FrameLayout& frame )
    {
        codegen::MachBuffer< x86_64::LabelUse > buf;
        return x86_64::emit_prologue( buf, frame );
    }
} // namespace

TEST_CASE( "unwind info lists the prologue steps last to first", "[x86][unwind]" )
{
    using namespace x86_64;
    CHECK( unwind_of( { } ).empty( ) );
    CHECK( unwind_of( { .saved = { RBX, R12 }, .stack_adjust = 40 } )
           == Bytes { 1, 7, 3, 0, 7, 0x42, 3, 0xC0, 1, 0x30, 0, 0 } );
    CHECK( unwind_of( { .saved_xmm = { XMM6, XMM7 }, .xmm_save_base = 32, .stack_adjust = 72 } )
           == Bytes { 1, 16, 5, 0, 16, 0x78, 3, 0, 10, 0x68, 2, 0, 4, 0x82, 0, 0 } );
}

TEST_CASE( "unwind info picks the smallest encoding that fits", "[x86][unwind]" )
{
    const auto alloc = []( const uint32_t size )
    {
        x86_64::UnwindInfoBuilder b;
        b.alloc( 7, size );
        return std::move( b ).finish( );
    };
    CHECK( alloc( 8 ) == Bytes { 1, 7, 1, 0, 7, 0x02, 0, 0 } );
    CHECK( alloc( 128 ) == Bytes { 1, 7, 1, 0, 7, 0xF2, 0, 0 } );
    CHECK( alloc( 136 ) == Bytes { 1, 7, 2, 0, 7, 0x01, 17, 0 } );
    CHECK( alloc( 512 * 1024 - 8 ) == Bytes { 1, 7, 2, 0, 7, 0x01, 0xFF, 0xFF } );
    CHECK( alloc( 512 * 1024 ) == Bytes { 1, 7, 3, 0, 7, 0x11, 0, 0, 8, 0, 0, 0 } );

    const auto save = []( const uint32_t offset )
    {
        x86_64::UnwindInfoBuilder b;
        b.save_xmm( 9, x86_64::XMM15, offset );
        return std::move( b ).finish( );
    };
    CHECK( save( 0xFFFF0 ) == Bytes { 1, 9, 2, 0, 9, 0xF8, 0xFF, 0xFF } );
    CHECK( save( 0x100000 ) == Bytes { 1, 9, 3, 0, 9, 0xF9, 0, 0, 0x10, 0, 0, 0 } );
}

#if defined( _WIN32 )
TEST_CASE( "a C++ exception passes through jit code", "[jit][unwind]" )
{
    auto       j    = jit_with_half( );
    const auto busy = define_busy( j, j.import( "half", Type::i64, { Type::i64 } ) );
    const auto two  = j.define( "two", Type::f64, { Type::i64, Type::f64 }, [ & ]( ir::IRBuilder& b, const Args& a )
                                { b.ret( b.call( j.mod.declare_func_in_func( busy, b ), a ) ); } );
    j.finalise( );
    const auto f = j.get< double( int64_t, double ) >( two );
    CHECK( f( 4, 0.5 ) == 2 + 8 * 4 + 36 + 9 * 0.5 + 36 );
    CHECK_THROWS_AS( f( 3, 0.5 ), std::runtime_error );
    CHECK( f( 4, 0.5 ) == 2 + 8 * 4 + 36 + 9 * 0.5 + 36 );
}

namespace
{
    struct Stepper
    {
        DWORD64 start { }, end { };
        CONTEXT caller { };
        bool    on { }, inside { };
        int     steps { }, wrong { };
    } stepper;

    [[nodiscard]] CONTEXT unwind_once( CONTEXT context )
    {
        DWORD64     base { }, frame { };
        void*       data { };
        auto* const entry = RtlLookupFunctionEntry( context.Rip, &base, nullptr );
        if ( entry ) RtlVirtualUnwind( UNW_FLAG_NHANDLER, base, context.Rip, entry, &context, &data, &frame, nullptr );
        else
        {
            context.Rip  = *reinterpret_cast< const DWORD64* >( context.Rsp );
            context.Rsp += 8;
        }
        return context;
    }

    [[nodiscard]] bool same_frame( const CONTEXT& a, const CONTEXT& b )
    {
        return a.Rip == b.Rip && a.Rsp == b.Rsp && a.Rbx == b.Rbx && a.Rbp == b.Rbp && a.Rsi == b.Rsi && a.Rdi == b.Rdi && a.R12 == b.R12
            && a.R13 == b.R13 && a.R14 == b.R14 && a.R15 == b.R15 && std::memcmp( &a.Xmm6, &b.Xmm6, 10 * sizeof( M128A ) ) == 0;
    }

    LONG CALLBACK on_step( EXCEPTION_POINTERS* info )
    {
        if ( info->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP ) return EXCEPTION_CONTINUE_SEARCH;

        auto& now = *info->ContextRecord;
        if ( now.Rip == stepper.start )
        {
            stepper.caller      = now;
            stepper.caller.Rip  = *reinterpret_cast< const DWORD64* >( now.Rsp );
            stepper.caller.Rsp += 8;
            stepper.inside      = true;
        }
        if ( stepper.inside && now.Rip >= stepper.start && now.Rip < stepper.end )
        {
            ++stepper.steps;
            if ( !same_frame( unwind_once( now ), stepper.caller ) ) ++stepper.wrong;
        }
        if ( stepper.on ) now.EFlags |= 0x100;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
} // namespace

TEST_CASE( "windows can unwind from every instruction of a jit function", "[jit][unwind]" )
{
    auto       j    = jit_with_half( );
    const auto busy = define_busy( j, j.import( "half", Type::i64, { Type::i64 } ) );
    const auto size = j.last_code.code.size( );
    j.finalise( );
    const auto f = j.get< double( int64_t, double ) >( busy );

    stepper       = { };
    stepper.start = reinterpret_cast< DWORD64 >( f );
    stepper.end   = stepper.start + size;
    stepper.on    = true;

    auto* const handler = AddVectoredExceptionHandler( 1, on_step );
    asm volatile( "pushfq; orq $0x100, (%%rsp); popfq" ::: "cc", "memory" );
    const auto result = f( 4, 0.5 );
    stepper.on        = false;
    asm volatile( "nop" ::: "memory" );
    RemoveVectoredExceptionHandler( handler );

    CHECK( result == 2 + 8 * 4 + 36 + 9 * 0.5 + 36 );
    CHECK( stepper.steps > 60 );
    CHECK( stepper.wrong == 0 );
}
#endif
