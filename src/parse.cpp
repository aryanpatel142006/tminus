#include "parse.hpp"

#include <charconv>
#include <cmath>

namespace tminus {
namespace {

struct Token {
    enum Kind { Number, Name, Symbol, Newline, End } kind;
    std::string_view text;
    Span span;
    double number = 0;
};

struct SyntaxError {
    Diagnostic d;
};

[[noreturn]] void fail(Span span, std::string message, std::string help = "") {
    throw SyntaxError{{span, "syntax", std::move(message), std::move(help), {}, ""}};
}

bool is_letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
bool is_digit(char c) { return c >= '0' && c <= '9'; }

std::vector<Token> lex(std::string_view s) {
    std::vector<Token> out;
    int depth = 0;
    const int size = static_cast<int>(s.size());
    for (int i = 0; i < size;) {
        const char c = s[static_cast<std::size_t>(i)];
        const auto at = [&](int k) { return k < size ? s[static_cast<std::size_t>(k)] : '\0'; };
        const int begin = i;
        const auto push = [&](Token::Kind kind, int end) {
            out.push_back({kind, s.substr(static_cast<std::size_t>(begin), static_cast<std::size_t>(end - begin)),
                           {begin, end}});
            i = end;
        };
        if (c == '#') {
            while (i < size && at(i) != '\n') ++i;
        } else if (c == '\n') {
            if (depth == 0) push(Token::Newline, i + 1);
            else ++i;
        } else if (c == ' ' || c == '\t' || c == '\r') {
            ++i;
        } else if (is_letter(c)) {
            int j = i;
            while (is_letter(at(j)) || is_digit(at(j))) ++j;
            push(Token::Name, j);
        } else if (is_digit(c) || (c == '.' && is_digit(at(i + 1)))) {
            double value = 0;
            const auto r = std::from_chars(s.data() + i, s.data() + size, value);
            const int end = static_cast<int>(r.ptr - s.data());
            if (r.ec != std::errc() || !std::isfinite(value)) fail({begin, std::max(end, begin + 1)}, "this number is out of range");
            if (is_letter(at(end))) fail({begin, end + 1}, "a name cannot start with a digit");
            push(Token::Number, end);
            out.back().number = value;
        } else {
            const std::string_view two = s.substr(static_cast<std::size_t>(i), 2);
            int length = 1;
            if (two == "<=" || two == ">=" || two == "==" || two == "!=") length = 2;
            else if (std::string_view("+-*/(),=<>").find(c) == std::string_view::npos)
                fail({i, i + 1}, "this character is not part of the language");
            if (c == '(') ++depth;
            if (c == ')' && depth > 0) --depth;
            push(Token::Symbol, i + length);
        }
    }
    out.push_back({Token::End, "", {size, size}});
    return out;
}

class Parser {
public:
    Parser(std::vector<Token> tokens, std::vector<Diagnostic>& errors)
        : tokens_(std::move(tokens)), errors_(errors) {}

    std::vector<Statement> run() {
        std::vector<Statement> out;
        while (peek().kind != Token::End) {
            if (peek().kind == Token::Newline) {
                ++at_;
                continue;
            }
            try {
                statement(out);
                if (peek().kind != Token::Newline && peek().kind != Token::End)
                    fail(peek().span, "expected the end of the line here");
            } catch (const SyntaxError& e) {
                errors_.push_back(e.d);
                while (peek().kind != Token::Newline && peek().kind != Token::End) ++at_;
            }
        }
        return out;
    }

private:
    const Token& peek() const { return tokens_[at_]; }
    bool is(std::string_view text) const {
        return (peek().kind == Token::Symbol || peek().kind == Token::Name) && peek().text == text;
    }
    bool take(std::string_view text) {
        if (!is(text)) return false;
        ++at_;
        return true;
    }
    void expect(std::string_view text) {
        if (!take(text)) fail(peek().span, "expected '" + std::string(text) + "' here");
    }
    Token name(const char* what) {
        static constexpr std::string_view reserved[] = {"input", "signal", "label", "at", "delay", "adjusted",
                                                        "if", "then", "else", "and", "or", "not"};
        if (peek().kind != Token::Name) fail(peek().span, std::string("expected ") + what + " here");
        for (const auto word : reserved)
            if (peek().text == word) fail(peek().span, "'" + std::string(word) + "' is a keyword");
        return tokens_[at_++];
    }

    // Leaves at_open alone when there is no "at".
    void when(bool& at_open) {
        if (!take("at")) return;
        if (take("open")) at_open = true;
        else if (take("close")) at_open = false;
        else fail(peek().span, "expected 'open' or 'close' after 'at'");
    }

