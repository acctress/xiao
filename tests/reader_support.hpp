#pragma once

#include "support.hpp"

#include <xiao-reader/reader.hpp>

#include <format>
#include <regex>
#include <string>
#include <unordered_map>

namespace xt
{
    [[nodiscard]] inline std::string normalise( const std::string& text )
    {
        std::unordered_map< std::string, std::string > names;
        std::string                                    out;
        const std::regex                               value { R"(%v\d+)" };
        auto                                           last = text.cbegin( );
        for ( std::sregex_iterator it { text.begin( ), text.end( ), value }, end; it != end; ++it )
        {
            out.append( last, ( *it )[ 0 ].first );
            out  += names.try_emplace( it->str( ), std::format( "%n{}", names.size( ) ) ).first->second;
            last  = ( *it )[ 0 ].second;
        }
        out.append( last, text.cend( ) );
        return out;
    }

    inline void check_round_trip( const std::string& text )
    {
        auto parsed = reader::parse_module( text );
        INFO( text );
        REQUIRE( parsed.has_value( ) );
        CHECK( normalise( parsed->print( ) ) == normalise( text ) );
    }
}
