// Formula block: a value computed from the values of the block's input with an expression the
// user writes, e.g. "Temperature - 0.5 * Pressure" or "if(rms > 2, rms, 0)". The expression is
// parsed once (configure: syntax, prepare: names) into a small stack program; process() runs it
// without allocating. The same code runs in Studio on Windows and in the runtime on QNX.

#include "blocks_internal.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

namespace signallab {
namespace blocks {
namespace {

using namespace sdk;

enum class Op : unsigned char { Const, Var, Neg, Not, Add, Sub, Mul, Div, Mod, Pow, Lt, Le, Gt, Ge, Eq, Ne, And, Or, Call };
enum class Fn : unsigned char { Abs, Sqrt, Exp, Log, Log10, Sin, Cos, Tan, Floor, Ceil, Round, Sign, Min, Max, Pow, Clamp, If };

struct FnInfo {
    const char* name;
    Fn fn;
    int min_args, max_args;  // max_args < 0: any number >= min_args
};

constexpr FnInfo kFunctions[] = {
    {"abs", Fn::Abs, 1, 1},     {"sqrt", Fn::Sqrt, 1, 1},   {"exp", Fn::Exp, 1, 1},     {"log", Fn::Log, 1, 1},
    {"log10", Fn::Log10, 1, 1}, {"sin", Fn::Sin, 1, 1},     {"cos", Fn::Cos, 1, 1},     {"tan", Fn::Tan, 1, 1},
    {"floor", Fn::Floor, 1, 1}, {"ceil", Fn::Ceil, 1, 1},   {"round", Fn::Round, 1, 1}, {"sign", Fn::Sign, 1, 1},
    {"min", Fn::Min, 1, -1},    {"max", Fn::Max, 1, -1},    {"pow", Fn::Pow, 2, 2},     {"clamp", Fn::Clamp, 3, 3},
    {"if", Fn::If, 3, 3},
};

constexpr std::size_t kMaxLength = 2000;   // characters of the expression
constexpr std::size_t kMaxProgram = 1000;  // instructions

struct Instr {
    Op op = Op::Const;
    Fn fn = Fn::Abs;
    int argc = 0;
    double value = 0;       // Const
    std::size_t index = 0;  // Var: index into the input's values (set in prepare)
    std::string name;       // Var: the name as written
    std::size_t column = 0; // Var: where, for messages
};

// Recursive-descent parser that emits the program in postfix order.
//   expr    := or
//   or      := and (("or" | "||") and)*
//   and     := compare (("and" | "&&") compare)*
//   compare := sum (("<" | "<=" | ">" | ">=" | "==" | "!=") sum)?
//   sum     := product (("+" | "-") product)*
//   product := unary (("*" | "/" | "%") unary)*
//   unary   := ("-" | "+" | "not" | "!") unary | power
//   power   := primary ("^" unary)?
//   primary := number | name | name "(" expr ("," expr)* ")" | "(" expr ")"
class Parser {
public:
    Parser(const std::string& text, std::vector<Instr>& out) : s_(text), out_(out) {}

    void parse() {
        skip();
        if (pos_ >= s_.size()) fail("the formula is empty");
        expr();
        skip();
        if (pos_ < s_.size()) fail(std::string("unexpected '") + s_[pos_] + "'");
    }

private:
    [[noreturn]] void fail(const std::string& what) const {
        throw ConfigError(what + " at column " + std::to_string(pos_ + 1) + " of the formula \"" + s_ + "\"");
    }

    void skip() {
        while (pos_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[pos_]))) ++pos_;
    }

    bool eat(const char* tok) {
        skip();
        const std::size_t n = std::char_traits<char>::length(tok);
        if (s_.compare(pos_, n, tok) != 0) return false;
        // a word operator must not run into a name ("order" is not "or" + "der")
        if (std::isalpha(static_cast<unsigned char>(tok[0])) && pos_ + n < s_.size() && isNameChar(s_[pos_ + n])) return false;
        pos_ += n;
        return true;
    }

    static bool isNameStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
    static bool isNameChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

    void emit(Op op) {
        Instr i;
        i.op = op;
        push(std::move(i));
    }

    void push(Instr i) {
        if (out_.size() >= kMaxProgram) fail("the formula is too long");
        out_.push_back(std::move(i));
    }

    void expr() {
        if (++depth_ > 200) fail("too many nested parentheses");
        orExpr();
        --depth_;
    }

    void orExpr() {
        andExpr();
        while (eat("||") || eat("or")) {
            andExpr();
            emit(Op::Or);
        }
    }

    void andExpr() {
        compare();
        while (eat("&&") || eat("and")) {
            compare();
            emit(Op::And);
        }
    }

