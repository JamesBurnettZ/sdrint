// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Compiles SCL sources the way sdrint does, and fails if one does not
// compile or is not a valid AMBE+2 decoder. Run by the build on codecs/*.scl.
#include "ambe2.h"

#include <fstream>
#include <iostream>
#include <sstream>

int main(int argc, char** argv)
{
    int bad = 0;
    for (int i = 1; i < argc; ++i) {
        std::ifstream f(argv[i], std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        std::string error, version;
        if (!f || !sdrint::codec::installAmbe2(ss.str(), &error, &version)) {
            std::cerr << argv[i] << ": " << (f ? error : "cannot be read") << "\n";
            ++bad;
        }
    }
    return bad ? 1 : 0;
}
