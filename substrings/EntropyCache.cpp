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

#include <array>
#include <limits>
#include "EntropyCache.hpp"

using namespace std;
using namespace substrings;

constexpr auto RESTORE_PER = 1000;

myfastmath::Log2<float> fastlog2;

EntropyCache::EntropyCache(bool exact_)
{
    // Kept for source compatibility; both modes use the per-length states.
    (void)exact_;
}

EntropyCache::~EntropyCache() = default;

float EntropyCache::estimate(DataView data, size_t start, unsigned length)
{
    const size_t len = static_cast<size_t>(length);
    if (len == 0)
        return 0.0f;

    // Hot path: the inline legacy state is used for repeated windows of the
    // same length. This is the old single-state fast path, without a vector
    // lookup or an out-of-line helper call per window.
    if (legacy_valid &&
        legacy.length == len &&
        legacy.start != numeric_limits<size_t>::max() &&
        start == legacy.start + 1)
    {
        State& state = legacy;
        const bool need_save = state.counter % RESTORE_PER == 0;
        ++state.counter;

        if (!need_save) {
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

            auto& in = state.freqs[static_cast<uint8_t>(data.back())];
            if (in.freq > 0)
                state.entropy += in.entropy;
            in.freq++;
            in.entropy = calculate(in.freq, len);
            state.entropy -= in.entropy;

            state.chr = static_cast<uint8_t>(data[0]);
            state.start = start;
        }
        else {
            state.entropy = shannon_entropy_save(data, state);
            state.start = start;
            state.length = len;
            state.chr = data.empty() ? 0 : static_cast<uint8_t>(data[0]);
        }

        last_len = len;
        return state.entropy;
    }

    // Cold path: first window of a run, a length change, or a skipped start.
    // Per-length states let alternating lengths slide instead of recomputing.
    if (states.size() <= len)
        states.resize(len + 1);
    State& state = states[len];

    const bool need_save = state.counter % RESTORE_PER == 0;
    const bool can_slide =
        !need_save &&
        state.length == len &&
        state.start != numeric_limits<size_t>::max() &&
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

        auto& in = state.freqs[static_cast<uint8_t>(data.back())];
        if (in.freq > 0)
            state.entropy += in.entropy;
        in.freq++;
        in.entropy = calculate(in.freq, len);
        state.entropy -= in.entropy;

        state.chr = static_cast<uint8_t>(data[0]);
        state.start = start;
    }
    else {
        ++state.counter;
        state.entropy = shannon_entropy_save(data, state);
        state.start = start;
        state.length = len;
        state.chr = data.empty() ? 0 : static_cast<uint8_t>(data[0]);
    }

    if (len == last_len) {
        legacy = state;
        legacy_valid = true;
    }
    else {
        legacy_valid = false;
    }
    last_len = len;
    return state.entropy;
}

float EntropyCache::shannon_entropy(DataView data)
{
    float ent = 0.0;
    array<unsigned, 256> lfreqs{};

    if (data.length() < 2) [[unlikely]]
        return ent;
    auto size = static_cast<float>(data.length());
    for (uint8_t c : data) [[likely]]
        lfreqs[c]++;
    for (unsigned i : lfreqs)
    {
        if (i != 0) [[unlikely]]
            ent -= calculate(i, size);
    }
    return ent;
}

float EntropyCache::shannon_entropy_save(DataView data, State& state)
{
    float ent = 0.0;
    state.freqs = {};
    state.chr = 0;

    if (data.empty()) [[unlikely]]
        return ent;

    state.chr = static_cast<uint8_t>(data[0]);
    if (data.length() < 2) [[unlikely]]
        return ent;

    auto size = static_cast<float>(data.length());
    for (uint8_t c : data) [[likely]]
        state.freqs[c].freq++;
    for (unsigned i = 0; i < state.freqs.size(); ++i)
    {
        auto& tfrq = state.freqs[i];
        if (tfrq.freq != 0) [[unlikely]] {
            tfrq.entropy = calculate(tfrq.freq, size);
            ent -= tfrq.entropy;
        }
    }
    return ent;
}
