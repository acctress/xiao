#pragma once

#include "ast.hpp"

#include <string>
#include <vector>

namespace isagen
{
    [[nodiscard]] std::string gen_header( const Isa& isa );
} // namespace isagen
