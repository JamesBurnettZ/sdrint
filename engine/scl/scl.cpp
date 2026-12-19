// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The SCL compiler, which turns source text straight into code for a small
// stack machine in one pass, and the machine that runs it.
#include "scl.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <map>
#include <unordered_map>

namespace sdrint::scl {

namespace {

enum Op : std::int32_t {
    HALT,
    PUSHI,   // value
    PUSHK,   // index in the pool
    LOADL,   // offset in the frame
    STOREL,  // offset in the frame
    ADDRL,   // offset in the frame: pushes its address
    ADDRG,   // index in the data: pushes its address
    LOAD,    // address -> value
    STORE,   // address value ->
    IDX,     // dim stride: address index -> address
    ADDK,    // k: address -> address + k
    DUP,
    POP,
    ADDI, SUBI, MULI, DIVI, MODI, NEGI,
    ADDF, SUBF, MULF, DIVF, NEGF,
    BAND, BOR, BXOR, SHL, SHR, BNOT, LNOT,
    LTI, LEI, GTI, GEI, EQI, NEI,
    LTF, LEF, GTF, GEF, EQF, NEF,
    I2F, I2F2, F2I,   // I2F2 converts the value under the top one
    JMP, JZ, JNZ,     // target
    CALL,             // function
    RET, RETV,
    MATH,             // which: float functions
    IABS,
};

constexpr std::int64_t kData = std::int64_t(1) << 40;   // addresses of the constant tables start here

struct Builtin {
    const char* name;
    int args;
};
const Builtin kMath[] = {{"cos", 1},  {"sin", 1},   {"tan", 1},  {"acos", 1}, {"asin", 1}, {"atan", 1}, {"sqrt", 1},
                         {"exp", 1},  {"log", 1},   {"log2", 1}, {"log10", 1}, {"fabs", 1}, {"floor", 1}, {"ceil", 1},
                         {"pow", 2},  {"atan2", 2}, {"fmod", 2}};
constexpr int kMathCount = int(sizeof(kMath) / sizeof(kMath[0]));

// ------------------------------------------------------------ the words of the source

enum class Tok { End, Ident, Int, Float, String, Punct };

struct Token {
    Tok kind = Tok::End;
    std::string text;
    std::int64_t i = 0;
    double f = 0;
    int line = 1, column = 1;
};

struct Failure {
    int line, column;
    std::string message;
};

std::vector<Token> tokenize(const std::string& s)
{
    std::vector<Token> out;
    int line = 1;
    std::size_t lineStart = 0, i = 0;
    const std::size_t n = s.size();
    auto fail = [&](const std::string& m) { throw Failure{line, int(i - lineStart) + 1, m}; };
    static const char* const puncts[] = {"<<=", ">>=", "&&", "||", "==", "!=", "<=", ">=", "<<", ">>", "++", "--", "+=", "-=",
                                         "*=", "/=", "%=", "&=", "|=", "^="};
    while (i < n) {
        const char c = s[i];
        if (c == '\n') {
            ++line;
            lineStart = ++i;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r') {
            ++i;
            continue;
        }
        if (c == '/' && i + 1 < n && s[i + 1] == '/') {
            while (i < n && s[i] != '\n')
                ++i;
            continue;
        }
        if (c == '/' && i + 1 < n && s[i + 1] == '*') {
            i += 2;
            while (i + 1 < n && !(s[i] == '*' && s[i + 1] == '/')) {
                if (s[i] == '\n') {
                    ++line;
                    lineStart = i + 1;
                }
                ++i;
            }
            if (i + 1 >= n)
                fail("a comment is not closed");
            i += 2;
            continue;
        }
        Token t;
        t.line = line;
        t.column = int(i - lineStart) + 1;
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            const std::size_t a = i;
            while (i < n && (std::isalnum(static_cast<unsigned char>(s[i])) || s[i] == '_'))
                ++i;
            t.kind = Tok::Ident;
            t.text = s.substr(a, i - a);
        } else if (std::isdigit(static_cast<unsigned char>(c)) || (c == '.' && i + 1 < n && std::isdigit(static_cast<unsigned char>(s[i + 1])))) {
            const std::size_t a = i;
            if (c == '0' && i + 1 < n && (s[i + 1] == 'x' || s[i + 1] == 'X')) {
                i += 2;
                while (i < n && std::isxdigit(static_cast<unsigned char>(s[i])))
                    ++i;
                t.kind = Tok::Int;
                t.i = std::int64_t(std::stoull(s.substr(a + 2, i - a - 2), nullptr, 16));
            } else {
                bool real = false;
                while (i < n && std::isdigit(static_cast<unsigned char>(s[i])))
                    ++i;
                if (i < n && s[i] == '.') {
                    real = true;
                    ++i;
                    while (i < n && std::isdigit(static_cast<unsigned char>(s[i])))
                        ++i;
                }
                if (i < n && (s[i] == 'e' || s[i] == 'E')) {
                    real = true;
                    ++i;
                    if (i < n && (s[i] == '+' || s[i] == '-'))
                        ++i;
                    if (i >= n || !std::isdigit(static_cast<unsigned char>(s[i])))
                        fail("a number is not complete");
                    while (i < n && std::isdigit(static_cast<unsigned char>(s[i])))
                        ++i;
                }
                const std::string num = s.substr(a, i - a);
                if (real) {
                    t.kind = Tok::Float;
                    t.f = std::strtod(num.c_str(), nullptr);
                    if (i < n && (s[i] == 'f' || s[i] == 'F'))
                        ++i;
                } else {
                    t.kind = Tok::Int;
                    if (num.size() > 18)
                        fail("the number is too large");
                    t.i = std::stoll(num);
                }
            }
            if (i < n && (std::isalnum(static_cast<unsigned char>(s[i])) || s[i] == '_'))
                fail("a number runs into a name");
            t.text = s.substr(a, i - a);
        } else if (c == '"') {
            const std::size_t a = ++i;
            while (i < n && s[i] != '"' && s[i] != '\n')
                ++i;
            if (i >= n || s[i] != '"')
                fail("a text is not closed");
            t.kind = Tok::String;
            t.text = s.substr(a, i - a);
            ++i;
        } else {
            t.kind = Tok::Punct;
            for (const char* p : puncts)
                if (s.compare(i, std::strlen(p), p) == 0) {
                    t.text = p;
                    break;
                }
            if (t.text.empty()) {
                if (!std::strchr("+-*/%&|^~!<>=(){}[];,.", c))
                    fail(std::string("unexpected character '") + c + "'");
                t.text = std::string(1, c);
            }
            i += t.text.size();
        }
        out.push_back(std::move(t));
    }
    Token end;
    end.line = line;
    end.column = int(i - lineStart) + 1;
    out.push_back(end);
    return out;
}

// ------------------------------------------------------------ compiler

class Compiler {
public:
    explicit Compiler(std::vector<Token> t) : m_t(std::move(t)), m_p(std::make_shared<Program>()) {}