    void statement(std::vector<Statement>& out) {
        if (take("input")) {
            const std::size_t first = out.size();
            do {
                const Token t = name("a column name");
                out.push_back({Statement::Input, std::string(t.text), t.span, false, false, 0, -1, nullptr});
            } while (take(","));
            bool at_open = false;
            const bool timed = is("at");
            when(at_open);
            int delay = 0;
            if (take("delay")) {
                if (peek().kind != Token::Number || peek().number != std::floor(peek().number) ||
                    peek().number > 100000)
                    fail(peek().span, "expected a whole number of bars after 'delay'");
                delay = static_cast<int>(tokens_[at_++].number);
            }
            const bool adjusted = take("adjusted");
            for (std::size_t i = first; i < out.size(); ++i) {
                out[i].at_open = at_open;
                out[i].timed = timed;
                out[i].adjusted = adjusted ? static_cast<int>(first) : -1;
                out[i].delay = delay;
            }
            return;
        }
        Statement s{Statement::Let, "", {}, false, false, 0, -1, nullptr};
        if (take("signal")) {
            s.kind = Statement::Signal;
            when(s.at_open);
        } else if (take("label")) {
            s.kind = Statement::Label;
        }
        const Token t = name("a name");
        s.name = t.text;
        s.name_span = t.span;
        expect("=");
        skip_newlines();
        s.value = expression();
        out.push_back(std::move(s));
    }

    void skip_newlines() {
        while (peek().kind == Token::Newline) ++at_;
    }

    ExprPtr make(Expr::Kind kind, Token op, std::vector<ExprPtr> args) {
        auto e = std::make_unique<Expr>();
        e->kind = kind;
        e->text = op.text;
        e->text_span = op.span;
        e->span = op.span;
        for (const auto& a : args) {
            e->span.begin = std::min(e->span.begin, a->span.begin);
            e->span.end = std::max(e->span.end, a->span.end);
        }
        e->args = std::move(args);
        return e;
    }
    ExprPtr binary(Token op, ExprPtr l, ExprPtr r) {
        std::vector<ExprPtr> args;
        args.push_back(std::move(l));
        args.push_back(std::move(r));
        return make(Expr::Binary, op, std::move(args));
    }

    struct Depth {
        explicit Depth(Parser& p) : p_(p) {
            if (++p_.depth_ > 200) fail(p_.peek().span, "this formula is nested too deeply", "give parts of it a name");
        }
        ~Depth() { --p_.depth_; }
        Parser& p_;
    };

    ExprPtr expression() {
        const Depth depth(*this);
        if (is("if")) {
            const Token op = tokens_[at_++];
            std::vector<ExprPtr> args;
            args.push_back(expression());
            skip_newlines();
            expect("then");
            args.push_back(expression());
            skip_newlines();
            expect("else");
            args.push_back(expression());
            return make(Expr::IfElse, op, std::move(args));
        }
        return level(0);
    }

    ExprPtr level(int precedence) {
        static const std::vector<std::vector<std::string_view>> operators = {
            {"or"}, {"and"}, {"<", "<=", ">", ">=", "==", "!="}, {"+", "-"}, {"*", "/"}};
        if (precedence == 2 && is("not")) {
            const Depth depth(*this);
            const Token op = tokens_[at_++];
            std::vector<ExprPtr> args;
            args.push_back(level(2));
            return make(Expr::Unary, op, std::move(args));
        }
        if (precedence == 5) return unary();
        ExprPtr left = level(precedence + 1);
        for (int count = 0;; ++count) {
            bool found = false;
            for (const auto text : operators[static_cast<std::size_t>(precedence)]) found = found || is(text);
            if (!found) return left;
            if (precedence == 2 && count > 0)
                fail(peek().span, "comparisons cannot be chained", "write a < b and b < c");
            if (count > 250) fail(peek().span, "this formula is too long", "give parts of it a name");
            const Token op = tokens_[at_++];
            skip_newlines();
            left = binary(op, std::move(left), level(precedence + 1));
        }
    }

    ExprPtr unary() {
        const Depth depth(*this);
        if (is("-")) {
            const Token op = tokens_[at_++];
            std::vector<ExprPtr> args;
            args.push_back(unary());
            return make(Expr::Unary, op, std::move(args));
        }
        return primary();
    }

    ExprPtr primary() {
        const Token t = peek();
        if (t.kind == Token::Number) {
            ++at_;
            auto e = make(Expr::Number, t, {});
            e->number = t.number;
            return e;
        }
        if (take("(")) {
            ExprPtr e = expression();
            const Span close = peek().span;
            expect(")");
            e->span = {t.span.begin, close.end};
            return e;
        }
        if (t.kind != Token::Name) {
            if (t.kind == Token::Newline || t.kind == Token::End) fail(t.span, "the formula stops here, a value is missing");
            fail(t.span, "expected a value here");
        }
        const Token id = name("a value");
        if (!is("(")) return make(Expr::Name, id, {});
        ++at_;
        std::vector<ExprPtr> args;
        if (!is(")")) {
            do args.push_back(expression());
            while (take(","));
        }
        const Span close = peek().span;
        expect(")");
        auto e = make(Expr::Call, id, std::move(args));
        e->span.end = close.end;
        return e;
    }

    std::vector<Token> tokens_;
    std::vector<Diagnostic>& errors_;
    std::size_t at_ = 0;
    int depth_ = 0;
};

}  // namespace

std::vector<Statement> parse(std::string_view source, std::vector<Diagnostic>& errors) {
    try {
        return Parser(lex(source), errors).run();
    } catch (const SyntaxError& e) {
        errors.push_back(e.d);
        return {};
    }
}

}  // namespace tminus
