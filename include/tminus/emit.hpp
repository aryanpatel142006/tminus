#pragma once
#include <string>

#include "tminus/compile.hpp"

namespace tminus {
// A C++ header with one class that runs the program live for a fixed number of symbols, without
// allocation after start-up, virtual calls or a loop over instructions.
std::string emit_cpp(const Program& program, const std::string& class_name);
}  // namespace tminus