    std::shared_ptr<Program> run()
    {
        if (acceptWord("module")) {
            m_p->module = ident();
            if (cur().kind != Tok::String)
                fail("the module's version is missing, in quotes");
            m_p->version = next().text;
            expect(";");
        }
        while (cur().kind != Tok::End) {
            if (acceptWord("struct"))
                structDef();
            else if (acceptWord("const"))
                constDef();
            else
                functionDef();
        }
        return m_p;
    }

private:
    // what an expression left on the stack
    struct Val {
        Type type;
        bool address = false;    // an array or struct: its address
        bool readonly = false;   // part of a constant table
    };
    // what can be assigned to
    struct Place {
        enum Kind { Local, Address, Constant } kind = Address;
        Type type;
        int offset = 0;          // Local
        Slot value{};            // Constant
        bool readonly = false;
    };
    struct Local {
        Type type;
        int offset;
    };
    struct Loop {
        std::vector<int> breaks, continues;
    };

    // ---- tokens
    const Token& cur() const { return m_t[m_i]; }
    const Token& peekAt(int k) const { return m_t[std::min(m_i + std::size_t(k), m_t.size() - 1)]; }
    const Token& next()
    {
        const Token& t = m_t[m_i];
        if (m_i + 1 < m_t.size())
            ++m_i;
        return t;
    }
    [[noreturn]] void fail(const std::string& m) const { throw Failure{cur().line, cur().column, m}; }
    bool isPunct(const char* p) const { return cur().kind == Tok::Punct && cur().text == p; }
    bool isWord(const char* w) const { return cur().kind == Tok::Ident && cur().text == w; }
    bool accept(const char* p)
    {
        if (!isPunct(p))
            return false;
        next();
        return true;
    }
    bool acceptWord(const char* w)
    {
        if (!isWord(w))
            return false;
        next();
        return true;
    }
    void expect(const char* p)
    {
        if (!accept(p))
            fail(std::string("'") + p + "' expected" + (cur().kind == Tok::End ? " at the end" : ", not '" + cur().text + "'"));
    }
    std::string ident()
    {
        if (cur().kind != Tok::Ident)
            fail("a name expected");
        if (reserved(cur().text))
            fail("'" + cur().text + "' is a reserved word");
        return next().text;
    }
    static bool reserved(const std::string& w)
    {
        static const char* const words[] = {"module", "struct", "const", "int", "float", "void", "if", "else",
                                            "while", "for", "return", "break", "continue"};
        return std::any_of(std::begin(words), std::end(words), [&](const char* x) { return w == x; });
    }

    // ---- code
    int here() const { return int(m_p->code.size()); }
    void emit(std::int32_t op) { m_p->code.push_back(op); }
    void emit(std::int32_t op, std::int32_t a)
    {
        emit(op);
        emit(a);
    }
    void emit(std::int32_t op, std::int32_t a, std::int32_t b)
    {
        emit(op, a);
        emit(b);
    }
    int jump(std::int32_t op)
    {
        emit(op, 0);
        return here() - 1;
    }
    void patch(int at) { m_p->code[std::size_t(at)] = here(); }
    void pushInt(std::int64_t v)
    {
        if (v >= INT32_MIN && v <= INT32_MAX) {
            emit(PUSHI, std::int32_t(v));
            return;
        }
        Slot s;
        s.i = v;
        pushSlot(s);
    }
    void pushFloat(double v)
    {
        Slot s;
        s.f = v;
        pushSlot(s);
    }
    void pushSlot(Slot s)
    {
        auto& pool = m_p->pool;
        for (std::size_t k = 0; k < pool.size(); ++k)
            if (std::memcmp(&pool[k], &s, sizeof s) == 0) {
                emit(PUSHK, std::int32_t(k));
                return;
            }
        pool.push_back(s);
        emit(PUSHK, std::int32_t(pool.size() - 1));
    }

