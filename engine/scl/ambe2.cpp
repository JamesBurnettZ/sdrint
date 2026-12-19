// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "ambe2.h"

#include "mbelib.h"
#include "scl.h"

#include <atomic>
#include <cstddef>
#include <memory>
#include <mutex>

namespace sdrint::codec {

namespace {

using scl::Base;
using scl::Machine;
using scl::Program;
using scl::Slot;

// A field of mbe_parms, as the source must declare it.
struct Want {
    const char* name;
    Base base;
    int count;   // 1: a single value
    std::size_t offset;
};
const Want kFields[] = {
    {"w0", Base::Float, 1, offsetof(mbe_parms, w0)},           {"L", Base::Int, 1, offsetof(mbe_parms, L)},
    {"K", Base::Int, 1, offsetof(mbe_parms, K)},               {"Vl", Base::Int, 57, offsetof(mbe_parms, Vl)},
    {"Ml", Base::Float, 57, offsetof(mbe_parms, Ml)},          {"log2Ml", Base::Float, 57, offsetof(mbe_parms, log2Ml)},
    {"PHIl", Base::Float, 57, offsetof(mbe_parms, PHIl)},      {"PSIl", Base::Float, 57, offsetof(mbe_parms, PSIl)},
    {"gamma", Base::Float, 1, offsetof(mbe_parms, gamma)},     {"un", Base::Int, 1, offsetof(mbe_parms, un)},
    {"repeat", Base::Int, 1, offsetof(mbe_parms, repeat)},     {"swn", Base::Int, 1, offsetof(mbe_parms, swn)},
};

struct Codec {
    std::shared_ptr<const Program> program;
    const scl::Function *c0 = nullptr, *data = nullptr, *demod = nullptr, *parms = nullptr;
    const scl::StructDef* layout = nullptr;
    int offsets[std::size(kFields)] = {};
};

std::shared_ptr<const Codec> g_codec;   // read and written with std::atomic_load/store
std::mutex g_errorMutex;
std::string g_runError;

std::shared_ptr<const Codec> current() { return std::atomic_load(&g_codec); }

bool check(const Program& p, Codec& c, std::string* error)
{
    auto fail = [&](const std::string& m) {
        if (error)
            *error = m;
        return false;
    };
    c.layout = p.structDef("parms");
    if (!c.layout)
        return fail("struct parms is missing");
    for (std::size_t k = 0; k < std::size(kFields); ++k) {
        const scl::Field* f = c.layout->find(kFields[k].name);
        if (!f || f->type.base != kFields[k].base || f->type.count() != kFields[k].count || f->type.dims.size() > 1
            || (kFields[k].count > 1) != f->type.isArray())
            return fail(std::string("field ") + kFields[k].name + " of struct parms is missing or not as mbelib has it");
        c.offsets[k] = f->offset;
    }
    const int parmsId = p.structId("parms");
    auto fn = [&](const char* name, Base ret, std::initializer_list<std::vector<int>> arrays, int structs) -> const scl::Function* {
        const scl::Function* f = p.function(name);
        if (!f || f->ret.base != ret || int(f->params.size()) != int(arrays.size()) + structs)
            return nullptr;
        std::size_t i = 0;
        for (const auto& dims : arrays) {
            const scl::Type& t = f->params[i++].type;
            if (t.base != Base::Int || t.dims != dims)
                return nullptr;
        }
        for (; i < f->params.size(); ++i)
            if (f->params[i].type.base != Base::Struct || f->params[i].type.structId != parmsId || f->params[i].type.isArray())
                return nullptr;
        return f;
    };
    if (!(c.c0 = fn("ecc_c0", Base::Int, {{4, 24}}, 0)))
        return fail("int ecc_c0(int fr[4][24]) is missing");
    if (!(c.data = fn("ecc_data", Base::Int, {{4, 24}, {49}}, 0)))
        return fail("int ecc_data(int fr[4][24], int d[49]) is missing");
    if (!(c.demod = fn("demodulate", Base::Void, {{4, 24}}, 0)))
        return fail("void demodulate(int fr[4][24]) is missing");
    if (!(c.parms = fn("decode_parms", Base::Int, {{49}}, 2)))
        return fail("int decode_parms(int d[49], parms cur, parms prev) is missing");
    return true;
}

// The machine of this thread, for the codec in use.
struct Local {
    std::shared_ptr<const Codec> codec;
    std::unique_ptr<Machine> machine;
};

Machine* machineFor(const std::shared_ptr<const Codec>& c)
{
    thread_local Local local;
    if (local.codec != c) {
        local.codec = c;
        local.machine = std::make_unique<Machine>(c->program);
    }
    local.machine->clear();
    return local.machine.get();
}

void failed(const Machine& m)
{
    std::lock_guard<std::mutex> l(g_errorMutex);
    g_runError = m.error();
}

int putFrame(Machine& m, const char fr[4][24])
{
    const int at = m.reserve(4 * 24);
    for (int i = 0; i < 4 * 24; ++i)
        m.at(at + i)->i = fr[i / 24][i % 24];
    return at;
}

void getFrame(Machine& m, int at, char fr[4][24])
{
    for (int i = 0; i < 4 * 24; ++i)
        fr[i / 24][i % 24] = char(m.at(at + i)->i & 1);
}

int putParms(Machine& m, const Codec& c, const mbe_parms* p)
{
    const int at = m.reserve(c.layout->size);
    const char* base = reinterpret_cast<const char*>(p);
    for (std::size_t k = 0; k < std::size(kFields); ++k)
        for (int j = 0; j < kFields[k].count; ++j) {
            Slot* s = m.at(at + c.offsets[k] + j);
            if (kFields[k].base == Base::Float)
                s->f = reinterpret_cast<const float*>(base + kFields[k].offset)[j];
            else
                s->i = reinterpret_cast<const int*>(base + kFields[k].offset)[j];
        }
    return at;
}

void getParms(Machine& m, const Codec& c, int at, mbe_parms* p)
{
    char* base = reinterpret_cast<char*>(p);
    for (std::size_t k = 0; k < std::size(kFields); ++k)
        for (int j = 0; j < kFields[k].count; ++j) {
            const Slot* s = m.at(at + c.offsets[k] + j);
            if (kFields[k].base == Base::Float)
                reinterpret_cast<float*>(base + kFields[k].offset)[j] = float(s->f);
            else
                reinterpret_cast<int*>(base + kFields[k].offset)[j] = int(s->i);
        }
}

Slot address(int a)
{
    Slot s;
    s.i = a;
    return s;
}

} // namespace

bool installAmbe2(const std::string& source, std::string* error, std::string* version)
{
    scl::Error e;
    auto p = scl::compile(source, &e);
    if (!p) {
        if (error)
            *error = e.text();
        return false;
    }
    auto c = std::make_shared<Codec>();
    c->program = p;
    if (!check(*p, *c, error))
        return false;
    if (version)
        *version = p->version;
    std::atomic_store(&g_codec, std::shared_ptr<const Codec>(c));
    std::lock_guard<std::mutex> l(g_errorMutex);
    g_runError.clear();
    return true;
}

void removeAmbe2() { std::atomic_store(&g_codec, std::shared_ptr<const Codec>()); }

bool ambe2Ready() { return current() != nullptr; }

std::string ambe2Version()
{
    const auto c = current();
    return c ? c->program->version : std::string();
}

std::string ambe2RunError()
{
    std::lock_guard<std::mutex> l(g_errorMutex);
    return g_runError;
}

} // namespace sdrint::codec

