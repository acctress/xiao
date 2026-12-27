#include <xiao-jit/module.hpp>
#include <xiao-reader/reader.hpp>
#include <xiao/isa/host.hpp>

#include <cstddef>
#include <cstdint>
#include <format>
#include <print>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace xiao;

constexpr auto source = R"(
define @order_total(%first: i64, %count: i64) -> i64 {
block0:
    jump loop(0, 0)
loop(%i: i64, %sum: i64):
    %item = iadd %first, %i
    %cost = call @cost_with_tax(%item)
    %total = iadd %sum, %cost
    %next = iadd %i, 1
    %more = icmp slt %next, %count
    brif %more, loop(%next, %total), done
done:
    return %total
}

define internal @cost_with_tax(%item: i64) -> i64 {
    fn0 = @price_of(i64) -> i64
block0:
    %price = call @price_of(%item)
    %tax = idiv %price, 5
    %cost = iadd %price, %tax
    return %cost
}
)";

struct Basket
{
    ~Basket( )
    { std::println( "  basket cleaned up" ); }
};

const jit::JITModule*      module_of_caller { };
std::vector< std::string > jit_frames;

void record_jit_frames( )
{
    CONTEXT context;
    RtlCaptureContext( &context );

    while ( context.Rip != 0 )
    {
        const auto where = module_of_caller->lookup_address( reinterpret_cast< const std::byte* >( context.Rip ) - 1 );
        if ( where )
            jit_frames.push_back( std::format( "{}, line {}", module_of_caller->declarations( ).get( where->func ).name, *where->srcloc ) );
        else if ( !jit_frames.empty( ) )
            break;

        DWORD64     base { }, frame { };
        void*       handler_data { };
        auto* const entry = RtlLookupFunctionEntry( context.Rip, &base, nullptr );
        if ( !entry ) break;
        RtlVirtualUnwind( UNW_FLAG_NHANDLER, base, context.Rip, entry, &context, &handler_data, &frame, nullptr );
    }
}

int64_t price_of( const int64_t item )
{
    constexpr int64_t prices[] = { 100, 250, 40 };
    if ( item < 0 || item >= std::ssize( prices ) )
    {
        std::println( "  price_of({}) throws, called from", item );
        record_jit_frames( );
        for ( const auto& frame : jit_frames ) std::println( "    {}", frame );
        throw std::out_of_range { std::format( "no item {}", item ) };
    }
    return prices[ item ];
}

int main( )
{
    auto parsed = reader::parse_module( source );
    if ( !parsed )
    {
        std::println( stderr, "parse error: {}", parsed.error( ).to_string( ) );
        return 1;
    }

    jit::JITBuilder builder { isa::lookup_host( ) };
    builder.symbol( "price_of", reinterpret_cast< const void* >( &price_of ) );
    jit::JITModule jit { std::move( builder ) };
    if ( !reader::define_all( jit, *parsed ) || !jit.finalise_definitions( ) ) return 1;

    module_of_caller = &jit;

    const auto  id          = std::get< module::FuncId >( *parsed->decls.get_name( "order_total" ) );
    auto* const order_total = jit.get_finalised_function< int64_t( int64_t, int64_t ) >( id );

    std::println( "order_total(0, 3) = {}", order_total( 0, 3 ) );

    bool caught { false };
    try
    {
        std::println( "order_total(1, 3):" );
        const Basket basket;
        order_total( 1, 3 );
    }
    catch ( const std::out_of_range& e )
    {
        std::println( "  caught in main: {}", e.what( ) );
        caught = true;
    }

    std::println( "order_total(0, 3) = {}", order_total( 0, 3 ) );
    const std::vector< std::string > expected { "cost_with_tax, line 19", "order_total, line 7" };
    return caught && jit_frames == expected && order_total( 0, 3 ) == 468 ? 0 : 1;
}