    // ---- types
    static Type scalar(Base b)
    {
        Type t;
        t.base = b;
        return t;
    }
    std::string name(const Type& t) const
    {
        std::string s = t.base == Base::Int ? "int" : t.base == Base::Float ? "float" : t.base == Base::Void ? "void" : m_p->structs[std::size_t(t.structId)].name;
        for (int d : t.dims)
            s += "[" + std::to_string(d) + "]";
        return s;
    }
    int slots(const Type& t) const { return t.count() * (t.base == Base::Struct ? m_p->structs[std::size_t(t.structId)].size : 1); }
    // int, float, void, or the name of a struct; false if it is none of them
    bool baseType(Type& t, bool allowVoid, bool allowStruct)
    {
        if (isWord("int") || isWord("float") || (allowVoid && isWord("void"))) {
            t = scalar(cur().text == "int" ? Base::Int : cur().text == "float" ? Base::Float : Base::Void);
            next();
            return true;
        }
        if (allowStruct && cur().kind == Tok::Ident) {
            if (const int id = m_p->structId(cur().text); id >= 0) {
                t = scalar(Base::Struct);
                t.structId = id;
                next();
                return true;
            }
        }
        return false;
    }
    void dims(Type& t)
    {
        while (accept("[")) {
            if (cur().kind != Tok::Int || cur().i <= 0 || cur().i > 1'000'000)
                fail("the size of an array must be a whole number from 1 to 1000000");
            t.dims.push_back(int(next().i));
            expect("]");
            if (t.count() > 1'000'000)
                fail("the array is too large");
        }
    }
    void taken(const std::string& n)
    {
        if (m_consts.count(n) || m_tables.count(n) || m_funcs.count(n) || m_p->structId(n) >= 0
            || std::any_of(std::begin(kMath), std::end(kMath), [&](const Builtin& b) { return n == b.name; }) || n == "abs")
            fail("'" + n + "' is already used");
    }

    // ---- declarations
    void structDef()
    {
        StructDef s;
        s.name = ident();
        taken(s.name);
        expect("{");
        while (!accept("}")) {
            Type base;
            if (!baseType(base, false, false))
                fail("a field must be int or float");
            do {
                Field f;
                f.name = ident();
                if (s.find(f.name))
                    fail("the field '" + f.name + "' is there twice");
                f.type = base;
                dims(f.type);
                f.offset = s.size;
                s.size += f.type.count();
                s.fields.push_back(f);
            } while (accept(","));
            expect(";");
        }
        accept(";");
        if (s.fields.empty())
            fail("a struct needs fields");
        m_p->structs.push_back(std::move(s));
    }

    double number(bool real)
    {
        double sign = 1;
        while (isPunct("-") || isPunct("+"))
            sign *= next().text == "-" ? -1 : 1;
        if (cur().kind == Tok::Int)
            return sign * double(next().i);
        if (cur().kind == Tok::Float) {
            if (!real)
                fail("a whole number expected");
            return sign * next().f;
        }
        fail("a number expected");
    }

    void constDef()
    {
        Type t;
        if (!baseType(t, false, false))
            fail("a constant must be int or float");
        const std::string n = ident();
        taken(n);
        dims(t);
        expect("=");
        const bool real = t.base == Base::Float;
        if (!t.isArray()) {
            Slot v;
            const double x = number(real);
            if (real)
                v.f = x;
            else
                v.i = std::int64_t(x);
            m_consts[n] = {t, v};
            expect(";");
            return;
        }
        const int at = int(m_p->data.size());
        int depth = 0;
        expect("{");
        ++depth;
        while (depth > 0) {
            if (accept("{")) {
                ++depth;
                continue;
            }
            if (accept("}")) {
                --depth;
                accept(",");
                continue;
            }
            Slot v;
            const double x = number(real);
            if (real)
                v.f = x;
            else
                v.i = std::int64_t(x);
            m_p->data.push_back(v);
            if (!isPunct("}"))
                expect(",");
        }
        expect(";");
        const int got = int(m_p->data.size()) - at;
        if (got != t.count())
            fail("'" + n + "' has " + std::to_string(got) + " values, not " + std::to_string(t.count()));
        m_tables[n] = {t, at};
    }

    void functionDef()
    {
        Function f;
        if (!baseType(f.ret, true, false))
            fail("a function, struct or const expected");
        f.name = ident();
        taken(f.name);
        expect("(");
        m_scopes.assign(1, {});
        m_frame = 0;
        if (!isPunct(")")) {
            do {
                Param p;
                if (!baseType(p.type, false, true))
                    fail("a parameter must be int, float or a struct");
                p.name = ident();
                dims(p.type);
                if (m_scopes.back().count(p.name))
                    fail("the parameter '" + p.name + "' is there twice");
                // arrays and structs are passed as their address
                m_scopes.back()[p.name] = {p.type, m_frame++};
                f.params.push_back(p);
            } while (accept(","));
        }
        expect(")");
        f.entry = here();
        m_ret = f.ret;
        const int index = int(m_p->functions.size());
        m_p->functions.push_back(f);   // it may call itself
        m_funcs[f.name] = index;
        m_params = int(f.params.size());
        expect("{");
        m_scopes.emplace_back();
        while (!accept("}"))
            statement();
        if (f.ret.base == Base::Void) {
            emit(RET);
        } else {   // falling off the end gives 0
            if (f.ret.base == Base::Float)
                pushFloat(0);
            else
                pushInt(0);
            emit(RETV);
        }
        m_p->functions[std::size_t(index)].frameSize = m_frame;
        m_scopes.clear();
    }