    void compare() {
        sum();
        static const struct {
            const char* tok;
            Op op;
        } ops[] = {{"<=", Op::Le}, {">=", Op::Ge}, {"==", Op::Eq}, {"!=", Op::Ne}, {"<", Op::Lt}, {">", Op::Gt}};
        for (const auto& o : ops) {
            if (eat(o.tok)) {
                sum();
                emit(o.op);
                skip();
                if (pos_ < s_.size() && (s_[pos_] == '<' || s_[pos_] == '>' || s_[pos_] == '=' || s_[pos_] == '!')) {
                    fail("comparisons cannot be chained: use 'and' (a < b and b < c)");
                }
                return;
            }
        }
        skip();
        if (pos_ < s_.size() && s_[pos_] == '=') fail("use '==' to compare");
    }

    void sum() {
        product();
        for (;;) {
            if (eat("+")) {
                product();
                emit(Op::Add);
            } else if (eat("-")) {
                product();
                emit(Op::Sub);
            } else {
                return;
            }
        }
    }

    void product() {
        unary();
        for (;;) {
            if (eat("*")) {
                unary();
                emit(Op::Mul);
            } else if (eat("/")) {
                unary();
                emit(Op::Div);
            } else if (eat("%")) {
                unary();
                emit(Op::Mod);
            } else {
                return;
            }
        }
    }

    void unary() {
        if (++depth_ > 200) fail("the formula nests too deeply");
        if (eat("-")) {
            unary();
            emit(Op::Neg);
        } else if (eat("+")) {
            unary();
        } else if (eat("!=")) {
            fail("'!=' needs a value on its left");
        } else if (eat("!") || eat("not")) {
            unary();
            emit(Op::Not);
        } else {
            power();
        }
        --depth_;
    }

    void power() {
        primary();
        if (eat("^")) {
            unary();  // right-associative, and 2^-1 works
            emit(Op::Pow);
        }
    }

    void primary() {
        skip();
        if (pos_ >= s_.size()) fail("a value is missing at the end");
        const char c = s_[pos_];
        if (std::isdigit(static_cast<unsigned char>(c)) || c == '.') {
            number();
            return;
        }
        if (eat("(")) {
            expr();
            if (!eat(")")) fail("')' is missing");
            return;
        }
        if (c == '[') {
            // [a name with spaces or other characters], e.g. [Volume Flow RateRMS]
            const std::size_t start = ++pos_;
            const std::size_t end = s_.find(']', start);
            if (end == std::string::npos) fail("']' is missing");
            std::string name = s_.substr(start, end - start);
            const auto a = name.find_first_not_of(" \t"), b = name.find_last_not_of(" \t");
            name = a == std::string::npos ? std::string() : name.substr(a, b - a + 1);
            if (name.empty()) fail("a name is missing between [ and ]");
            pos_ = end + 1;
            Instr i;
            i.op = Op::Var;
            i.name = name;
            i.column = start + 1;
            push(std::move(i));
            return;
        }
        if (!isNameStart(c)) fail(std::string("unexpected '") + c + "'");
        const std::size_t start = pos_;
        while (pos_ < s_.size() && isNameChar(s_[pos_])) ++pos_;
        const std::string name = s_.substr(start, pos_ - start);
        if (eat("(")) {
            const FnInfo* f = nullptr;
            for (const auto& k : kFunctions) {
                if (name == k.name) f = &k;
            }
            if (!f) {
                pos_ = start;
                fail("unknown function '" + name + "' (abs, sqrt, exp, log, log10, sin, cos, tan, floor, ceil, round, "
                     "sign, min, max, pow, clamp, if)");
            }
            int argc = 0;
            skip();
            if (!eat(")")) {
                do {
                    expr();
                    ++argc;
                } while (eat(","));
                if (!eat(")")) fail("')' is missing after the arguments of " + name + "()");
            }
            if (argc < f->min_args || (f->max_args >= 0 && argc > f->max_args)) {
                const std::string want = f->max_args < 0 ? "at least " + std::to_string(f->min_args)
                                                          : std::to_string(f->min_args);
                pos_ = start;
                fail(name + "() takes " + want + " argument" + (f->min_args == 1 ? "" : "s") + ", not " + std::to_string(argc));
            }
            Instr i;
            i.op = Op::Call;
            i.fn = f->fn;
            i.argc = argc;
            push(std::move(i));
            return;
        }
        if (name == "and" || name == "or" || name == "not") {
            pos_ = start;
            fail("'" + name + "' needs values on both sides");
        }
        Instr i;
        i.op = Op::Var;  // a name of the input, x, x0, x1, ... or pi: resolved in prepare()
        i.name = name;
        i.column = start + 1;
        push(std::move(i));
    }

