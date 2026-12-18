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
#include "system.hpp"

namespace substrings
{

    constexpr auto MAX_ENT = 3.5f;
    constexpr auto MIN_ENT = 2.5f;
    constexpr auto MATCH_RATIO = 0.8;
    constexpr auto TRUNC_EVERY = 8u;
    // Memory budgets. The default target is about 2/3 of physical RAM: one
    // third for the live per-chunk key maps, one third for the merged key map,
    // and the rest for buffers, the result pool and allocator overhead.
    constexpr auto WORK_MEM_DIV = 3u;
    constexpr auto KEYS_MEM_DIV = 3u;

    // Conservative working-set costs per live entry, including the extra
    // bucket array that exists during a flat-table resize. A flat hash map
    // stores (sizeof(value_type) + 1) bytes per slot and keeps 0.4375..0.875
    // slots occupied, so the raw cost is 28.6..57.1 bytes for a 24-byte
    // string_view key and 46.9..93.7 bytes for a 40-byte std::string key.
    // The resize peak adds half of a fresh bucket array. 64/128 leave room for
    // allocator fragmentation and the string heap.
    constexpr auto KEY_COST = 64u;
    constexpr auto RKEY_COST = 128u;
    constexpr auto DFLT_SCALE = 8u;

    // Default reader count on non-rotational media: half of the physical cores,
    // with a practical ceiling because NVMe showed no gain beyond 4-8 readers.
    // Rotational media always gets a single reader.
    constexpr auto IO_STREAM_CAP_MAX = 8u;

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
    // x1 (16 workers on this 16-thread CPU) won 8 of 12 cold groups and was
    // best or within noise in the warm sweep; x2 only helped rotational media
    // by about 1%. It also halves the peak chunk-key memory.
    constexpr auto DFLT_THREADS_MULT = 1u;
#endif

    // Parallel is best for SSD/NVMe: chunks are read by several independent
    // readers. Sequential is best for HDD and for disks whose type cannot be
    // detected: one reader reads chunks in file order and workers consume a
    // bounded prefetch queue. Auto picks parallel for non-rotational media and
    // sequential for rotational or unknown media.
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
        // 0 means the policy default: up to io_stream_cap() readers on
        // non-rotational media, a single reader on rotational or unknown media.
        unsigned io_streams = 0;
    };
#endif

    // The worker count process_c() falls back to when the caller passes 0:
    // performance-core logical processors (x1) scaled by DFLT_THREADS_MULT.
    // Exposed so that benchmarks and tests report it instead of recomputing it.
    unsigned default_procs_count();

    // Default cap for independent input streams on non-rotational media:
    // max(1, physical_cores / 2), limited to IO_STREAM_CAP_MAX.
    unsigned io_stream_cap();

    using Data = std::string;
    using DataView = std::string_view;
    using Keys = phmap::flat_hash_map<DataView, std::size_t>;
    using WorkEl = std::pair<DataView, std::size_t>;
    using ResultEl = std::pair<Data, std::size_t>;
    using Result = std::vector<ResultEl>;
    using ReducedKeys = phmap::flat_hash_map<Data, std::size_t>;

    // Per-chunk counters. process() fills them while scanning; process_c()
    // sums them over all chunks.
    struct ScanStats
    {
        std::size_t starts = 0;
        std::size_t probes = 0;
        std::size_t entropy_rejected = 0;
        std::size_t ascii_rejected = 0;
        std::size_t keys = 0;
        std::size_t occurrences = 0;

        void add(const ScanStats& other)
        {
            starts += other.starts;
            probes += other.probes;
            entropy_rejected += other.entropy_rejected;
            ascii_rejected += other.ascii_rejected;
            keys += other.keys;
            occurrences += other.occurrences;
        }
    };

    // Fate of the merged key map. dropped_keys counts key-chunk pairs removed
    // by the per-chunk frequency filter, so one key can be counted once per
    // chunk in which it occurred.
    struct MergeStats
    {
        std::size_t dropped_keys = 0;
        std::size_t peak_keys = 0;
        std::size_t before_prune_keys = 0;
        std::size_t pruned_keys = 0;
        std::size_t truncations = 0;
        std::size_t truncated_keys = 0;
        std::size_t final_keys = 0;
    };

    // Fate of the candidate pool consumed by top_c().
    struct TopStats
    {
        std::size_t pool = 0;
        std::size_t examined = 0;
        std::size_t accepted = 0;
        std::size_t suppressed = 0;
    };

    struct RunStats
    {
        ScanStats scan;
        MergeStats merge;
        TopStats top;
        std::size_t file_size = 0;
        std::size_t chunks = 0;
        // Busy time summed over reader threads and worker threads. The two
        // overlap, so neither is a wall-clock share of calculation_ms.
        double read_ms = 0.0;
        double process_ms = 0.0;
        double calculation_ms = 0.0;
    };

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
        ScanStats process_file(const std::string& path, bool ascii = false, bool filter = true);
        ScanStats process(DataView data, bool ascii = false, bool filter = true,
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
    public:
        // Everything process_c() resolves before it starts: chunk layout,
        // worker/stream counts, I/O policy and memory budgets. main() prints it
        // before the scan so the user sees the effective settings, not only the
        // command line.
        struct Plan
        {
            std::size_t file_size = 0;
            unsigned chunk_pool = 0;
            std::size_t chunks = 0;
            std::size_t chunk_bytes = 0;
            std::size_t tail_bytes = 0;
            unsigned workers = 0;
            unsigned streams = 0;
            unsigned queue_limit = 0;
            IoPolicy requested_policy = IoPolicy::Auto;
            IoPolicy io_policy = IoPolicy::Auto;
            DeviceType device = DeviceType::Unknown;
            std::size_t ram_size = 0;
            std::size_t chunk_budget = 0;
            std::size_t merged_budget = 0;
            std::size_t truncate_threshold = 0;
            unsigned drop_volume = 0;
            bool drop_forced_off = false;
            bool exact = false;
        };

        SubstringsConcurrent(std::size_t minl, std::size_t maxl, unsigned to_skip, unsigned drop_volume, std::size_t amount, bool exact = false);
        virtual ~SubstringsConcurrent();
        Plan make_plan(const std::string& path, std::size_t scale = 1,
                       unsigned procs_count = 0, IoPolicy io_policy = IoPolicy::Auto);
        void process_c(const std::string& path, bool ascii = false, bool filter = true, std::size_t scale = 1, unsigned procs_count = 0, IoPolicy io_policy = IoPolicy::Auto);
        void process_c(const std::string& path, bool ascii, bool filter, const Plan& plan);
#if defined(SUBSTRINGS_THREAD_SPLIT)
        // Bench-only entry point: CPU worker count and input stream count are
        // requested independently. io_streams = 0 keeps the policy default.
        void process_c(const std::string& path, bool ascii, bool filter, std::size_t scale, const ThreadPlan& plan, IoPolicy io_policy = IoPolicy::Auto);
#endif
        generator_ns::generator<ResultEl> top_c();
        const RunStats& stats() const
        {
            return run_stats;
        }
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
        RunStats run_stats;

        Plan make_plan_impl(const std::string& path, std::size_t scale, unsigned procs_count,
                            unsigned io_streams, IoPolicy io_policy);
        void process_c_impl(const std::string& path, bool ascii, bool filter, const Plan& plan);
        size_t calc_reserve() const
        {
            return Substrings::calc_reserve(amount);
        }
        void accumulate(ReducedKeys& rkeys, MergeStats& merge);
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