    void localDecl(const Type& base)
    {
        do {
            const std::string n = ident();
            if (m_scopes.back().count(n))
                fail("'" + n + "' is already declared here");
            Type t = base;
            dims(t);
            const int off = m_frame;
            m_frame += slots(t);
            if (m_frame > Machine::kMemory / 4)
                fail("the local variables are too large");
            m_scopes.back()[n] = {t, off};
            if (accept("=")) {
                if (!t.isScalar())
                    fail("only single values can be given a starting value");
                convert(expr(), t);
                emit(STOREL, off);
            }
        } while (accept(","));
    }

    const Local* local(const std::string& n) const
    {
        for (auto s = m_scopes.rbegin(); s != m_scopes.rend(); ++s)
            if (auto it = s->find(n); it != s->end())
                return &it->second;
        return nullptr;
    }

    // ---- statements
    void statement()
    {
        if (accept(";"))
            return;
        if (accept("{")) {
            m_scopes.emplace_back();
            while (!accept("}"))
                statement();
            m_scopes.pop_back();
            return;
        }
        Type base;
        if (baseType(base, false, true)) {
            localDecl(base);
            expect(";");
            return;
        }
        if (acceptWord("if")) {
            expect("(");
            condition();
            expect(")");
            const int skip = jump(JZ);
            statement();
            if (acceptWord("else")) {
                const int end = jump(JMP);
                patch(skip);
                statement();
                patch(end);
            } else {
                patch(skip);
            }
            return;
        }
        if (acceptWord("while")) {
            const int top = here();
            expect("(");
            condition();
            expect(")");
            const int out = jump(JZ);
            m_loops.emplace_back();
            statement();
            for (int c : m_loops.back().continues)
                m_p->code[std::size_t(c)] = top;
            emit(JMP, top);
            patch(out);
            for (int b : m_loops.back().breaks)
                patch(b);
            m_loops.pop_back();
            return;
        }
        if (acceptWord("for")) {
            m_scopes.emplace_back();
            expect("(");
            if (!accept(";")) {
                if (baseType(base, false, false))
                    localDecl(base);
                else
                    simple();
                expect(";");
            }
            // the test; the step, which runs after the body; the body
            const int test = here();
            int out = -1;
            if (!accept(";")) {
                condition();
                expect(";");
                out = jump(JZ);
            }
            const int toBody = jump(JMP);
            const int stepAt = here();
            if (!isPunct(")"))
                simple();
            expect(")");
            emit(JMP, test);
            patch(toBody);
            m_loops.emplace_back();
            statement();
            emit(JMP, stepAt);
            if (out >= 0)
                patch(out);
            for (int c : m_loops.back().continues)
                m_p->code[std::size_t(c)] = stepAt;
            for (int b : m_loops.back().breaks)
                patch(b);
            m_loops.pop_back();
            m_scopes.pop_back();
            return;
        }
        if (acceptWord("return")) {
            if (m_ret.base == Base::Void) {
                emit(RET);
            } else {
                convert(expr(), m_ret);
                emit(RETV);
            }
            expect(";");
            return;
        }
        if (acceptWord("break") || acceptWord("continue")) {
            const bool brk = m_t[m_i - 1].text == "break";
            if (m_loops.empty())
                fail("break and continue belong in a loop");
            (brk ? m_loops.back().breaks : m_loops.back().continues).push_back(jump(JMP));
            expect(";");
            return;
        }
        simple();
        expect(";");
    }

    // an assignment, ++, -- or a call
    void simple()
    {
        if (isPunct("++") || isPunct("--")) {
            const bool up = next().text == "++";
            step(place(), up);
            return;
        }
        if (cur().kind == Tok::Ident && peekAt(1).kind == Tok::Punct && peekAt(1).text == "(") {
            const Val v = call();
            if (v.type.base != Base::Void)
                emit(POP);
            return;
        }
        Place p = place();
        if (p.kind == Place::Constant || p.readonly)
            fail("a constant cannot be changed");
        if (!p.type.isScalar())
            fail("only single values can be assigned, not whole arrays or structs");
        if (accept("++") || accept("--")) {
            step(p, m_t[m_i - 1].text == "++");
            return;
        }
        static const std::map<std::string, std::string> ops{{"+=", "+"}, {"-=", "-"}, {"*=", "*"}, {"/=", "/"}, {"%=", "%"},
                                                           {"&=", "&"}, {"|=", "|"}, {"^=", "^"}, {"<<=", "<<"}, {">>=", ">>"}};
        if (accept("=")) {
            if (p.kind == Place::Local) {
                convert(expr(), p.type);
                emit(STOREL, p.offset);
            } else {
                convert(expr(), p.type);
                emit(STORE);
            }
            return;
        }
        if (cur().kind != Tok::Punct || !ops.count(cur().text))
            fail("'=' expected");
        const std::string op = ops.at(next().text);
        if (p.kind == Place::Local) {
            emit(LOADL, p.offset);
        } else {
            emit(DUP);
            emit(LOAD);
        }
        const Val r = expr();
        const Type t = binary(op, p.type, r.type);
        convert(Val{t}, p.type);
        emit(p.kind == Place::Local ? STOREL : STORE, p.offset);
        if (p.kind != Place::Local)
            m_p->code.pop_back();   // STORE has no operand
    }

    void step(const Place& p, bool up)
    {
        if (p.kind == Place::Constant || p.readonly || !p.type.isScalar())
            fail("only a variable can be counted up or down");
        if (p.kind == Place::Local) {
            emit(LOADL, p.offset);
        } else {
            emit(DUP);
            emit(LOAD);
        }
        if (p.type.base == Base::Float) {
            pushFloat(1);
            emit(up ? ADDF : SUBF);
        } else {
            emit(PUSHI, 1);
            emit(up ? ADDI : SUBI);
        }
        if (p.kind == Place::Local)
            emit(STOREL, p.offset);
        else
            emit(STORE);
    }

