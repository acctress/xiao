#pragma once

#include "ast.hpp"
#include "sexp.hpp"

#include <vector>

namespace isagen
{
    [[nodiscard]] Isa build( const List& forms );
} // namespace isagen
