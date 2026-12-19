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

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>
#include "Substrings.hpp"
#include "FastLog2.hpp"

#if defined(_MSC_VER)
#define SUBSTRINGS_FORCEINLINE __forceinline
#elif defined(__GNUC__) || defined(__clang__)
#define SUBSTRINGS_FORCEINLINE inline __attribute__((always_inline))
#else
#define SUBSTRINGS_FORCEINLINE inline
#endif

extern myfastmath::Log2<float> fastlog2;

class EntropyCache final
{
protected:

    static constexpr std::size_t RESTORE_PER = 1000;

    struct Item {
        float entropy = 0.0f;
        unsigned freq = 0;
    };

    // One rolling state per window length. Fast mode starts with the
    // historical single state and only switches to per-length states when the
    // window length actually changes; exact mode uses per-length states from
    // the start.
    struct State {
        std::array<Item, 256> freqs{};
        float entropy = 0.0f;
        std::size_t start = std::numeric_limits<std::size_t>::max();
        std::size_t length = 0;
        std::size_t counter = 0;
        std::uint8_t chr = 0;
    };

    bool use_states = false;
    State legacy;
    std::vector<State> states;

public:
    explicit EntropyCache(bool exact = false);
    ~EntropyCache();
    float estimate(substrings::DataView data, std::size_t start, unsigned length);
protected:
    float estimate_single(substrings::DataView data, std::size_t start, std::size_t len);
    float estimate_multi(substrings::DataView data, std::size_t start, std::size_t len);
    float shannon_entropy(substrings::DataView data);
    float shannon_entropy_save(substrings::DataView data, State& state);
    float calculate(std::size_t freq, auto length) {
        float frq = freq / static_cast<float>(length);
        return frq * fastlog2.log2(frq); // std::log(frq) / std::log(2.0) // std::log2 is too slow
    }
};

SUBSTRINGS_FORCEINLINE float EntropyCache::estimate(substrings::DataView data, std::size_t start, unsigned length)
{
    const std::size_t len = static_cast<std::size_t>(length);
    if (len == 0)
        return 0.0f;

    if (!use_states)
        return estimate_single(data, start, len);
    return estimate_multi(data, start, len);
}

SUBSTRINGS_FORCEINLINE float EntropyCache::estimate_single(substrings::DataView data, std::size_t start, std::size_t len)
{
    State& state = legacy;
    const bool need_save = state.counter % RESTORE_PER == 0;
    const bool can_slide =
        !need_save &&
        state.length == len &&
        state.start != std::numeric_limits<std::size_t>::max() &&
        start == state.start + 1 &&
        data.size() >= 2;

    if (can_slide) {
        ++state.counter;

        auto& out = state.freqs[state.chr];
        if (out.freq > 0) {
            state.entropy += out.entropy;
            out.freq--;
            if (out.freq > 0) {
                out.entropy = calculate(out.freq, len);
                state.entropy -= out.entropy;
            }
            else {
                out.entropy = 0.0f;
            }
        }

        auto& in = state.freqs[static_cast<std::uint8_t>(data.back())];
        if (in.freq > 0)
            state.entropy += in.entropy;
        in.freq++;
        in.entropy = calculate(in.freq, len);
        state.entropy -= in.entropy;

        state.chr = static_cast<std::uint8_t>(data[0]);
        state.start = start;
        return state.entropy;
    }

    if (state.length == len) {
        // Same length but a skipped start: recompute in place.
        ++state.counter;
        state.entropy = shannon_entropy_save(data, state);
        state.start = start;
        return state.entropy;
    }

    if (state.length == 0) {
        // First window of the scan.
        ++state.counter;
        state.entropy = shannon_entropy_save(data, state);
        state.length = len;
        state.start = start;
        return state.entropy;
    }

    // Length change: migrate the current state and switch to per-length
    // states for the rest of the scan.
    use_states = true;
    const std::size_t old_len = state.length;
    const std::size_t new_size = std::max(old_len, len) + 1;
    if (states.size() < new_size)
        states.resize(new_size);
    states[old_len] = state;
    return estimate_multi(data, start, len);
}

#undef SUBSTRINGS_FORCEINLINE
