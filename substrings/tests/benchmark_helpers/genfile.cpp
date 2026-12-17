// The MIT License (MIT)
//
// Copyright (c) 2023 github.com/mrprint
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

// Deterministic benchmark-file generator.
// usage: genfile <path> <bytes> <uniform8|random> [seed]
#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>

namespace
{
std::uint64_t next(std::uint64_t& s)
{
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return s;
}
}

int main(int argc, char* argv[])
{
    if (argc < 4 || argc > 5)
    {
        std::cerr << "usage: genfile <path> <bytes> <uniform8|random> [seed]\n";
        return 2;
    }

    const std::string path = argv[1];
    const std::uint64_t bytes = std::stoull(argv[2]);
    const std::string pattern = argv[3];
    std::uint64_t seed = (argc == 5) ? std::stoull(argv[4]) : 0x9e3779b97f4a7c15ull;

    if (pattern != "uniform8" && pattern != "random")
    {
        std::cerr << "pattern must be uniform8 or random\n";
        return 2;
    }

    std::ofstream out(path, std::ios::binary);
    if (!out)
    {
        std::cerr << "cannot open " << path << "\n";
        return 1;
    }

    constexpr std::size_t blockSize = 1u << 20;
    std::string block(blockSize, '\0');
    std::uint64_t left = bytes;

    while (left)
    {
        const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(left, blockSize));
        for (std::size_t i = 0; i < n; ++i)
        {
            if (pattern == "uniform8")
                block[i] = static_cast<char>(next(seed) & 7);
            else
                block[i] = static_cast<char>(next(seed) & 0xff);
        }
        out.write(block.data(), static_cast<std::streamsize>(n));
        left -= n;
    }

    std::cout << path << " " << bytes << " " << pattern << "\n";
    return 0;
}
