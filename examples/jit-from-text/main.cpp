#include <xiao-jit/module.hpp>
#include <xiao-reader/reader.hpp>
#include <xiao/ir/verifier.hpp>
#include <xiao/isa/host.hpp>

#include <cstdint>
#include <print>

using namespace xiao;

constexpr auto source = R"(
@primes = internal constant { i64 2, i64 3, i64 5, i64 7 }

define @nth_prime_squared(%i: i64) -> i64 {
    %base = symbol_value colocated @primes
    %off = imul %i, 8
    %addr = iadd %base, %off
    %p = load.i64 %addr
    %r = call @square(%p)
    return %r
}

define internal @square(%x: i64) -> i64 {
block0:
    %y = imul %x, %x
    return %y
}
)";

int main( )
{
    auto parsed = reader::parse_module( source );
    if ( !parsed )
    {
        std::println( stderr, "parse error: {}", parsed.error( ).to_string( ) );
        return 1;
    }

    for ( const auto& ref : parsed->functions | std::views::values )
    {
        ir::IRVerifier v;
        v.visit_function( *parsed->ir.get( ref ) );
        for ( const auto& e : v.errs ) std::println( stderr, "verifier: {}", e.to_string( ) );
        if ( !v.ok( ) ) return 1;
    }

    jit::JITModule jit { jit::JITBuilder { isa::lookup_host( ) } };
    if ( !reader::define_all( jit, *parsed ) || !jit.finalise_definitions( ) ) return 1;

    const auto id = std::get< module::FuncId >( *parsed->decls.get_name( "nth_prime_squared" ) );
    auto* const f = jit.get_finalised_function< int64_t( int64_t ) >( id );

    for ( int64_t i { 0 }; i < 4; ++i ) std::println( "nth_prime_squared({}) = {}", i, f( i ) );
    return f( 3 ) == 49 ? 0 : 1;
}