    void number() {
        const char* begin = s_.c_str() + pos_;
        char* end = nullptr;
        const double v = std::strtod(begin, &end);
        if (end == begin) fail("not a number");
        pos_ += static_cast<std::size_t>(end - begin);
        if (pos_ < s_.size() && isNameStart(s_[pos_])) fail("a number runs into a name (write 2 * x, not 2x)");
        Instr i;
        i.op = Op::Const;
        i.value = v;
        push(std::move(i));
    }

    const std::string& s_;
    std::vector<Instr>& out_;
    std::size_t pos_ = 0;
    int depth_ = 0;
};

class Formula : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "features.formula";
        i.category = "Features";
        i.title = "Formula";
        i.description =
            "A value computed from the input with a formula you write, e.g. \"Temperature - 0.5 * Pressure\" or "
            "\"if(rms > 2, rms, 0)\". Names are the input's feature names, in [ ] when they have spaces "
            "([Volume Flow RateRMS]); x is the first value, x0, x1, ... by position; a scalar input is x, an event "
            "input is x = 1 while active. Operators + - * / % ^, "
            "comparisons < <= > >= == != (1 or 0), and, or, not; functions abs, sqrt, exp, log, log10, sin, cos, tan, "
            "floor, ceil, round, sign, min, max, pow, clamp(x, lo, hi), if(condition, then, else); the constant pi. "
            "The alarm output is active while the value is not 0. To use several blocks, join them first with "
            "Merge features.";
        i.inputs = {{"in", PortType::Features, "the values the formula reads (or a scalar or an event)",
                     {PortType::Scalar, PortType::Event}}};
        i.outputs = {{"value", PortType::Scalar, "the formula's value"},
                     {"alarm", PortType::Event, "active while the value is not 0 (e.g. for a condition)"}};
        i.params = {text("expression", "Formula", "x", "e.g. Temperature - 0.5 * Pressure; see the block description")};
        return i;
    }

    void configure(const nlohmann::json& p) override {
        expression_ = p["expression"].get<std::string>();
        if (expression_.size() > kMaxLength) {
            throw ConfigError("the formula is longer than " + std::to_string(kMaxLength) + " characters");
        }
        program_.clear();
        Parser(expression_, program_).parse();
        // stack depth the program needs: allocated once in prepare()
        int depth = 0, most = 0;
        for (const auto& in : program_) {
            switch (in.op) {
                case Op::Const:
                case Op::Var: ++depth; break;
                case Op::Neg:
                case Op::Not: break;
                case Op::Call: depth -= in.argc - 1; break;
                default: --depth; break;
            }
            most = std::max(most, depth);
        }
        stack_size_ = static_cast<std::size_t>(std::max(most, 1));
    }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        const Shape& s = in[0];
        kind_ = s.type;
        std::vector<std::string> names;
        if (s.type == PortType::Features) names = s.names;
        const std::size_t count = s.type == PortType::Features ? s.size : 1;
        for (auto& i : program_) {
            if (i.op != Op::Var) continue;
            const auto it = std::find(names.begin(), names.end(), i.name);
            if (it != names.end()) {
                i.index = static_cast<std::size_t>(it - names.begin());
                continue;
            }
            if (i.name == "x" || (s.type == PortType::Scalar && i.name == "value")) {
                i.index = 0;
                continue;
            }
            if (i.name == "pi") {
                i.op = Op::Const;
                i.value = 3.14159265358979323846;
                continue;
            }
            // x0, x1, ...: by position
            if (i.name.size() > 1 && i.name[0] == 'x' &&
                std::all_of(i.name.begin() + 1, i.name.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; })) {
                const std::size_t k = static_cast<std::size_t>(std::strtoull(i.name.c_str() + 1, nullptr, 10));
                if (k < count) {
                    i.index = k;
                    continue;
                }
                throw ConfigError("'" + i.name + "' at column " + std::to_string(i.column) + ": the input has " +
                                  std::to_string(count) + " value" + (count == 1 ? "" : "s") + " (x0 to x" +
                                  std::to_string(count - 1) + ")");
            }
            std::string known;
            if (s.type == PortType::Features) {
                for (std::size_t k = 0; k < names.size() && k < 12; ++k) known += (k ? ", " : "") + names[k];
                if (names.size() > 12) known += ", ...";
            } else {
                known = s.type == PortType::Scalar ? "x (the scalar)" : "x (1 while the event is active)";
            }
            throw ConfigError("unknown name '" + i.name + "' at column " + std::to_string(i.column) +
                              "; the input has: " + known);
        }
        stack_.assign(stack_size_, 0.0);
        Shape v;
        v.type = PortType::Scalar;
        v.size = 1;
        Shape a = v;
        a.type = PortType::Event;
        return {v, a};
    }

    void process(const Buffer* const* in, Buffer* const* out) override {
        const Buffer& b = *in[0];
        double* st = stack_.data();
        std::size_t sp = 0;
        for (const Instr& i : program_) {
            switch (i.op) {
                case Op::Const: st[sp++] = i.value; break;
                case Op::Var:
                    st[sp++] = kind_ == PortType::Event ? (b.active ? 1.0 : 0.0) : b.data[i.index];
                    break;
                case Op::Neg: st[sp - 1] = -st[sp - 1]; break;
                case Op::Not: st[sp - 1] = truth(st[sp - 1]) ? 0.0 : 1.0; break;
                case Op::Call: sp = call(i, st, sp); break;
                default: {
                    const double y = st[--sp];
                    double& x = st[sp - 1];
                    x = binary(i.op, x, y);
                    break;
                }
            }
        }
        const double v = sp > 0 ? st[sp - 1] : std::nan("");
        out[0]->data[0] = v;
        out[1]->data[0] = v;
        out[1]->active = truth(v);
    }

