// What is accepted, what is rejected, why, and where the error points.
#include <string>

#include "check.hpp"
#include "tminus/compile.hpp"

using namespace tminus;

static void accepts(const std::string& source) {
    const Compiled c = compile(source);
    if (c.ok()) return;
    ++failures;
    std::printf("should be accepted:\n%s\n%s", source.c_str(), render(source, c.errors[0]).c_str());
}

// The first error must have this code and point at this text.
static void rejects(const std::string& source, const std::string& code, const std::string& at) {
    const Compiled c = compile(source);
    if (c.ok()) {
        ++failures;
        std::printf("should be rejected (%s):\n%s\n", code.c_str(), source.c_str());
        return;
    }
    const Diagnostic& e = c.errors[0];
    const std::string got = source.substr(static_cast<std::size_t>(e.span.begin), static_cast<std::size_t>(e.span.end - e.span.begin));
    if (e.code == code && got == at) return;
    ++failures;
    std::printf("wanted %s at '%s', got:\n%s", code.c_str(), at.c_str(), render(source, e).c_str());
}

// Applying the suggested fix of the first error must give this program, and it must compile.
static void fixes(std::string source, const std::string& expected) {
    const Compiled c = compile(source);
    if (!c.ok()) {
        const Diagnostic& e = c.errors[0];
        source.replace(static_cast<std::size_t>(e.span.begin), static_cast<std::size_t>(e.span.end - e.span.begin), e.fix);
    }
    if (source != expected) {
        ++failures;
        std::printf("the fix gave:\n%s\ninstead of:\n%s\n", source.c_str(), expected.c_str());
    }
    accepts(source);
}

