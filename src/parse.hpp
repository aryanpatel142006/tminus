#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "tminus/compile.hpp"

namespace tminus {

struct Expr {
    enum Kind { Number, Name, Call, Unary, Binary, IfElse } kind;
    Span span;
    std::string text;  // name, function or operator
    Span text_span;
    double number = 0;
    std::vector<std::unique_ptr<Expr>> args;
};
using ExprPtr = std::unique_ptr<Expr>;

struct Statement {
    enum Kind { Input, Let, Signal, Label } kind;
    std::string name;
    Span name_span;
    bool at_open = false;
    bool timed = false;  // an input that says "at open" or "at close" itself
    int delay = 0;
    int adjusted = -1;  // number of the input line, if its columns share an adjustment factor
    ExprPtr value;
};

std::vector<Statement> parse(std::string_view source, std::vector<Diagnostic>& errors);

}  // namespace tminus