private:
    // NaN is neither true nor false: a condition on a missing value does not raise an alarm
    static bool truth(double v) { return v != 0.0 && !std::isnan(v); }

    static double binary(Op op, double x, double y) {
        switch (op) {
            case Op::Add: return x + y;
            case Op::Sub: return x - y;
            case Op::Mul: return x * y;
            case Op::Div: return x / y;
            case Op::Mod: return std::fmod(x, y);
            case Op::Pow: return std::pow(x, y);
            case Op::Lt: return x < y ? 1.0 : 0.0;
            case Op::Le: return x <= y ? 1.0 : 0.0;
            case Op::Gt: return x > y ? 1.0 : 0.0;
            case Op::Ge: return x >= y ? 1.0 : 0.0;
            case Op::Eq: return x == y ? 1.0 : 0.0;
            case Op::Ne: return x != y ? 1.0 : 0.0;
            case Op::And: return truth(x) && truth(y) ? 1.0 : 0.0;
            case Op::Or: return truth(x) || truth(y) ? 1.0 : 0.0;
            default: return std::nan("");
        }
    }

    static std::size_t call(const Instr& i, double* st, std::size_t sp) {
        const std::size_t n = static_cast<std::size_t>(i.argc);
        double* a = st + (sp - n);
        double r = 0;
        switch (i.fn) {
            case Fn::Abs: r = std::fabs(a[0]); break;
            case Fn::Sqrt: r = std::sqrt(a[0]); break;
            case Fn::Exp: r = std::exp(a[0]); break;
            case Fn::Log: r = std::log(a[0]); break;
            case Fn::Log10: r = std::log10(a[0]); break;
            case Fn::Sin: r = std::sin(a[0]); break;
            case Fn::Cos: r = std::cos(a[0]); break;
            case Fn::Tan: r = std::tan(a[0]); break;
            case Fn::Floor: r = std::floor(a[0]); break;
            case Fn::Ceil: r = std::ceil(a[0]); break;
            case Fn::Round: r = std::round(a[0]); break;
            case Fn::Sign: r = std::isnan(a[0]) ? a[0] : static_cast<double>((a[0] > 0) - (a[0] < 0)); break;
            case Fn::Min:
            case Fn::Max: {
                // a NaN argument makes the result NaN (a missing value is not silently skipped)
                r = a[0];
                for (std::size_t k = 1; k < n; ++k) {
                    if (std::isnan(a[k]) || std::isnan(r)) r = std::nan("");
                    else r = i.fn == Fn::Min ? std::min(r, a[k]) : std::max(r, a[k]);
                }
                break;
            }
            case Fn::Pow: r = std::pow(a[0], a[1]); break;
            case Fn::Clamp: r = std::isnan(a[0]) ? a[0] : std::min(std::max(a[0], a[1]), a[2]); break;
            case Fn::If: r = truth(a[0]) ? a[1] : a[2]; break;
        }
        sp -= n;
        st[sp++] = r;
        return sp;
    }

    std::string expression_;
    std::vector<Instr> program_;
    std::vector<double> stack_;
    std::size_t stack_size_ = 1;
    PortType kind_ = PortType::Features;
};

}  // namespace

void register_formula(sdk::Registry& r) { r.add(Formula::info(), &sdk::create<Formula>); }

}  // namespace blocks
}  // namespace signallab
