// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// SCL, the sdrint codec language: a small C-like language in which parts of
// sdrint that are not shipped as machine code are distributed as source and
// compiled on the user's computer (see docs/scl.md).
//
// A program can do nothing but compute: it has no input or output, no
// pointers and no heap. Every array access is checked against the array's
// size, and every call has a limit on the work it may do, so a broken or
// hostile source can give wrong results, but cannot reach the rest of sdrint.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace sdrint::scl {

enum class Base : std::uint8_t { Void, Int, Float, Struct };

struct Type {
    Base base = Base::Void;
    int structId = -1;
    std::vector<int> dims;   // empty: a single value

    bool isArray() const { return !dims.empty(); }
    bool isScalar() const { return dims.empty() && (base == Base::Int || base == Base::Float); }
    int count() const;       // values in an array (1 if not one)
};

union Slot {
    std::int64_t i;
    double f;
};

struct Field {
    std::string name;
    Type type;
    int offset = 0;          // in slots from the start of the struct
};

struct StructDef {
    std::string name;
    std::vector<Field> fields;
    int size = 0;            // in slots
    const Field* find(const std::string& name) const;
};

struct Param {
    std::string name;
    Type type;
};

struct Function {
    std::string name;
    Type ret;
    std::vector<Param> params;
    int frameSize = 0;       // slots of parameters and local variables
    int entry = 0;           // where its code starts
};

struct Program {
    std::string module, version;   // from "module NAME "VERSION";"
    std::vector<StructDef> structs;
    std::vector<Function> functions;
    std::vector<Slot> data;        // the constant tables
    std::vector<Slot> pool;        // constants used in the code
    std::vector<std::int32_t> code;

    const Function* function(const std::string& name) const;
    const StructDef* structDef(const std::string& name) const;
    int structId(const std::string& name) const;
};

struct Error {
    int line = 0, column = 0;
    std::string message;
    std::string text() const;      // "line 3, column 7: ..."
};

// Compiles source text. Returns null and fills err if it is not a valid program.
std::shared_ptr<const Program> compile(const std::string& source, Error* err);

// Runs functions of a program. One per thread: it holds the memory of the calls.
class Machine {
public:
    explicit Machine(std::shared_ptr<const Program> program);

    const Program& program() const { return *m_prog; }
    // Room for the arrays and structs handed to a function: the address of
    // the first of n zeroed slots. Valid until clear().
    int reserve(int n);
    void clear() { m_argTop = 0; }
    Slot* at(int address) { return &m_mem[std::size_t(address)]; }

    // Scalars are passed as values, arrays and structs as addresses from
    // reserve(). False if it failed at run time (see error()).
    bool call(const Function& f, const std::vector<Slot>& args, Slot* result = nullptr);
    const std::string& error() const { return m_error; }

    static constexpr std::int64_t kMaxSteps = 20'000'000;   // per call
    static constexpr int kMemory = 1 << 16;                  // slots
    static constexpr int kMaxDepth = 200;                    // nested calls

private:
    bool fail(const std::string& why);
    std::shared_ptr<const Program> m_prog;
    std::vector<Slot> m_mem;
    std::vector<Slot> m_stack;   // operands
    int m_argTop = 0;
    std::string m_error;
};

} // namespace sdrint::scl