    // A name and its indexes and fields. For an element, its address is pushed.
    Place place()
    {
        const std::string n = ident();
        Place p;
        if (const Local* l = local(n)) {
            p.type = l->type;
            const bool param = l->offset < m_params && (l->type.isArray() || l->type.base == Base::Struct);
            if (!isPunct("[") && !isPunct(".") && l->type.isScalar()) {
                p.kind = Place::Local;
                p.offset = l->offset;
                return p;
            }
            emit(param ? LOADL : ADDRL, l->offset);   // a parameter holds the address
        } else if (auto c = m_consts.find(n); c != m_consts.end()) {
            p.kind = Place::Constant;
            p.type = c->second.first;
            p.value = c->second.second;
            return p;
        } else if (auto g = m_tables.find(n); g != m_tables.end()) {
            p.type = g->second.first;
            p.readonly = true;
            emit(ADDRG, g->second.second);
        } else {
            fail("'" + n + "' is not declared");
        }
        for (;;) {
            if (accept("[")) {
                if (!p.type.isArray())
                    fail("'" + n + "' is not an array here");
                const Val i = expr();
                if (!i.type.isScalar() || i.type.base != Base::Int || i.address)
                    fail("an array index must be a whole number");
                const int dim = p.type.dims.front();
                p.type.dims.erase(p.type.dims.begin());
                emit(IDX, dim, slots(p.type));
                expect("]");
            } else if (accept(".")) {
                if (p.type.base != Base::Struct || p.type.isArray())
                    fail("only a struct has fields");
                const std::string fn = ident();
                const Field* f = m_p->structs[std::size_t(p.type.structId)].find(fn);
                if (!f)
                    fail("'" + m_p->structs[std::size_t(p.type.structId)].name + "' has no field '" + fn + "'");
                if (f->offset)
                    emit(ADDK, f->offset);
                p.type = f->type;
            } else {
                break;
            }
        }
        return p;
    }

    // ---- expressions
    void condition()
    {
        const Val v = expr();
        truth(v);
    }
    void truth(const Val& v)
    {
        if (!v.type.isScalar() || v.address)
            fail("a single value expected");
        if (v.type.base == Base::Float) {
            pushFloat(0);
            emit(NEF);
        }
    }
    void convert(const Val& v, const Type& to)
    {
        if (!v.type.isScalar() || v.address)
            fail("a single value expected");
        if (v.type.base == to.base)
            return;
        if (v.type.base == Base::Int && to.base == Base::Float) {
            emit(I2F);
            return;
        }
        fail("a float is not turned into an int without int(...)");
    }

    Val expr()
    {
        if (++m_depth > 100)
            fail("the expression is nested too deeply");
        const Val v = logicOr();
        --m_depth;
        return v;
    }

    Val logic(bool isOr)
    {
        Val l = isOr ? logic(false) : bitOr();
        const char* op = isOr ? "||" : "&&";
        if (!isPunct(op))
            return l;
        truth(l);
        std::vector<int> outs{jump(isOr ? JNZ : JZ)};
        while (accept(op)) {
            truth(isOr ? logic(false) : bitOr());
            outs.push_back(jump(isOr ? JNZ : JZ));
        }
        emit(PUSHI, isOr ? 0 : 1);
        const int end = jump(JMP);
        for (int o : outs)
            patch(o);
        emit(PUSHI, isOr ? 1 : 0);
        patch(end);
        return Val{scalar(Base::Int)};
    }
    Val logicOr() { return logic(true); }

    // the levels of binary operators, loosest first
    Val level(int k)
    {
        static const std::vector<std::vector<std::string>> levels{{"|"}, {"^"}, {"&"}, {"==", "!="}, {"<", "<=", ">", ">="},
                                                                  {"<<", ">>"}, {"+", "-"}, {"*", "/", "%"}};
        if (k == int(levels.size()))
            return unary();
        Val l = level(k + 1);
        for (;;) {
            const auto& ops = levels[std::size_t(k)];
            if (cur().kind != Tok::Punct || std::find(ops.begin(), ops.end(), cur().text) == ops.end())
                return l;
            const std::string op = next().text;
            const Val r = level(k + 1);
            if (l.address || r.address || !l.type.isScalar() || !r.type.isScalar())
                fail("'" + op + "' works on single values");
            l = Val{binary(op, l.type, r.type)};
        }
    }
    Val bitOr() { return level(0); }

    // Both values are on the stack; emits the operation and gives its type.
    Type binary(const std::string& op, const Type& a, const Type& b)
    {
        const bool real = a.base == Base::Float || b.base == Base::Float;
        const bool whole = op == "%" || op == "&" || op == "|" || op == "^" || op == "<<" || op == ">>";
        if (whole && real)
            fail("'" + op + "' works on whole numbers only");
        if (real) {
            if (a.base == Base::Int)
                emit(I2F2);
            if (b.base == Base::Int)
                emit(I2F);
        }
        static const std::map<std::string, std::pair<Op, Op>> table{
            {"+", {ADDI, ADDF}}, {"-", {SUBI, SUBF}}, {"*", {MULI, MULF}}, {"/", {DIVI, DIVF}}, {"%", {MODI, MODI}},
            {"&", {BAND, BAND}}, {"|", {BOR, BOR}},   {"^", {BXOR, BXOR}}, {"<<", {SHL, SHL}}, {">>", {SHR, SHR}},
            {"<", {LTI, LTF}},   {"<=", {LEI, LEF}},  {">", {GTI, GTF}},   {">=", {GEI, GEF}}, {"==", {EQI, EQF}},
            {"!=", {NEI, NEF}}};
        const auto& ops = table.at(op);
        emit(real ? ops.second : ops.first);
        const bool compare = op == "<" || op == "<=" || op == ">" || op == ">=" || op == "==" || op == "!=";
        return scalar(compare || !real ? Base::Int : Base::Float);
    }

