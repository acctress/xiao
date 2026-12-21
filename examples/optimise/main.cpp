#include <xiao-jit/module.hpp>
#include <xiao-reader/reader.hpp>
#include <xiao/isa/host.hpp>

#include <cstdint>
#include <print>

using namespace xiao;

constexpr auto source = R"(
define @price(%qty: i64) -> i64 {
block0:
    %twenty = iconst.i64 20
    %unit = iadd %twenty, 5
    %fee = imul %unit, 0
    %debug = icmp eq %unit, 0
    %base = imul %qty, %unit
    %total = iadd %base, %fee
    %scaled = imul %total, 1
    brif %debug, block1, block2(%scaled)

block1:
    trap user0

block2(%r: i64):
    return %r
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

    std::println( "before:\n{}", parsed->print( ) );

    jit::JITModule jit { jit::JITBuilder { isa::lookup_host( codegen::Flags { .opt_level = codegen::OptLevel::speed } ) } };
    if ( !reader::define_all( jit, *parsed ) || !jit.finalise_definitions( ) ) return 1;

    std::println( "after:\n{}", parsed->print( ) );

    const auto id = std::get< module::FuncId >( *parsed->decls.get_name( "price" ) );
    auto* const f = jit.get_finalised_function< int64_t( int64_t ) >( id );

    std::println( "price(4) = {}", f( 4 ) );
    return f( 4 ) == 100 ? 0 : 1;
}