int main() {
    // The present and the past are fine.
    accepts("signal s = close");
    accepts("signal s = close / lag(close, 1) - 1");
    accepts("signal at open s = open / lag(close, 1) - 1");
    accepts("signal s = lag(lead(close, 3), 3)");  // cancels out
    accepts("x = lead(close, 3)\nsignal s = lag(x, 5)");
    accepts("input eps delay 2\nsignal s = lag(eps, 2)");
    accepts("input eps at open delay 2\nsignal at open s = lag(eps, 2)");
    accepts("label y = lead(close, 5) / close - 1");
    accepts("signal s = if close > open and not is_missing(volume) then 1 else -1");
    accepts("n = 4 * 5\nsignal s = mean(close, n)");
    accepts("signal s = (close +\n  open)  # comments and brackets\n\n");
    accepts("signal s = sum(close > open, 10) / 10");

    // The future is not, however it is written.
    rejects("signal s = lead(close, 1)", "look-ahead", "lead(close, 1)");
    rejects("signal s = lag(close, -1)", "look-ahead", "-1");
    rejects("signal s = close / lead(close, 1 + 1)", "look-ahead", "lead(close, 1 + 1)");
    rejects("x = lead(close, 3)\nsignal s = lag(x, 2)", "look-ahead", "lead(close, 3)");
    rejects("signal s = mean(lead(close, 1), 5)", "look-ahead", "lead(close, 1)");
    rejects("signal s = rank(lead(close, 1))", "look-ahead", "lead(close, 1)");
    rejects("signal s = if lead(close, 1) > close then 1 else 0", "look-ahead", "lead(close, 1)");
    rejects("signal s = fill(close, lead(close, 1))", "look-ahead", "lead(close, 1)");
    rejects("signal s = bfill(close)", "look-ahead", "bfill");
    rejects("signal at open s = close / open", "look-ahead", "close");
    rejects("signal at open s = lag(close, 1) + high", "look-ahead", "high");
    rejects("input eps delay 2\nsignal s = lag(eps, 1)", "look-ahead", "eps");
    rejects("input eps delay 2\nsignal at open s = lag(eps, 2)", "look-ahead", "eps");
    rejects("label y = lead(close, 1)\nsignal s = lag(y, 1)", "look-ahead", "y");
    rejects("label y = lead(close, 1)\nz = y + 1\nsignal s = close", "look-ahead", "y");

    // Statistics over the whole sample.
    rejects("signal s = (close - mean(close)) / std(close, 5)", "whole-sample", "mean(close)");
    rejects("signal s = zscore(close)", "whole-sample", "zscore(close)");
    rejects("signal s = corr(close, open)", "whole-sample", "corr(close, open)");

    // Adjusted prices.
    const std::string adjusted = "input open, high, low, close adjusted\n";
    accepts(adjusted + "signal s = close / lag(close, 1) - 1");
    accepts(adjusted + "signal s = log(close) - log(lag(close, 1))");
    accepts(adjusted + "signal s = (close - low) / (high - low)");
    accepts(adjusted + "signal s = zscore(close, 20)");
    accepts(adjusted + "signal s = corr(close, volume, 20)");
    accepts(adjusted + "signal s = std(log(close), 20)");
    accepts(adjusted + "signal s = if close > mean(close, 20) then 1 else 0");
    accepts(adjusted + "signal s = ts_rank(close, 20) + sign(close - open) + argmax(high, 5)");
    accepts(adjusted + "signal s = sqrt(close * open) / high");
    accepts(adjusted + "signal s = larger(close - open, 0) / close");
    accepts(adjusted + "signal s = cov(close, open, 9) / var(close, 9)");
    rejects(adjusted + "signal s = close", "adjusted", "close");
    rejects(adjusted + "signal s = close - open", "adjusted", "close - open");
    rejects(adjusted + "signal s = if close > 5 then 1 else 0", "adjusted", "close > 5");
    rejects(adjusted + "signal s = rank(close)", "adjusted", "rank(close)");
    rejects(adjusted + "signal s = log(close)", "adjusted", "log(close)");
    rejects(adjusted + "signal s = close * volume", "adjusted", "close * volume");
    rejects(adjusted + "signal s = close / (open + 1)", "adjusted", "(open + 1)");
    rejects(adjusted + "signal s = 1 / close", "adjusted", "1 / close");
    rejects(adjusted + "signal s = exp(close) / exp(open)", "adjusted", "exp(close)");
    rejects("input close adjusted\ninput volume adjusted\nsignal s = close / volume", "adjusted", "close / volume");

    rejects("input close, volume adjusted\nsignal s = close / mean(volume, 2)", "adjusted", "volume");
    rejects("input volume, close adjusted\nsignal s = close / mean(volume, 2)", "adjusted", "volume");
    accepts("input close adjusted\ninput volume adjusted\nsignal s = returns(close, 1) * volume / mean(volume, 2)");

    // Stocks that are not listed yet must not count.
    accepts("signal s = rank(fill(close, lag(close, 1)))");
    accepts("signal s = fill(rank(close), 0)");
    accepts("signal s = rank(if close > open then 1 else 0)");
    accepts("signal s = cs_mean(if is_missing(close) then lag(close, 1) else close)");
    rejects("signal s = rank(fill(close, 0))", "unlisted", "fill(close, 0)");
    rejects("signal s = cs_mean(if is_missing(close) then 0 else 1)", "unlisted", "if is_missing(close) then 0 else 1");
    rejects("x = mean(fill(close, 0), 5)\nlabel s = scale(x)", "unlisted", "x");
    rejects("signal s = cs_mean(1)", "unlisted", "1");

    // Suggested fixes.
    fixes("signal s = lead(close, 1) / close", "signal s = lag(close, 1) / close");
    fixes("signal s = lag(close, -3)", "signal s = lag(close, 3)");
    fixes("signal at open s = open / close", "signal at open s = open / lag(close, 1)");
    fixes("input eps delay 2\nsignal s = eps", "input eps delay 2\nsignal s = lag(eps, 2)");
    fixes("input eps delay 2\nsignal s = lag(eps, 1)", "input eps delay 2\nsignal s = lag(lag(eps, 1), 1)");
    fixes("signal s = close / mean(close)", "signal s = close / mean(close, 20)");
    fixes("signal s = clsoe", "signal s = close");

    // Everything else.
    rejects("", "syntax", "");
    rejects("x = close", "syntax", "x = close");
    rejects("signal s = close +", "syntax", "");
    rejects("signal s = close open", "syntax", "open");
    rejects("signal s = 1 < close < 2", "syntax", "<");
    rejects("signal s = close $ 2", "syntax", "$");
    rejects("signal s = 1e999", "syntax", "1e999");
    rejects("signal if = close", "syntax", "if");
    rejects("signal s = clsoe", "name", "clsoe");
    rejects("signal s = shift(close, 1)", "name", "shift");
    rejects("signal s = mean", "name", "mean");
    rejects("close = open", "name", "close");
    rejects("x = open\nx = close\nsignal s = x", "name", "x");
    rejects("signal s = s + 1", "name", "s");
    rejects("signal s = close + (open > 1)", "type", "(open > 1)");
    rejects("signal s = if close then 1 else 0", "type", "close");
    rejects("signal s = if close > 1 then 1 else close > 2", "type", "if close > 1 then 1 else close > 2");
    rejects("signal s = mean(close, volume)", "argument", "volume");
    rejects("signal s = mean(close, 2.5)", "argument", "2.5");
    rejects("signal s = mean(close, 0)", "argument", "0");
    rejects("signal s = std(close, 1)", "argument", "1");
    rejects("signal s = mean(close, 32769)", "argument", "32769");
    accepts("signal s = mean(close, 32768)");
    rejects("signal s = abs(close, 1)", "argument", "abs(close, 1)");
    std::string deep = "signal s = ";
    for (int i = 0; i < 5000; ++i) deep += "(";
    CHECK(!compile(deep).ok());  // no stack overflow
    std::string chain = "signal s = close";
    for (int i = 0; i < 5000; ++i) chain += " + close";
    CHECK(!compile(chain).ok());
    std::string twice = "a0 = lead(close, 1)\n", names = twice, far = "a0 = close\n";
    for (int i = 1; i <= 60; ++i)
        twice += "a" + std::to_string(i) + " = a" + std::to_string(i - 1) + " + a" + std::to_string(i - 1) + " * 0.5\n";
    rejects(twice + "signal s = a60", "look-ahead", "lead(close, 1)");  // not in exponential time
    for (int i = 1; i <= 20000; ++i) names += "a" + std::to_string(i) + " = a" + std::to_string(i - 1) + " + 1\n";
    rejects(names + "signal s = a20000", "look-ahead", "a20000");
    for (int i = 1; i <= 40; ++i) far += "a" + std::to_string(i) + " = lead(a" + std::to_string(i - 1) + ", 32768)\n";
    rejects(far + "signal s = a40", "argument", "lead(a30, 32768)");
    std::string noise = "signal s = close";
    for (int i = 0; i < 256; ++i) {
        noise[static_cast<std::size_t>(i % 16)] = static_cast<char>(i);
        (void)compile(noise);  // any bytes, no crash
    }

    // One error does not hide the next, and a broken name is reported once.
    {
        const Compiled c = compile("x = lag(close, -1)\ny = x + 1\nsignal s = y\nsignal t = opne");
        CHECK(c.errors.size() == 2);
    }
    // Shared work is done once: both signals need the same average.
    {
        const Compiled c = compile("signal a = mean(lag(close, 1), 5)\nsignal b = lag(mean(close, 5), 1)");
        CHECK(c.ok() && c.program.outputs[0].node == c.program.outputs[1].node);
    }
    // Reads and memory.
    {
        const Compiled c = compile("signal s = mean(close / lag(close, 1), 20) + lag(open, 3)\nlabel y = lead(high, 4)\nsignal e = ema(close, 3)");
        CHECK(c.ok());
        const Output& s = c.program.outputs[0];
        CHECK(s.reads.size() == 2 && s.reads[0].first == -20 && s.reads[0].last == 0 && s.reads[1].first == -3 && s.reads[1].last == -3);
        CHECK(c.program.nodes[static_cast<std::size_t>(s.node)].memory == 20);
        CHECK(c.program.outputs[1].late == 4);
        CHECK(c.program.memory == kForever);
    }
    return finish_tests("test_compile");
}