    Val unary()
    {
        if (accept("-")) {
            const Val v = unary();
            if (!v.type.isScalar() || v.address)
                fail("'-' works on single values");
            emit(v.type.base == Base::Float ? NEGF : NEGI);
            return v;
        }
        if (accept("+"))
            return unary();
        if (accept("!")) {
            truth(unary());
            emit(LNOT);
            return Val{scalar(Base::Int)};
        }
        if (accept("~")) {
            const Val v = unary();
            if (v.type.base != Base::Int || !v.type.isScalar() || v.address)
                fail("'~' works on whole numbers only");
            emit(BNOT);
            return v;
        }
        return primary();
    }

    Val primary()
    {
        const Token& t = cur();
        if (t.kind == Tok::Int) {
            pushInt(next().i);
            return Val{scalar(Base::Int)};
        }
        if (t.kind == Tok::Float) {
            pushFloat(next().f);
            return Val{scalar(Base::Float)};
        }
        if (accept("(")) {
            const Val v = expr();
            expect(")");
            return v;
        }
        if (isWord("int") || isWord("float")) {   // int(x), float(x)
            const bool toInt = next().text == "int";
            expect("(");
            const Val v = expr();
            expect(")");
            if (!v.type.isScalar() || v.address)
                fail("only a single value can be converted");
            if (toInt && v.type.base == Base::Float)
                emit(F2I);
            else if (!toInt && v.type.base == Base::Int)
                emit(I2F);
            return Val{scalar(toInt ? Base::Int : Base::Float)};
        }
        if (t.kind != Tok::Ident)
            fail(t.kind == Tok::End ? "the source ends in the middle of an expression" : "unexpected '" + t.text + "'");
        if (peekAt(1).kind == Tok::Punct && peekAt(1).text == "(") {
            const Val v = call();
            if (v.type.base == Base::Void)
                fail("'" + t.text + "' gives no value");
            return v;
        }
        const Place p = place();
        if (p.kind == Place::Constant) {
            if (p.type.base == Base::Float)
                pushFloat(p.value.f);
            else
                pushInt(p.value.i);
            return Val{p.type};
        }
        if (p.kind == Place::Local) {
            emit(LOADL, p.offset);
            return Val{p.type};
        }
        if (p.type.isScalar()) {
            emit(LOAD);
            return Val{p.type};
        }
        return Val{p.type, true, p.readonly};
    }

    Val call()
    {
        const std::string n = next().text;
        expect("(");
        for (int k = 0; k < kMathCount; ++k)
            if (n == kMath[k].name) {
                for (int a = 0; a < kMath[k].args; ++a) {
                    if (a)
                        expect(",");
                    convert(expr(), scalar(Base::Float));
                }
                expect(")");
                emit(MATH, k);
                return Val{scalar(Base::Float)};
            }
        if (n == "abs") {
            const Val v = expr();
            expect(")");
            if (!v.type.isScalar() || v.address)
                fail("abs works on single values");
            if (v.type.base == Base::Float)
                emit(MATH, 11);   // fabs
            else
                emit(IABS);
            return v;
        }
        const auto it = m_funcs.find(n);
        if (it == m_funcs.end())
            fail("there is no function '" + n + "' before this");
        const Function& f = m_p->functions[std::size_t(it->second)];
        const std::vector<Param> params = f.params;
        const Type ret = f.ret;
        const int index = it->second;
        for (std::size_t a = 0; a < params.size(); ++a) {
            if (a)
                expect(",");
            const Type& want = params[a].type;
            const Val v = expr();
            if (want.isScalar()) {
                convert(v, want);
                continue;
            }
            if (!v.address || v.type.base != want.base || v.type.structId != want.structId || v.type.dims != want.dims)
                fail("'" + params[a].name + "' of '" + n + "' must be " + name(want));
            if (v.readonly)
                fail("a constant table cannot be passed to a function");
        }
        expect(")");
        emit(CALL, index);
        return Val{ret};
    }

    std::vector<Token> m_t;
    std::size_t m_i = 0;
    std::shared_ptr<Program> m_p;
    std::unordered_map<std::string, std::pair<Type, Slot>> m_consts;
    std::unordered_map<std::string, std::pair<Type, int>> m_tables;
    std::unordered_map<std::string, int> m_funcs;
    std::vector<std::unordered_map<std::string, Local>> m_scopes;
    std::vector<Loop> m_loops;
    int m_frame = 0, m_params = 0, m_depth = 0;
    Type m_ret;
};

} // namespace

// ------------------------------------------------------------ program

int Type::count() const
{
    long long n = 1;
    for (int d : dims)
        n = std::min<long long>(n * d, 1LL << 30);
    return int(n);
}

const Field* StructDef::find(const std::string& n) const
{
    for (const Field& f : fields)
        if (f.name == n)
            return &f;
    return nullptr;
}

