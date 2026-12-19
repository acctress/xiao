#pragma once

#include "sexp.hpp"

#include <vector>

namespace isagen
{
    [[nodiscard]] std::vector< SExp > expand( std::vector< SExp > forms );
} // namespace isagen
