// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "decode/reed_solomon.h"

#include <algorithm>
#include <cstring>

namespace sdrint::decode {

namespace {
constexpr int NN = 255;
constexpr int A0 = NN;   // log of zero
} // namespace

ReedSolomon::ReedSolomon(int gfpoly, int fcr, int prim, int nroots, int pad)
    : m_fcr(fcr), m_prim(prim), m_nroots(nroots), m_pad(pad)
{
    m_index[0] = A0;
    m_alpha[A0] = 0;
    int sr = 1;
    for (int i = 0; i < NN; ++i) {
        m_index[sr] = uint8_t(i);
        m_alpha[i] = uint8_t(sr);
        sr <<= 1;
        if (sr & 0x100)
            sr ^= gfpoly;
        sr &= 0xFF;
    }
    int iprim = 1;
    while (iprim % prim != 0)
        iprim += NN;
    m_iprim = iprim / prim;

    std::vector<int> g(size_t(nroots) + 1, 0);
    g[0] = 1;
    for (int i = 0, root = fcr * prim; i < nroots; ++i, root += prim) {
        g[size_t(i) + 1] = 1;
        for (int j = i; j > 0; --j)
            g[size_t(j)] = g[size_t(j)] ? g[size_t(j) - 1] ^ m_alpha[modnn(m_index[g[size_t(j)]] + root)] : g[size_t(j) - 1];
        g[0] = m_alpha[modnn(m_index[g[0]] + root)];
    }
    m_gen.resize(size_t(nroots) + 1);
    for (int i = 0; i <= nroots; ++i)
        m_gen[size_t(i)] = m_index[g[size_t(i)]];
}

void ReedSolomon::encode(const uint8_t* data, uint8_t* parity) const
{
    std::memset(parity, 0, size_t(m_nroots));
    for (int i = 0; i < dataLength(); ++i) {
        const int fb = m_index[data[i] ^ parity[0]];
        if (fb != A0)
            for (int j = 1; j < m_nroots; ++j)
                parity[j] ^= m_alpha[modnn(fb + m_gen[size_t(m_nroots - j)])];
        std::memmove(parity, parity + 1, size_t(m_nroots - 1));
        parity[m_nroots - 1] = fb != A0 ? m_alpha[modnn(fb + m_gen[0])] : 0;
    }
}

int ReedSolomon::decode(uint8_t* data, const std::vector<int>& erasures) const
{
    const int nr = m_nroots;
    const int noEras = int(erasures.size());
    if (noEras > nr)
        return -1;
    const size_t n = size_t(nr);
    std::vector<int> s(n, 0), lambda(n + 1, 0), b(n + 1, 0), t(n + 1, 0), omega(n + 1, 0), root(n, 0), reg(n + 1, 0), loc(n, 0);

    // syndromes
    for (int i = 0; i < nr; ++i)
        s[size_t(i)] = data[0];
    for (int j = 1; j < NN - m_pad; ++j)
        for (int i = 0; i < nr; ++i)
            s[size_t(i)] = s[size_t(i)] == 0 ? data[j] : data[j] ^ m_alpha[modnn(m_index[s[size_t(i)]] + (m_fcr + i) * m_prim)];
    int synError = 0;
    for (int i = 0; i < nr; ++i) {
        synError |= s[size_t(i)];
        s[size_t(i)] = m_index[s[size_t(i)]];
    }
    if (!synError)
        return 0;

    lambda[0] = 1;
    if (noEras > 0) {   // the erasure locator
        lambda[1] = m_alpha[modnn(m_prim * (NN - 1 - (erasures[0] + m_pad)))];
        for (int i = 1; i < noEras; ++i) {
            const int u = modnn(m_prim * (NN - 1 - (erasures[size_t(i)] + m_pad)));
            for (int j = i + 1; j > 0; --j) {
                const int tmp = m_index[lambda[size_t(j) - 1]];
                if (tmp != A0)
                    lambda[size_t(j)] ^= m_alpha[modnn(u + tmp)];
            }
        }
    }
    for (int i = 0; i <= nr; ++i)
        b[size_t(i)] = m_index[lambda[size_t(i)]];

    // Berlekamp-Massey
    int r = noEras, el = noEras;
    while (++r <= nr) {
        int discr = 0;
        for (int i = 0; i < r; ++i)
            if (lambda[size_t(i)] != 0 && s[size_t(r - i - 1)] != A0)
                discr ^= m_alpha[modnn(m_index[lambda[size_t(i)]] + s[size_t(r - i - 1)])];
        discr = m_index[discr];
        if (discr == A0) {
            std::copy_backward(b.begin(), b.begin() + nr, b.begin() + nr + 1);
            b[0] = A0;
        } else {
            t[0] = lambda[0];
            for (int i = 0; i < nr; ++i)
                t[size_t(i) + 1] = b[size_t(i)] != A0 ? lambda[size_t(i) + 1] ^ m_alpha[modnn(discr + b[size_t(i)])] : lambda[size_t(i) + 1];
            if (2 * el <= r + noEras - 1) {
                el = r + noEras - el;
                for (int i = 0; i <= nr; ++i)
                    b[size_t(i)] = lambda[size_t(i)] == 0 ? A0 : modnn(m_index[lambda[size_t(i)]] - discr + NN);
            } else {
                std::copy_backward(b.begin(), b.begin() + nr, b.begin() + nr + 1);
                b[0] = A0;
            }
            lambda = t;
        }
    }
    int degLambda = 0;
    for (int i = 0; i <= nr; ++i) {
        lambda[size_t(i)] = m_index[lambda[size_t(i)]];
        if (lambda[size_t(i)] != A0)
            degLambda = i;
    }

    // Chien search: the roots of lambda
    for (int i = 1; i <= nr; ++i)
        reg[size_t(i)] = lambda[size_t(i)];
    int count = 0;
    for (int i = 1, k = m_iprim - 1; i <= NN; ++i, k = modnn(k + m_iprim)) {
        int q = 1;
        for (int j = degLambda; j > 0; --j)
            if (reg[size_t(j)] != A0) {
                reg[size_t(j)] = modnn(reg[size_t(j)] + j);
                q ^= m_alpha[reg[size_t(j)]];
            }
        if (q != 0)
            continue;
        root[size_t(count)] = i;
        loc[size_t(count)] = k;
        if (++count == degLambda)
            break;
    }
    if (degLambda != count || count == 0)
        return -1;

    // omega = s * lambda mod x^nr
    const int degOmega = degLambda - 1;
    for (int i = 0; i <= degOmega; ++i) {
        int tmp = 0;
        for (int j = i; j >= 0; --j)
            if (s[size_t(i - j)] != A0 && lambda[size_t(j)] != A0)
                tmp ^= m_alpha[modnn(s[size_t(i - j)] + lambda[size_t(j)])];
        omega[size_t(i)] = m_index[tmp];
    }

    // Forney: the error values
    for (int j = count - 1; j >= 0; --j) {
        if (loc[size_t(j)] < m_pad)
            return -1;   // in the part that is not sent: not a real codeword
        int num1 = 0;
        for (int i = degOmega; i >= 0; --i)
            if (omega[size_t(i)] != A0)
                num1 ^= m_alpha[modnn(omega[size_t(i)] + i * root[size_t(j)])];
        const int num2 = m_alpha[modnn(root[size_t(j)] * (m_fcr - 1) + NN)];
        int den = 0;
        for (int i = std::min(degLambda, nr - 1) & ~1; i >= 0; i -= 2)
            if (lambda[size_t(i) + 1] != A0)
                den ^= m_alpha[modnn(lambda[size_t(i) + 1] + i * root[size_t(j)])];
        if (den == 0)
            return -1;
        if (num1 != 0)
            data[loc[size_t(j)] - m_pad] ^= m_alpha[modnn(m_index[num1] + m_index[num2] + NN - m_index[den])];
    }
    return count;
}

} // namespace sdrint::decode