const Function* Program::function(const std::string& n) const
{
    for (const Function& f : functions)
        if (f.name == n)
            return &f;
    return nullptr;
}

const StructDef* Program::structDef(const std::string& n) const
{
    const int id = structId(n);
    return id < 0 ? nullptr : &structs[std::size_t(id)];
}

int Program::structId(const std::string& n) const
{
    for (std::size_t i = 0; i < structs.size(); ++i)
        if (structs[i].name == n)
            return int(i);
    return -1;
}

std::string Error::text() const
{
    return line ? "line " + std::to_string(line) + ", column " + std::to_string(column) + ": " + message : message;
}

std::shared_ptr<const Program> compile(const std::string& source, Error* err)
{
    try {
        if (source.size() > 4'000'000)
            throw Failure{0, 0, "the source is too large"};
        Compiler c(tokenize(source));
        return c.run();
    } catch (const Failure& f) {
        if (err)
            *err = Error{f.line, f.column, f.message};
    } catch (const std::exception& e) {   // a number out of range
        if (err)
            *err = Error{0, 0, e.what()};
    }
    return nullptr;
}

// ------------------------------------------------------------ machine

Machine::Machine(std::shared_ptr<const Program> program) : m_prog(std::move(program)), m_mem(std::size_t(kMemory)), m_stack(1 << 12) {}

int Machine::reserve(int n)
{
    if (n < 0 || m_argTop + n > kMemory / 2)
        return -1;
    const int at = m_argTop;
    std::fill(m_mem.begin() + at, m_mem.begin() + at + n, Slot{});
    m_argTop += n;
    return at;
}

bool Machine::fail(const std::string& why)
{
    m_error = why;
    return false;
}

