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

    // Upper bound on the independent input streams the default layout opens on
    // non-rotational media. More readers showed no gain on NVMe; rotational
    // media always gets a single reader.
    constexpr auto IO_STREAM_CAP = 8u;

    // Chunk count per performance-core logical processor. The chunk layout is
    // fixed by the machine and the RAM budget, never by the requested worker
    // count: otherwise the per-chunk frequency filter in accumulate() would
    // make the reported key set depend on how many threads ran.
    constexpr auto DFLT_CHUNKS_PER_CORE = 2u;

    // The worker count process_c() uses when the caller passes 0, as a multiple
    // of the performance-core logical processor count (x1). The thread_matrix
    // benchmark in tests/ measures x1 against x2, and a tuned value can be
    // compiled in with -DSUBSTRINGS_THREADS_MULT=<n> instead of editing this.
#ifdef SUBSTRINGS_THREADS_MULT
    constexpr auto DFLT_THREADS_MULT = SUBSTRINGS_THREADS_MULT;
#else
    constexpr auto DFLT_THREADS_MULT = 2u;
#endif

    // Parallel is best for SSD/NVMe: each worker reads its own contiguous range.
    // Sequential is best for HDD: one reader reads chunks in file order and workers
    // consume a bounded prefetch queue. Auto uses the chunk size as the heuristic.
    enum class IoPolicy {
        Auto,
        Parallel,
        Sequential
    };

    // Experimental: request the CPU worker count and the number of independent
    // input streams separately. Visible only in builds that define
    // SUBSTRINGS_THREAD_SPLIT (the benchmark target does by default), so the
    // release executable keeps the original single-count API.
#if defined(SUBSTRINGS_THREAD_SPLIT)
    struct ThreadPlan {
        // 0 means the library default: perf_logical_cores() * DFLT_THREADS_MULT.
        unsigned workers = 0;
        // 0 means the policy default: one stream per worker up to IO_STREAM_CAP
        // on non-rotational media, a single reader on rotational media.
        unsigned io_streams = 0;
    };
#endif

    // The worker count process_c() falls back to when the caller passes 0:
    // performance-core logical processors (x1) scaled by DFLT_THREADS_MULT.
    // Exposed so that benchmarks and tests report it instead of recomputing it.
    unsigned default_procs_count();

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
#if defined(SUBSTRINGS_THREAD_SPLIT)
        // Bench-only entry point: CPU worker count and input stream count are
        // requested independently. io_streams = 0 keeps the policy default.
        void process_c(const std::string& path, bool ascii, bool filter, std::size_t scale, const ThreadPlan& plan, IoPolicy io_policy = IoPolicy::Auto);
#endif
        generator_ns::generator<ResultEl> top_c();
    protected:
        void process_c_impl(const std::string& path, bool ascii, bool filter, std::size_t scale,
                            unsigned procs_count, unsigned io_streams, IoPolicy io_policy);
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