using namespace sdrint::codec;

extern "C" {

int sdrint_ambe2_ready(void) { return ambe2Ready() ? 1 : 0; }

int sdrint_ambe2_ecc_c0(char fr[4][24])
{
    const auto c = current();
    if (!c)
        return -1;
    Machine* m = machineFor(c);
    const int at = putFrame(*m, fr);
    Slot r;
    if (!m->call(*c->c0, {address(at)}, &r)) {
        failed(*m);
        return -1;
    }
    getFrame(*m, at, fr);
    return int(r.i);
}

int sdrint_ambe2_ecc_data(char fr[4][24], char* d)
{
    const auto c = current();
    if (!c)
        return -1;
    Machine* m = machineFor(c);
    const int at = putFrame(*m, fr), bits = m->reserve(49);
    Slot r;
    if (!m->call(*c->data, {address(at), address(bits)}, &r)) {
        failed(*m);
        return -1;
    }
    for (int i = 0; i < 49; ++i)
        d[i] = char(m->at(bits + i)->i & 1);
    return int(r.i);
}

int sdrint_ambe2_demodulate(char fr[4][24])
{
    const auto c = current();
    if (!c)
        return -1;
    Machine* m = machineFor(c);
    const int at = putFrame(*m, fr);
    if (!m->call(*c->demod, {address(at)})) {
        failed(*m);
        return -1;
    }
    getFrame(*m, at, fr);
    return 0;
}

int sdrint_ambe2_decode_parms(const char* d, struct mbe_parameters* cur, struct mbe_parameters* prev)
{
    const auto c = current();
    if (!c)
        return -1;
    Machine* m = machineFor(c);
    const int bits = m->reserve(49);
    for (int i = 0; i < 49; ++i)
        m->at(bits + i)->i = d[i];
    const int a = putParms(*m, *c, cur), b = putParms(*m, *c, prev);
    Slot r;
    if (!m->call(*c->parms, {address(bits), address(a), address(b)}, &r)) {
        failed(*m);
        return -1;
    }
    getParms(*m, *c, a, cur);
    getParms(*m, *c, b, prev);
    return int(r.i);
}

} // extern "C"