bool Machine::call(const Function& entry, const std::vector<Slot>& args, Slot* result)
{
    const Program& p = *m_prog;
    const std::int32_t* code = p.code.data();
    const int codeSize = int(p.code.size());
    Slot* mem = m_mem.data();
    Slot* st = m_stack.data();
    const int stackMax = int(m_stack.size()) - 8;
    struct Frame {
        int pc, fp, top;
    };
    std::vector<Frame> frames;
    frames.reserve(32);
    int sp = 0, fp = 0, top = m_argTop, pc = 0;
    std::int64_t steps = 0;
    m_error.clear();
    if (args.size() != entry.params.size())
        return fail("wrong number of arguments for " + entry.name);

    auto enter = [&](const Function& f, int retPc) -> bool {
        if (int(frames.size()) >= kMaxDepth)
            return fail("calls are nested too deeply");
        if (top + f.frameSize > kMemory)
            return fail("out of memory");
        const int n = int(f.params.size());
        const int newFp = top;
        for (int k = 0; k < n; ++k)
            mem[newFp + k] = st[sp - n + k];
        sp -= n;
        std::fill(mem + newFp + n, mem + newFp + f.frameSize, Slot{});
        frames.push_back({retPc, fp, top});
        fp = newFp;
        top = newFp + f.frameSize;
        pc = f.entry;
        return true;
    };
    auto address = [&](std::int64_t a, Slot*& s, bool write) -> bool {
        if (a >= kData) {
            const std::int64_t k = a - kData;
            if (write)
                return fail("a constant table cannot be changed");
            if (k >= std::int64_t(p.data.size()))
                return fail("outside a table");
            s = const_cast<Slot*>(&p.data[std::size_t(k)]);
            return true;
        }
        if (a < 0 || a >= kMemory)
            return fail("outside memory");
        s = mem + a;
        return true;
    };

    for (const Slot& a : args)
        st[sp++] = a;
    if (!enter(entry, -1))
        return false;
    for (;;) {
        if (++steps > kMaxSteps)
            return fail("took too long (" + entry.name + ")");
        if (pc < 0 || pc >= codeSize)
            return fail("bad code");
        if (sp > stackMax)
            return fail("the expression is too deep");
        const std::int32_t op = code[pc++];
        switch (op) {
        case PUSHI: st[sp++].i = code[pc++]; break;
        case PUSHK: st[sp++] = p.pool[std::size_t(code[pc++])]; break;
        case LOADL: st[sp++] = mem[fp + code[pc++]]; break;
        case STOREL: mem[fp + code[pc++]] = st[--sp]; break;
        case ADDRL: st[sp++].i = fp + code[pc++]; break;
        case ADDRG: st[sp++].i = kData + code[pc++]; break;
        case LOAD: {
            Slot* s;
            if (!address(st[sp - 1].i, s, false))
                return false;
            st[sp - 1] = *s;
            break;
        }
        case STORE: {
            Slot* s;
            if (!address(st[sp - 2].i, s, true))
                return false;
            *s = st[sp - 1];
            sp -= 2;
            break;
        }
        case IDX: {
            const std::int64_t i = st[--sp].i;
            const int dim = code[pc++], stride = code[pc++];
            if (i < 0 || i >= dim)
                return fail("index " + std::to_string(i) + " is outside 0.." + std::to_string(dim - 1) + " (" + entry.name + ")");
            st[sp - 1].i += i * stride;
            break;
        }
        case ADDK: st[sp - 1].i += code[pc++]; break;
        case DUP: st[sp] = st[sp - 1]; ++sp; break;
        case POP: --sp; break;
        case ADDI: --sp; st[sp - 1].i = std::int64_t(std::uint64_t(st[sp - 1].i) + std::uint64_t(st[sp].i)); break;
        case SUBI: --sp; st[sp - 1].i = std::int64_t(std::uint64_t(st[sp - 1].i) - std::uint64_t(st[sp].i)); break;
        case MULI: --sp; st[sp - 1].i = std::int64_t(std::uint64_t(st[sp - 1].i) * std::uint64_t(st[sp].i)); break;
        case DIVI:
        case MODI: {
            --sp;
            const std::int64_t b = st[sp].i, a = st[sp - 1].i;
            if (b == 0)
                return fail("division by zero (" + entry.name + ")");
            if (b == -1)
                st[sp - 1].i = op == DIVI ? std::int64_t(0 - std::uint64_t(a)) : 0;
            else
                st[sp - 1].i = op == DIVI ? a / b : a % b;
            break;
        }
        case NEGI: st[sp - 1].i = std::int64_t(0 - std::uint64_t(st[sp - 1].i)); break;
        case ADDF: --sp; st[sp - 1].f += st[sp].f; break;
        case SUBF: --sp; st[sp - 1].f -= st[sp].f; break;
        case MULF: --sp; st[sp - 1].f *= st[sp].f; break;
        case DIVF: --sp; st[sp - 1].f /= st[sp].f; break;
        case NEGF: st[sp - 1].f = -st[sp - 1].f; break;
        case BAND: --sp; st[sp - 1].i &= st[sp].i; break;
        case BOR: --sp; st[sp - 1].i |= st[sp].i; break;
        case BXOR: --sp; st[sp - 1].i ^= st[sp].i; break;
        case SHL: --sp; st[sp - 1].i = std::int64_t(std::uint64_t(st[sp - 1].i) << (st[sp].i & 63)); break;
        case SHR: --sp; st[sp - 1].i >>= (st[sp].i & 63); break;
        case BNOT: st[sp - 1].i = ~st[sp - 1].i; break;
        case LNOT: st[sp - 1].i = st[sp - 1].i == 0; break;
        case LTI: --sp; st[sp - 1].i = st[sp - 1].i < st[sp].i; break;
        case LEI: --sp; st[sp - 1].i = st[sp - 1].i <= st[sp].i; break;
        case GTI: --sp; st[sp - 1].i = st[sp - 1].i > st[sp].i; break;
        case GEI: --sp; st[sp - 1].i = st[sp - 1].i >= st[sp].i; break;
        case EQI: --sp; st[sp - 1].i = st[sp - 1].i == st[sp].i; break;
        case NEI: --sp; st[sp - 1].i = st[sp - 1].i != st[sp].i; break;
        case LTF: --sp; st[sp - 1].i = st[sp - 1].f < st[sp].f; break;
        case LEF: --sp; st[sp - 1].i = st[sp - 1].f <= st[sp].f; break;
        case GTF: --sp; st[sp - 1].i = st[sp - 1].f > st[sp].f; break;
        case GEF: --sp; st[sp - 1].i = st[sp - 1].f >= st[sp].f; break;
        case EQF: --sp; st[sp - 1].i = st[sp - 1].f == st[sp].f; break;
        case NEF: --sp; st[sp - 1].i = st[sp - 1].f != st[sp].f; break;
        case I2F: st[sp - 1].f = double(st[sp - 1].i); break;
        case I2F2: st[sp - 2].f = double(st[sp - 2].i); break;
        case F2I: {
            const double v = st[sp - 1].f;   // towards zero, as C does; NaN and huge values are clamped
            st[sp - 1].i = std::isnan(v) ? 0 : v >= 9.2e18 ? INT64_MAX : v <= -9.2e18 ? INT64_MIN : std::int64_t(v);
            break;
        }
        case JMP: pc = code[pc]; break;
        case JZ: pc = st[--sp].i == 0 ? code[pc] : pc + 1; break;
        case JNZ: pc = st[--sp].i != 0 ? code[pc] : pc + 1; break;
        case CALL: {
            const int k = code[pc++];
            if (k < 0 || k >= int(p.functions.size()))
                return fail("bad code");
            if (!enter(p.functions[std::size_t(k)], pc))
                return false;
            break;
        }
        case RET:
        case RETV: {
            const Frame f = frames.back();
            frames.pop_back();
            fp = f.fp;
            top = f.top;
            pc = f.pc;
            if (pc < 0) {
                if (result && op == RETV)
                    *result = st[sp - 1];
                return true;
            }
            break;
        }
        case MATH: {
            const int k = code[pc++];
            const double a = st[sp - 1].f;
            double r = 0;
            switch (k) {
            case 0: r = std::cos(a); break;
            case 1: r = std::sin(a); break;
            case 2: r = std::tan(a); break;
            case 3: r = std::acos(a); break;
            case 4: r = std::asin(a); break;
            case 5: r = std::atan(a); break;
            case 6: r = std::sqrt(a); break;
            case 7: r = std::exp(a); break;
            case 8: r = std::log(a); break;
            case 9: r = std::log2(a); break;
            case 10: r = std::log10(a); break;
            case 11: r = std::fabs(a); break;
            case 12: r = std::floor(a); break;
            case 13: r = std::ceil(a); break;
            default: {   // two arguments
                const double x = st[sp - 2].f;
                r = k == 14 ? std::pow(x, a) : k == 15 ? std::atan2(x, a) : std::fmod(x, a);
                --sp;
            }
            }
            st[sp - 1].f = r;
            break;
        }
        case IABS: st[sp - 1].i = st[sp - 1].i < 0 ? std::int64_t(0 - std::uint64_t(st[sp - 1].i)) : st[sp - 1].i; break;
        default: return fail("bad code");
        }
    }
}

} // namespace sdrint::scl
