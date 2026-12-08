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

#pragma once

#include <cmath>
#include <array>
#include <bit>
#include <cstdint>
#include <limits>

namespace myfastmath
{
    constexpr int Log2PrecisionLevel = 14;
    constexpr int Log2TableSize = 1 << Log2PrecisionLevel;

    template<typename T>
    class Log2 final {};

    template<>
    class Log2<float> final
    {
    protected:
        std::array<float, Log2TableSize> log_table;
    public:
        Log2()
        {
            for (int i = 0; i < Log2TableSize; i++) {
                log_table[i] = std::log2(1 + static_cast<float>(i) / Log2TableSize);
            }
        }

        float log2(float x) const { // x>0
            static_assert(sizeof(float) == sizeof(std::uint32_t));
            static_assert(std::numeric_limits<float>::is_iec559,
                          "FastLog2 requires IEEE-754 binary32 floats");
            if (!(x > 0.0f))
                return std::numeric_limits<float>::quiet_NaN();

            const auto bits = std::bit_cast<std::uint32_t>(x);
            const int exp = static_cast<int>(bits >> 23) - 0x7f;
            const int mantissa = static_cast<int>((bits >> (23 - Log2PrecisionLevel)) & (Log2TableSize - 1));
            return static_cast<float>(exp) + log_table[mantissa];
        }
    };

    template<>
    class Log2<double> final
    {
    protected:
        std::array<double, Log2TableSize> log_table;
    public:
        Log2()
        {
            for (int i = 0; i < Log2TableSize; i++) {
                log_table[i] = std::log2(1 + static_cast<double>(i) / Log2TableSize);
            }
        }

        double log2(double x) const { // x>0
            static_assert(sizeof(double) == sizeof(std::uint64_t));
            static_assert(std::numeric_limits<double>::is_iec559,
                          "FastLog2 requires IEEE-754 binary64 doubles");
            if (!(x > 0.0))
                return std::numeric_limits<double>::quiet_NaN();

            const auto bits = std::bit_cast<std::uint64_t>(x);
            const int exp = static_cast<int>(bits >> 52) - 0x3ff;
            const int mantissa = static_cast<int>((bits >> (52 - Log2PrecisionLevel)) & (Log2TableSize - 1));
            return static_cast<double>(exp) + log_table[mantissa];
        }
    };
}