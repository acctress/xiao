#pragma once

#include <xiao/codegen/flags.hpp>
#include <xiao/ir/verifier.hpp>
#include <xiao/opt/editor.hpp>

#include <xiao/opt/passes/constant_folding.hpp>
#include <xiao/opt/passes/dead_code_elim.hpp>
#include <xiao/opt/passes/global_value_numbering.hpp>
#include <xiao/opt/passes/loop_invariant_motion.hpp>
#include <xiao/opt/passes/redundant_load_elim.hpp>
#include <xiao/opt/passes/strength_reduction.hpp>

#include <expected>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace xiao::opt
{
    struct Pass
    {
        std::string_view name { };
        void ( *run )( FuncEditor& ) { };
    };

    [[nodiscard]] inline std::expected< void, std::vector< std::string > > verify_after( ir::IRFunction& fn, const std::string_view pass )
    {
        ir::IRVerifier verifier;
        verifier.visit_function( fn );

        if ( verifier.ok( ) ) return { };

        std::vector< std::string > messages;
        for ( const auto& e : verifier.errs ) messages.push_back( std::format( "after {}: {}", pass, e.to_string( ) ) );
        return std::unexpected( std::move( messages ) );
    }

    [[nodiscard]] inline std::expected< void, std::vector< std::string > >
        run_passes( ir::IRFunction& fn, const std::span< const Pass > passes, const bool verify )
    {
        FuncEditor editor { fn };
        editor.commit( );

        if ( verify )
            if ( auto r = verify_after( fn, "unreachable code removal" ); !r ) return r;

        for ( const auto& [ name, run ] : passes )
        {
            run( editor );
            if ( editor.changed( ) ) editor.commit( );
            if ( verify )
                if ( auto r = verify_after( fn, name ); !r ) return r;
        }

        return { };
    }

    [[nodiscard]] inline std::expected< void, std::vector< std::string > > optimise( ir::IRFunction& fn, const codegen::Flags& flags )
    {
        switch ( flags.opt_level )
        {
            case codegen::OptLevel::O0: return { };
            case codegen::OptLevel::O1:
            {
                static constexpr Pass passes[] {
                    {          "constant folding",            fold_constants},
                    {        "strength reduction",           reduce_strength},
                    {    "global value numbering",             number_values},
                    {"redundant load elimination", eliminate_redundant_loads},
                    {     "loop invariant motion",          hoist_invariants},
                    {     "dead code elimination",       eliminate_dead_code},
                };
                return run_passes( fn, passes, flags.enable_verifier );
            }
        }
        std::unreachable( );
    }

} // namespace xiao::opt