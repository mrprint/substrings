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

#include <string>
#include <vector>
#include <string_view>
#include <ranges>
#include <algorithm>
#include <filesystem>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>

#if defined(_MSC_BUILD)
#include <experimental/generator>
namespace generator_ns = std::experimental;
#else
#include <generator>
namespace generator_ns = std;
#endif

#include <phmap.h>

namespace substrings
{

    constexpr auto MAX_ENT = 3.5f;
    constexpr auto MIN_ENT = 2.5f;
    constexpr auto MATCH_RATIO = 0.8;
    constexpr auto TRUNC_EVERY = 8u;
    constexpr auto WORK_MEM_DIV = 3u;
    constexpr auto KEYS_MEM_DIV = 5u;
    constexpr auto DFLT_SCALE = 8u;
    constexpr auto IO_PARALLEL_THRESHOLD = 1u << 20;

    // Parallel is best for SSD/NVMe: each worker reads its own contiguous range.
    // Sequential is best for HDD: one reader reads chunks in file order and workers
    // consume a bounded prefetch queue. Auto uses the chunk size as the heuristic.
    enum class IoPolicy {
        Auto,
        Parallel,
        Sequential
    };

    using Data = std::string;
    using DataView = std::string_view;
    using Keys = phmap::flat_hash_map<DataView, std::size_t>;
    using WorkEl = std::pair<DataView, std::size_t>;
    using ResultEl = std::pair<Data, std::size_t>;
    using Result = std::vector<ResultEl>;
    using ReducedKeys = phmap::flat_hash_map<Data, std::size_t>;

    class Substrings
    {
    protected:
        Data sdata;
        Keys keys;
        Result result;
        std::size_t minl, maxl;
        unsigned to_skip;
        bool exact;
    public:
        Substrings(std::size_t minl, std::size_t maxl, unsigned to_skip, bool exact = false);
        virtual ~Substrings();
        void process_file(const std::string& path, bool ascii = false, bool filter = true);
        void process(DataView data, bool ascii = false, bool filter = true,
                     std::size_t start_limit = std::numeric_limits<std::size_t>::max());
        auto top(std::size_t amount)
        {
            top_w(result, keys, amount);
            const std::size_t n = std::min(amount, result.size());
            return std::ranges::subrange(result.begin(), result.begin() + n); // for removing
        }
    protected:
        static bool is_ascii(DataView data)
        {
            return !std::ranges::any_of(data, [](std::uint8_t c) {return c > 127; });
        }
        size_t calc_reserve(std::size_t amount) const
        {
            if (amount == 0 || to_skip == 0)
                return 0;
            return amount * maxl * (maxl - minl + 1) / to_skip;
        }
        void top_w(auto& result, const auto& keys, std::size_t amount)
        {
            result.resize(std::min(keys.size(), calc_reserve(amount)));
            partial_sort_copy(
                keys.begin(), keys.end(), result.begin(), result.end(),
                [](auto& l, auto& r) { return (l.second == r.second) ? l.first > r.first : l.second > r.second; }
            );
        }
    };

    class SubstringsConcurrent: public Substrings {
    protected:
        struct Estimations {
            std::size_t psize, dv, md;
            unsigned pool_size;
        };

        ReducedKeys rkeys;
        std::size_t ram_size;
        std::size_t amount;
        unsigned drop_volume;
        unsigned trunc_cnt;
    public:
        SubstringsConcurrent(std::size_t minl, std::size_t maxl, unsigned to_skip, unsigned drop_volume, std::size_t amount, bool exact = false);
        virtual ~SubstringsConcurrent();
        void process_c(const std::string& path, bool ascii = false, bool filter = true, std::size_t scale = 1, unsigned procs_count = 0, IoPolicy io_policy = IoPolicy::Auto);
        generator_ns::generator<ResultEl> top_c();
    protected:
        size_t calc_reserve() const
        {
            return Substrings::calc_reserve(amount);
        }
        void accumulate(ReducedKeys& rkeys);
        void prune();
        Estimations tune_on_size(const std::string& path, unsigned pool_size, unsigned scale);
        void truncate();
        // Returns (index, {start, end}) pairs. Each chunk owns the start positions
        // [start, next_start) and contains full windows for them, so adjacent chunks
        // overlap in data but never in counted windows.
        static auto slice(const Estimations estm, std::size_t maxl)
        {
            const std::size_t fsize = estm.psize * estm.dv + estm.md;
            return std::views::iota(static_cast<std::size_t>(0), estm.psize)
                | std::views::transform(
                    [=](std::size_t i)
                    {
                        const std::size_t block_start = i * estm.dv;
                        const std::size_t start = (i == 0) ? 0 : block_start - std::min(maxl, block_start);
                        const std::size_t end = (i + 1 == estm.psize) ? fsize : block_start + estm.dv;
                        return std::pair<std::size_t, std::pair<std::size_t, std::size_t>>{i, {start, end}};
                    });
        }
    };

}
