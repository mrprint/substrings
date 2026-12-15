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

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <mutex>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>
#endif

#include "Substrings.hpp"
#include "EntropyCache.hpp"
#include "Matcher.hpp"
#include "FastLog2.hpp"
#include "system.hpp"

namespace
{
    using namespace substrings;

    struct Options
    {
        std::string mode = "all";
        std::string file;
        std::size_t minl = 6;
        std::size_t maxl = 10;
        unsigned skip = 3;
        std::size_t top = 100;
        unsigned drop = 1;
        std::size_t scale = 1;
        int repeats = 3;
        bool ascii = false;
        bool filter = true;
        bool quiet = false;

        std::string io_variant = "whole";
        std::string io_pattern = "striped";
        std::size_t slice = 1048576;
        unsigned threads = 0;
        std::string cache = "warm";
        double thread_factor = 2.0;
        IoPolicy io_policy = IoPolicy::Auto;
        // Comma separated lists for the --mode thread_matrix sweep.
        std::string workers_list;
        std::string streams_list;
        // Multiplier lists relative to perf_logical_cores(), which is x1. They
        // replace the absolute lists above when given, so the same sweep means
        // the same thing on a 16-thread and on a 32-thread CPU.
        std::string workers_mult;
        std::string streams_mult;
    };

    struct Stats
    {
        double min_ms = 0.0;
        double median_ms = 0.0;
        double max_ms = 0.0;
        double mean_ms = 0.0;
    };

    double elapsed_ms(
        const std::chrono::high_resolution_clock::time_point& start,
        const std::chrono::high_resolution_clock::time_point& end)
    {
        return std::chrono::duration<double, std::milli>(end - start).count();
    }

    Stats summarize(std::vector<double> times)
    {
        Stats stats;
        if (times.empty())
            return stats;

        std::sort(times.begin(), times.end());
        stats.min_ms = times.front();
        stats.max_ms = times.back();

        double total = 0.0;
        for (double value : times)
            total += value;
        stats.mean_ms = total / static_cast<double>(times.size());

        const auto middle = times.size() / 2;
        if (times.size() % 2 == 0)
            stats.median_ms = (times[middle - 1] + times[middle]) / 2.0;
        else
            stats.median_ms = times[middle];

        return stats;
    }

    template <class Fn>
    Stats measure(int repeats, Fn fn)
    {
        std::vector<double> times;
        times.reserve(static_cast<std::size_t>(std::max(repeats, 1)));

        for (int i = 0; i < repeats; ++i)
        {
            const auto start = std::chrono::high_resolution_clock::now();
            fn();
            const auto end = std::chrono::high_resolution_clock::now();
            times.push_back(elapsed_ms(start, end));
        }

        return summarize(times);
    }

    std::string read_file(const std::string& path)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
            throw std::runtime_error("cannot open " + path);

        return std::string(
            std::istreambuf_iterator<char>(file),
            std::istreambuf_iterator<char>());
    }

    void print_row(
        const std::string& name,
        std::size_t n,
        const Stats& stats,
        std::size_t extra = 0)
    {
        std::cout << std::fixed << std::setprecision(3)
                  << name
                  << " n=" << n
                  << " min_ms=" << stats.min_ms
                  << " median_ms=" << stats.median_ms
                  << " max_ms=" << stats.max_ms
                  << " mean_ms=" << stats.mean_ms;
        if (extra != 0)
            std::cout << " extra=" << extra;
        std::cout << '\n';
    }

    struct BenchSubstrings : Substrings
    {
        using Substrings::Substrings;

        const Keys& all_keys() const
        {
            return this->keys;
        }

        std::size_t key_count() const
        {
            return this->keys.size();
        }

        std::size_t reserve_for(std::size_t amount) const
        {
            return this->calc_reserve(amount);
        }

        void reserve_keys(std::size_t amount)
        {
            this->keys.reserve(amount);
        }

        static bool ascii_ok(DataView data)
        {
            return is_ascii(data);
        }

        Result sorted(std::size_t amount)
        {
            Result result;
            top_w(result, this->keys, amount);
            return result;
        }
    };

    struct BenchConcurrent : SubstringsConcurrent
    {
        using SubstringsConcurrent::SubstringsConcurrent;

        std::size_t reduced_size() const
        {
            return this->rkeys.size();
        }

        // The chunk pool is fixed by the machine, exactly as process_c() builds
        // it: perf_logical_cores() * DFLT_CHUNKS_PER_CORE. It must not follow
        // the requested worker count, otherwise the reported chunks and the
        // effective worker/stream counts diverge from the real run.
        static unsigned chunk_pool()
        {
            return std::max(1u, perf_logical_cores() * DFLT_CHUNKS_PER_CORE);
        }

        unsigned effective_pool(
            const std::string& path,
            unsigned procs_count,
            std::size_t scale)
        {
            const auto est = tune_on_size(
                path,
                chunk_pool(),
                static_cast<unsigned>(scale));
            return std::min(procs_count, static_cast<unsigned>(est.psize));
        }

        struct Plan
        {
            unsigned pool;
            std::size_t chunks;
        };

        // Resolves the worker pool and the chunk count that process_c() will use
        // for a given worker count. The stream count does not affect the plan.
        Plan effective_plan(
            const std::string& path,
            unsigned procs_count,
            std::size_t scale)
        {
            const auto est = tune_on_size(
                path,
                chunk_pool(),
                static_cast<unsigned>(scale));
            const unsigned pool =
                std::min(procs_count, static_cast<unsigned>(est.psize));
            return { pool, est.psize };
        }
    };

    void bench_log2(const Options& options)
    {
        constexpr std::size_t count = 1000000;
        std::vector<float> values(count);

        std::mt19937 rng(12345);
        std::uniform_real_distribution<float> distribution(0.001f, 1000000.0f);
        for (float& value : values)
            value = distribution(rng);

        myfastmath::Log2<float> fastlog2;

        const Stats fast_stats = measure(options.repeats, [&] {
            double total = 0.0;
            for (float value : values)
                total += fastlog2.log2(value);
            volatile double sink = total;
            (void)sink;
        });

        const Stats std_stats = measure(options.repeats, [&] {
            double total = 0.0;
            for (float value : values)
                total += std::log2(static_cast<double>(value));
            volatile double sink = total;
            (void)sink;
        });

        print_row("fast_log2", count, fast_stats);
        print_row("std_log2", count, std_stats);
    }

    void bench_entropy(const std::string& data, const Options& options)
    {
        if (data.empty())
            return;

        const std::size_t length = std::min(options.maxl, data.size());
        if (length == 0)
            return;

        const std::size_t windows = data.size() - length + 1;

        const Stats stats = measure(options.repeats, [&] {
            EntropyCache cache;
            for (std::size_t start = 0; start + length <= data.size(); ++start)
            {
                cache.estimate(
                    std::string_view(data).substr(start, length),
                    start,
                    static_cast<unsigned>(length));
            }
        });

        print_row("entropy_sequential", windows, stats);
    }

    void bench_process(const std::string& data, const Options& options)
    {
        BenchSubstrings subs(options.minl, options.maxl, options.skip);

        const Stats stats = measure(options.repeats, [&] {
            subs.process(data, options.ascii, options.filter);
        });

        print_row("process", data.size(), stats, subs.all_keys().size());
    }

    void bench_top(const std::string& data, const Options& options)
    {
        BenchSubstrings subs(options.minl, options.maxl, options.skip);
        subs.process(data, options.ascii, options.filter);

        const Stats stats = measure(options.repeats, [&] {
            const auto result = subs.sorted(options.top);
            volatile std::size_t sink = result.size();
            (void)sink;
        });

        print_row("top", subs.all_keys().size(), stats, options.top);
    }

    void bench_matcher(const std::string& data, const Options& options)
    {
        BenchSubstrings subs(options.minl, options.maxl, options.skip);
        subs.process(data, options.ascii, false);

        const auto result = subs.sorted(options.top);

        const Stats stats = measure(options.repeats, [&] {
            Matcher matcher(MATCH_RATIO);
            for (const auto& [key, value] : result)
            {
                const bool matched = matcher.get_close_matches(key);
                matcher.append(key);
                (void)matched;
                (void)value;
            }
        });

        print_row("matcher", result.size(), stats, options.top);
    }

    void bench_concurrent(const std::string& file, const Options& options)
    {
        std::ostringstream sink;
        std::streambuf* old_cerr = std::cerr.rdbuf();

        if (options.quiet)
            std::cerr.rdbuf(sink.rdbuf());

        const Stats stats = measure(options.repeats, [&] {
            SubstringsConcurrent subs(
                options.minl,
                options.maxl,
                options.skip,
                options.drop,
                options.top);
            subs.process_c(
                file,
                options.ascii,
                options.filter,
                static_cast<unsigned>(options.scale),
                0,
                options.io_policy);
        });

        if (options.quiet)
            std::cerr.rdbuf(old_cerr);

        print_row(
            "concurrent_process",
            static_cast<std::size_t>(std::filesystem::file_size(file)),
            stats);
    }

    void bench_concurrent_top(const std::string& file, const Options& options)
    {
        std::ostringstream sink;
        std::streambuf* old_cerr = std::cerr.rdbuf();

        if (options.quiet)
            std::cerr.rdbuf(sink.rdbuf());

        std::vector<double> process_times;
        std::vector<double> top_times;
        std::vector<double> total_times;
        process_times.reserve(static_cast<std::size_t>(options.repeats));
        top_times.reserve(static_cast<std::size_t>(options.repeats));
        total_times.reserve(static_cast<std::size_t>(options.repeats));

        const std::size_t file_size =
            static_cast<std::size_t>(std::filesystem::file_size(file));
        std::size_t result_count = 0;

        for (int i = 0; i < options.repeats; ++i)
        {
            SubstringsConcurrent subs(
                options.minl,
                options.maxl,
                options.skip,
                options.drop,
                options.top);

            const auto start = std::chrono::high_resolution_clock::now();
            subs.process_c(
                file,
                options.ascii,
                options.filter,
                static_cast<unsigned>(options.scale),
                0,
                options.io_policy);
            const auto processed = std::chrono::high_resolution_clock::now();

            std::size_t count = 0;
            for (const auto& item : subs.top_c())
            {
                ++count;
                (void)item;
            }
            const auto finished = std::chrono::high_resolution_clock::now();

            process_times.push_back(elapsed_ms(start, processed));
            top_times.push_back(elapsed_ms(processed, finished));
            total_times.push_back(elapsed_ms(start, finished));
            result_count = count;
        }

        if (options.quiet)
            std::cerr.rdbuf(old_cerr);

        const Stats process_stats = summarize(process_times);
        const Stats top_stats = summarize(top_times);
        const Stats total_stats = summarize(total_times);

        print_row("concurrent_process_c", file_size, process_stats);
        print_row("concurrent_top_c", file_size, top_stats, result_count);
        print_row("concurrent_end_to_end", file_size, total_stats, result_count);
    }

    void bench_io_policies(const std::string& file, const Options& options)
    {
        const std::size_t file_size =
            static_cast<std::size_t>(std::filesystem::file_size(file));

        const std::array<std::pair<IoPolicy, const char*>, 3> policies = {
            std::pair{IoPolicy::Auto, "auto"},
            std::pair{IoPolicy::Parallel, "parallel"},
            std::pair{IoPolicy::Sequential, "sequential"}
        };

        for (const auto& [policy, name] : policies)
        {
            std::ostringstream sink;
            std::streambuf* old_cerr = std::cerr.rdbuf();
            if (options.quiet)
                std::cerr.rdbuf(sink.rdbuf());

            const Stats stats = measure(options.repeats, [&] {
                SubstringsConcurrent subs(
                    options.minl,
                    options.maxl,
                    options.skip,
                    options.drop,
                    options.top);
                subs.process_c(
                    file,
                    options.ascii,
                    options.filter,
                    static_cast<unsigned>(options.scale),
                    0,
                    policy);
            });

            if (options.quiet)
                std::cerr.rdbuf(old_cerr);

            print_row(std::string("concurrent_io_") + name, file_size, stats);
        }
    }

    Result sorted_with_pool(const Keys& keys, std::size_t pool)
    {
        Result result;
        result.resize(std::min(keys.size(), pool));
        std::partial_sort_copy(
            keys.begin(), keys.end(), result.begin(), result.end(),
            [](const auto& l, const auto& r)
            {
                return (l.second == r.second) ? l.first > r.first : l.second > r.second;
            });
        return result;
    }

    void bench_reserve(const std::string& data, const Options& options)
    {
        BenchSubstrings probe(options.minl, options.maxl, options.skip);
        probe.process(data, options.ascii, options.filter);
        const std::size_t expected = probe.key_count();

        const Stats no_reserve = measure(options.repeats, [&] {
            BenchSubstrings subs(options.minl, options.maxl, options.skip);
            subs.process(data, options.ascii, options.filter);
            volatile std::size_t sink = subs.key_count();
            (void)sink;
        });

        const Stats reserved = measure(options.repeats, [&] {
            BenchSubstrings subs(options.minl, options.maxl, options.skip);
            subs.reserve_keys(expected);
            subs.process(data, options.ascii, options.filter);
            volatile std::size_t sink = subs.key_count();
            (void)sink;
        });

        print_row("process_no_reserve", data.size(), no_reserve, expected);
        print_row("process_reserve_expected", data.size(), reserved, expected);
    }

    void bench_pool(const std::string& data, const Options& options)
    {
        BenchSubstrings subs(options.minl, options.maxl, options.skip);
        subs.process(data, options.ascii, options.filter);

        const std::size_t key_count = subs.key_count();
        const std::size_t default_pool = subs.reserve_for(options.top);

        std::vector<std::size_t> pools = {
            options.top,
            default_pool / 2,
            default_pool,
            default_pool * 2,
            default_pool * 3
        };
        std::sort(pools.begin(), pools.end());
        pools.erase(std::unique(pools.begin(), pools.end()), pools.end());

        for (std::size_t pool : pools)
        {
            if (pool == 0)
                continue;

            const Stats top_stats = measure(options.repeats, [&] {
                const Result result = sorted_with_pool(subs.all_keys(), pool);
                volatile std::size_t sink = result.size();
                (void)sink;
            });
            print_row("top_pool_" + std::to_string(pool), key_count, top_stats, pool);

            const Result result = sorted_with_pool(subs.all_keys(), pool);
            const Stats matcher_stats = measure(options.repeats, [&] {
                Matcher matcher(MATCH_RATIO);
                for (const auto& [key, value] : result)
                {
                    const bool matched = matcher.get_close_matches(key);
                    matcher.append(key);
                    (void)matched;
                    (void)value;
                }
            });
            print_row("matcher_pool_" + std::to_string(pool), result.size(), matcher_stats, options.top);
        }
    }

    void bench_threads(const std::string& file, const Options& options)
    {
        // The factor is relative to x1 = performance-core logical processors,
        // not to hardware_concurrency(), so x2 means the same thing everywhere.
        const unsigned base = perf_logical_cores();
        const unsigned requested = std::max(
            1u,
            static_cast<unsigned>(base * options.thread_factor));

        const std::size_t file_size =
            static_cast<std::size_t>(std::filesystem::file_size(file));

        std::ostringstream sink;
        std::streambuf* old_cerr = std::cerr.rdbuf();
        if (options.quiet)
            std::cerr.rdbuf(sink.rdbuf());

        unsigned effective = 0;
        std::size_t reduced = 0;

        {
            BenchConcurrent probe(
                options.minl,
                options.maxl,
                options.skip,
                options.drop,
                options.top);
            effective = probe.effective_pool(
                file,
                requested,
                options.scale);
        }

        const Stats stats = measure(options.repeats, [&] {
            BenchConcurrent subs(
                options.minl,
                options.maxl,
                options.skip,
                options.drop,
                options.top);
            subs.process_c(
                file,
                options.ascii,
                options.filter,
                static_cast<unsigned>(options.scale),
                requested,
                options.io_policy);
            reduced = subs.reduced_size();
        });

        if (options.quiet)
            std::cerr.rdbuf(old_cerr);

        std::ostringstream label;
        label << "concurrent_threads_"
              << std::fixed << std::setprecision(1) << options.thread_factor
              << "x requested=" << requested
              << " base=" << base
              << " default_workers=" << default_procs_count()
              << " reduced=" << reduced;
        print_row(label.str(), file_size, stats, effective);
    }

    void bench_process_file(const std::string& file, const Options& options)
    {
        BenchSubstrings subs(options.minl, options.maxl, options.skip);
        const Stats stats = measure(options.repeats, [&] {
            subs.process_file(file, options.ascii, options.filter);
        });

        print_row(
            "process_file",
            static_cast<std::size_t>(std::filesystem::file_size(file)),
            stats,
            subs.key_count());
    }

    void bench_lengths(const std::string& data, const Options& options)
    {
        struct Combo
        {
            std::size_t minl;
            std::size_t maxl;
            unsigned skip;
        };

        const std::vector<Combo> combos = {
            {6, 10, 3},
            {6, 10, 2},
            {6, 10, 1},
            {4, 8, 2},
            {6, 9, 3},
            {10, 20, 5},
            {2, 10, 2}
        };

        for (const Combo& combo : combos)
        {
            BenchSubstrings subs(combo.minl, combo.maxl, combo.skip);
            const Stats stats = measure(options.repeats, [&] {
                subs.process(data, options.ascii, options.filter);
            });

            std::ostringstream label;
            label << "lengths_min" << combo.minl
                  << "_max" << combo.maxl
                  << "_skip" << combo.skip;
            print_row(label.str(), data.size(), stats, subs.key_count());
        }
    }

    void bench_entropy_variants(const std::string& data, const Options& options)
    {
        if (data.empty())
            return;

        const std::size_t length = std::min(options.maxl, data.size());
        if (length == 0)
            return;

        const std::size_t windows = data.size() - length + 1;

        const Stats sequential = measure(options.repeats, [&] {
            EntropyCache cache;
            for (std::size_t start = 0; start + length <= data.size(); ++start)
            {
                cache.estimate(
                    std::string_view(data).substr(start, length),
                    start,
                    static_cast<unsigned>(length));
            }
        });
        print_row("entropy_sequential_fixed", windows, sequential);

        std::mt19937 rng(12345);
        std::uniform_int_distribution<std::size_t> distribution(0, windows - 1);
        std::vector<std::size_t> random_starts(windows);
        for (std::size_t& start : random_starts)
            start = distribution(rng);

        const Stats random = measure(options.repeats, [&] {
            EntropyCache cache;
            for (std::size_t start : random_starts)
            {
                cache.estimate(
                    std::string_view(data).substr(start, length),
                    start,
                    static_cast<unsigned>(length));
            }
        });
        print_row("entropy_random_fixed", windows, random);

        const Stats reset = measure(options.repeats, [&] {
            EntropyCache cache;
            for (std::size_t i = 0; i < windows; ++i)
            {
                if (i % 1000 == 0)
                    cache = EntropyCache();
                cache.estimate(
                    std::string_view(data).substr(i, length),
                    i,
                    static_cast<unsigned>(length));
            }
        });
        print_row("entropy_reset_every_1000", windows, reset);

        std::size_t estimates = 0;
        const Stats changing = measure(options.repeats, [&] {
            EntropyCache cache;
            estimates = 0;
            const std::size_t span = options.maxl - options.minl + 1;

            for (std::size_t start = 0; start + options.minl <= data.size(); ++start)
            {
                std::size_t len = options.minl + (start % span);
                if (start + len > data.size())
                    len = data.size() - start;

                cache.estimate(
                    std::string_view(data).substr(start, len),
                    start,
                    static_cast<unsigned>(len));
                ++estimates;
            }
        });
        print_row("entropy_changing_length", estimates, changing);
    }

    void bench_ascii_filter(const std::string& data, const Options& options)
    {
        struct Variant
        {
            bool ascii;
            bool filter;
            const char* name;
        };

        const Variant variants[] = {
            {true, true, "ascii_filter"},
            {true, false, "ascii_only"},
            {false, true, "filter_only"},
            {false, false, "raw"}
        };

        for (const Variant& variant : variants)
        {
            BenchSubstrings subs(options.minl, options.maxl, options.skip);
            const Stats stats = measure(options.repeats, [&] {
                subs.process(data, variant.ascii, variant.filter);
            });
            print_row(variant.name, data.size(), stats, subs.key_count());
        }

        const Stats check_only = measure(options.repeats, [&] {
            std::size_t count = 0;
            for (std::size_t start = 0; start + options.maxl <= data.size(); ++start)
            {
                for (std::size_t length = options.minl; length <= options.maxl; ++length)
                {
                    if (length % options.skip != 0)
                        continue;

                    if (BenchSubstrings::ascii_ok(
                            std::string_view(data).substr(start, length)))
                        ++count;
                }
            }
            volatile std::size_t sink = count;
            (void)sink;
        });
        print_row("ascii_check_only", data.size(), check_only);

        const Stats entropy_only = measure(options.repeats, [&] {
            EntropyCache cache;
            for (std::size_t start = 0; start + options.maxl <= data.size(); ++start)
            {
                for (std::size_t length = options.minl; length <= options.maxl; ++length)
                {
                    if (length % options.skip != 0)
                        continue;

                    cache.estimate(
                        std::string_view(data).substr(start, length),
                        start,
                        static_cast<unsigned>(length));
                }
            }
        });
        print_row("entropy_filter_only", data.size(), entropy_only);
    }

    void bench_truncate(const std::string& file, const Options& options)
    {
        const std::size_t file_size =
            static_cast<std::size_t>(std::filesystem::file_size(file));
        const std::vector<unsigned> drops = {0, 1, 2, 4, 8};

        for (unsigned drop : drops)
        {
            std::vector<double> process_times;
            std::vector<double> top_times;
            std::size_t reduced = 0;
            std::size_t result_count = 0;

            std::ostringstream sink;
            std::streambuf* old_cerr = std::cerr.rdbuf();
            if (options.quiet)
                std::cerr.rdbuf(sink.rdbuf());

            for (int i = 0; i < options.repeats; ++i)
            {
                BenchConcurrent subs(
                    options.minl,
                    options.maxl,
                    options.skip,
                    drop,
                    options.top);

                const auto start = std::chrono::high_resolution_clock::now();
                subs.process_c(
                    file,
                    options.ascii,
                    options.filter,
                    static_cast<unsigned>(options.scale),
                    0,
                    options.io_policy);
                const auto processed = std::chrono::high_resolution_clock::now();

                reduced = subs.reduced_size();

                std::size_t count = 0;
                for (const auto& item : subs.top_c())
                {
                    ++count;
                    (void)item;
                }
                const auto finished = std::chrono::high_resolution_clock::now();

                process_times.push_back(elapsed_ms(start, processed));
                top_times.push_back(elapsed_ms(processed, finished));
                result_count = count;
            }

            if (options.quiet)
                std::cerr.rdbuf(old_cerr);

            const Stats process_stats = summarize(process_times);
            const Stats top_stats = summarize(top_times);

            std::ostringstream label;
            label << "concurrent_drop_" << drop << "_keys=" << reduced;
            print_row(label.str(), file_size, process_stats, reduced);
            print_row("top_c_drop_" + std::to_string(drop), reduced, top_stats, result_count);
        }
    }

    std::vector<unsigned> parse_count_list(const std::string& text)
    {
        std::vector<unsigned> values;
        std::istringstream stream(text);
        std::string item;
        while (std::getline(stream, item, ','))
        {
            const auto first = item.find_first_not_of(" \t");
            if (first == std::string::npos)
                continue;
            const auto last = item.find_last_not_of(" \t");
            item = item.substr(first, last - first + 1);
            values.push_back(static_cast<unsigned>(std::stoul(item)));
        }

        std::sort(values.begin(), values.end());
        values.erase(std::unique(values.begin(), values.end()), values.end());
        return values;
    }

    // "0.5,1,2" -> {0.5, 1.0, 2.0}, sorted and deduplicated.
    std::vector<double> parse_factor_list(const std::string& text)
    {
        std::vector<double> values;
        std::istringstream stream(text);
        std::string item;
        while (std::getline(stream, item, ','))
        {
            const auto first = item.find_first_not_of(" \t");
            if (first == std::string::npos)
                continue;
            const auto last = item.find_last_not_of(" \t");
            item = item.substr(first, last - first + 1);
            values.push_back(std::stod(item));
        }

        std::sort(values.begin(), values.end());
        values.erase(std::unique(values.begin(), values.end()), values.end());
        return values;
    }

    // Worker/stream counts requested by the given multipliers of x1. Rounding
    // can collapse two multipliers onto the same count, so the counts are
    // deduplicated and each one is measured once.
    std::vector<unsigned> counts_from_factors(
        const std::vector<double>& factors,
        unsigned base)
    {
        std::vector<unsigned> counts;
        for (double factor : factors)
        {
            const auto count = static_cast<unsigned>(
                std::llround(factor * static_cast<double>(base)));
            counts.push_back(count != 0 ? count : 1u);
        }

        std::sort(counts.begin(), counts.end());
        counts.erase(std::unique(counts.begin(), counts.end()), counts.end());
        return counts;
    }

    // A count written as a multiple of x1, for the wmult/smult fields.
    std::string format_factor(double factor)
    {
        std::ostringstream out;
        out << std::setprecision(3) << factor;
        return out.str();
    }

    // Defined below, next to the I/O benchmark helpers.
    void warm_file_cache(const std::string& path);
    void evict_file_cache(const std::string& path);

    // Sweeps the CPU worker count against the number of independent input
    // streams. Needs a benchmark build with SUBSTRINGS_THREAD_SPLIT.
    void bench_thread_matrix(const std::string& file, const Options& options)
    {
#if !defined(SUBSTRINGS_THREAD_SPLIT)
        (void)file;
        (void)options;
        throw std::runtime_error(
            "mode 'thread_matrix' needs a benchmark build with SUBSTRINGS_THREAD_SPLIT");
#else
        const std::size_t file_size =
            static_cast<std::size_t>(std::filesystem::file_size(file));

        // x1 is the number of logical processors of the performance cores, the
        // same reference the library default is measured against. Every count in
        // the sweep is also printed as a multiple of x1, which is the question
        // the sweep answers: does the default want x1 or x2 workers?
        const CpuTopology& topology = cpu_topology();
        const unsigned base = perf_logical_cores();
        const unsigned current_default = default_procs_count();

        std::vector<unsigned> workers;
        if (!options.workers_mult.empty()) {
            workers = counts_from_factors(parse_factor_list(options.workers_mult), base);
        } else if (!options.workers_list.empty()) {
            workers = parse_count_list(options.workers_list);
        } else {
            // x1 and x2 bracket the candidate defaults; the neighbours show
            // where the curve turns over.
            workers = counts_from_factors({ 0.25, 0.5, 1.0, 1.5, 2.0, 3.0 }, base);
        }

        std::vector<unsigned> streams;
        if (!options.streams_mult.empty()) {
            streams = counts_from_factors(parse_factor_list(options.streams_mult), base);
        } else if (!options.streams_list.empty()) {
            streams = parse_count_list(options.streams_list);
        } else {
            // Independent input streams are an I/O question, so this axis stays
            // around and below x1 instead of following the worker count.
            streams = counts_from_factors({ 0.25, 0.5, 1.0, 2.0 }, base);
        }

        const char* policy_name =
            options.io_policy == IoPolicy::Parallel ? "parallel" :
            options.io_policy == IoPolicy::Sequential ? "sequential" : "auto";

        const DeviceType device = detect_device_type(file);
        const char* device_name =
            device == DeviceType::NonRotational ? "ssd" :
            device == DeviceType::Rotational ? "hdd" : "unknown";

        if (options.cache == "warm")
            warm_file_cache(file);
        else if (options.cache == "cold")
            evict_file_cache(file);

        std::ostringstream sink;
        std::streambuf* old_cerr = std::cerr.rdbuf();
        if (options.quiet)
            std::cerr.rdbuf(sink.rdbuf());

        for (unsigned w : workers)
        {
            // The plan (pool scaling, chunk count) does not depend on the stream
            // count, so it is probed once per worker count.
            BenchConcurrent probe(
                options.minl,
                options.maxl,
                options.skip,
                options.drop,
                options.top);
            const auto plan = probe.effective_plan(file, w, options.scale);
            const unsigned workers_eff =
                std::min(plan.pool, static_cast<unsigned>(plan.chunks));

            for (unsigned s : streams)
            {
                std::vector<double> times;
                times.reserve(static_cast<std::size_t>(options.repeats));
                std::size_t reduced = 0;

                for (int i = 0; i < options.repeats; ++i)
                {
                    BenchConcurrent subs(
                        options.minl,
                        options.maxl,
                        options.skip,
                        options.drop,
                        options.top);

                    const auto start = std::chrono::high_resolution_clock::now();
                    subs.process_c(
                        file,
                        options.ascii,
                        options.filter,
                        options.scale,
                        ThreadPlan{w, s},
                        options.io_policy);
                    const auto end = std::chrono::high_resolution_clock::now();

                    reduced = subs.reduced_size();
                    times.push_back(elapsed_ms(start, end));
                }

                const Stats stats = summarize(times);
                const unsigned streams_eff =
                    std::min(s, static_cast<unsigned>(plan.chunks));
                const double throughput =
                    stats.median_ms > 0.0
                        ? (static_cast<double>(file_size) / 1e6) / (stats.median_ms / 1000.0)
                        : 0.0;

                std::cout << std::fixed << std::setprecision(3)
                          << "thread_matrix_w" << w << "_s" << s << '_' << policy_name
                          << " n=" << file_size
                          << " workers=" << w
                          << " streams=" << s
                          << " wmult=" << format_factor(
                                 static_cast<double>(w) / static_cast<double>(base))
                          << " smult=" << format_factor(
                                 static_cast<double>(s) / static_cast<double>(base))
                          << " workers_eff=" << workers_eff
                          << " streams_eff=" << streams_eff
                          << " chunks=" << plan.chunks
                          << " policy=" << policy_name
                          << " device=" << device_name
                          << " base=" << base
                          << " hw_logical=" << topology.logical_processors
                          << " hw_cores=" << topology.physical_cores
                          << " hybrid=" << (topology.hybrid ? 1 : 0)
                          << " default_workers=" << current_default
                          << " min_ms=" << stats.min_ms
                          << " median_ms=" << stats.median_ms
                          << " max_ms=" << stats.max_ms
                          << " mean_ms=" << stats.mean_ms
                          << " median_mb_s=" << std::setprecision(2) << throughput
                          << " keys=" << reduced
                          << '\n';
            }
        }

        if (options.quiet)
            std::cerr.rdbuf(old_cerr);
#endif
    }

    void warm_file_cache(const std::string& path)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
            throw std::runtime_error("cannot open " + path);

        std::string buffer(1 << 20, '\0');
        while (file)
            file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));

        file.clear();
    }

    void evict_file_cache(const std::string& path)
    {
#if defined(_WIN32)
        std::cerr << "warning: cold-cache eviction is not portable on Windows; "
                  << "use a fresh file or run immediately after reboot\n";
#else
        const int fd = ::open(path.c_str(), O_RDONLY);
        if (fd < 0)
            throw std::runtime_error("cannot open " + path);

        ::posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
        ::close(fd);
#endif
    }

    void print_io_row(
        const std::string& name,
        std::size_t bytes,
        std::size_t chunks,
        unsigned threads,
        std::size_t slice,
        const Stats& stats)
    {
        const double throughput =
            stats.median_ms > 0.0
                ? (static_cast<double>(bytes) / 1e6) / (stats.median_ms / 1000.0)
                : 0.0;

        std::cout << std::fixed << std::setprecision(3)
                  << name
                  << " n=" << bytes
                  << " chunks=" << chunks
                  << " threads=" << threads
                  << " slice=" << slice
                  << " min_ms=" << stats.min_ms
                  << " median_ms=" << stats.median_ms
                  << " max_ms=" << stats.max_ms
                  << " mean_ms=" << stats.mean_ms
                  << " median_mb_s=" << std::setprecision(2) << throughput
                  << '\n';
    }

    void bench_io(const std::string& path, const Options& options)
    {
        const std::size_t bytes =
            static_cast<std::size_t>(std::filesystem::file_size(path));

        if (bytes == 0)
            throw std::runtime_error("empty file: " + path);
        if (options.slice == 0)
            throw std::runtime_error("--slice must be positive");

        if (options.cache == "warm")
            warm_file_cache(path);
        else if (options.cache == "cold")
            evict_file_cache(path);

        const std::size_t slice = std::min(options.slice, bytes);
        const std::size_t chunks = (bytes + slice - 1) / slice;

        unsigned threads = options.threads;
        if (threads == 0)
            threads = std::max(1u, std::thread::hardware_concurrency());
        threads = static_cast<unsigned>(std::min<std::size_t>(threads, chunks));
        if (threads == 0)
            threads = 1;

        const std::string& variant = options.io_variant;

        if (variant == "whole")
        {
            std::string buffer(bytes, '\0');

            const Stats stats = measure(options.repeats, [&] {
                std::ifstream file(path, std::ios::binary);
                if (!file)
                    throw std::runtime_error("cannot open " + path);

                file.read(buffer.data(), static_cast<std::streamsize>(bytes));
                if (file.gcount() != static_cast<std::streamsize>(bytes))
                    throw std::runtime_error("short read: " + path);
            });

            print_io_row("io_whole", bytes, 1, 1, bytes, stats);
            return;
        }

        if (variant == "sequential")
        {
            std::string buffer(slice, '\0');

            const Stats stats = measure(options.repeats, [&] {
                std::ifstream file(path, std::ios::binary);
                if (!file)
                    throw std::runtime_error("cannot open " + path);

                for (std::size_t offset = 0; offset < bytes; offset += slice)
                {
                    const std::size_t count = std::min(slice, bytes - offset);
                    file.seekg(static_cast<std::streamoff>(offset));
                    file.read(buffer.data(), static_cast<std::streamsize>(count));
                    if (file.gcount() != static_cast<std::streamsize>(count))
                        throw std::runtime_error("short read: " + path);
                }
            });

            print_io_row("io_sequential", bytes, chunks, 1, slice, stats);
            return;
        }

        if (variant == "shared_mutex")
        {
            std::mutex io_mutex;
            std::string buffer(slice, '\0');
            std::vector<std::exception_ptr> errors(threads);

            const Stats stats = measure(options.repeats, [&] {
                std::ifstream shared(path, std::ios::binary);
                if (!shared)
                    throw std::runtime_error("cannot open " + path);

                std::vector<std::thread> workers;
                workers.reserve(threads);

                for (unsigned t = 0; t < threads; ++t)
                {
                    workers.emplace_back([&, t] {
                        try
                        {
                            for (std::size_t c = t; c < chunks; c += threads)
                            {
                                const std::size_t offset = c * slice;
                                const std::size_t count = std::min(slice, bytes - offset);

                                std::lock_guard<std::mutex> lock(io_mutex);
                                shared.seekg(static_cast<std::streamoff>(offset));
                                shared.read(buffer.data(), static_cast<std::streamsize>(count));
                                if (shared.gcount() != static_cast<std::streamsize>(count))
                                    throw std::runtime_error("short read: " + path);
                            }
                        }
                        catch (...)
                        {
                            errors[t] = std::current_exception();
                        }
                    });
                }

                for (auto& worker : workers)
                    worker.join();

                for (const auto& error : errors)
                    if (error)
                        std::rethrow_exception(error);
            });

            print_io_row("io_shared_mutex", bytes, chunks, threads, slice, stats);
            return;
        }

        if (variant == "open_per_chunk_mutex")
        {
            std::mutex io_mutex;
            std::string buffer(slice, '\0');
            std::vector<std::exception_ptr> errors(threads);

            const Stats stats = measure(options.repeats, [&] {
                std::vector<std::thread> workers;
                workers.reserve(threads);

                for (unsigned t = 0; t < threads; ++t)
                {
                    workers.emplace_back([&, t] {
                        try
                        {
                            for (std::size_t c = t; c < chunks; c += threads)
                            {
                                const std::size_t offset = c * slice;
                                const std::size_t count = std::min(slice, bytes - offset);

                                std::lock_guard<std::mutex> lock(io_mutex);
                                std::ifstream file(path, std::ios::binary);
                                if (!file)
                                    throw std::runtime_error("cannot open " + path);

                                file.seekg(static_cast<std::streamoff>(offset));
                                file.read(buffer.data(), static_cast<std::streamsize>(count));
                                if (file.gcount() != static_cast<std::streamsize>(count))
                                    throw std::runtime_error("short read: " + path);
                            }
                        }
                        catch (...)
                        {
                            errors[t] = std::current_exception();
                        }
                    });
                }

                for (auto& worker : workers)
                    worker.join();

                for (const auto& error : errors)
                    if (error)
                        std::rethrow_exception(error);
            });

            print_io_row("io_open_per_chunk_mutex", bytes, chunks, threads, slice, stats);
            return;
        }

        if (variant == "own_stream")
        {
            const bool contiguous = options.io_pattern == "contiguous";
            std::vector<std::string> buffers(threads, std::string(slice, '\0'));
            std::vector<std::exception_ptr> errors(threads);

            const Stats stats = measure(options.repeats, [&] {
                std::vector<std::thread> workers;
                workers.reserve(threads);

                for (unsigned t = 0; t < threads; ++t)
                {
                    workers.emplace_back([&, t] {
                        try
                        {
                            std::ifstream file(path, std::ios::binary);
                            if (!file)
                                throw std::runtime_error("cannot open " + path);

                            const std::size_t begin = contiguous
                                ? (chunks * t) / threads
                                : static_cast<std::size_t>(t);
                            const std::size_t end = contiguous
                                ? (chunks * (t + 1)) / threads
                                : chunks;
                            const std::size_t step = contiguous ? 1 : threads;

                            for (std::size_t c = begin; c < end; c += step)
                            {
                                const std::size_t offset = c * slice;
                                const std::size_t count = std::min(slice, bytes - offset);

                                file.seekg(static_cast<std::streamoff>(offset));
                                file.read(buffers[t].data(), static_cast<std::streamsize>(count));
                                if (file.gcount() != static_cast<std::streamsize>(count))
                                    throw std::runtime_error("short read: " + path);
                            }
                        }
                        catch (...)
                        {
                            errors[t] = std::current_exception();
                        }
                    });
                }

                for (auto& worker : workers)
                    worker.join();

                for (const auto& error : errors)
                    if (error)
                        std::rethrow_exception(error);
            });

            print_io_row(
                contiguous ? "io_own_stream_contiguous" : "io_own_stream_striped",
                bytes,
                chunks,
                threads,
                slice,
                stats);
            return;
        }

        throw std::runtime_error("unknown --io-variant: " + variant);
    }

    bool parse_options(int argc, char* argv[], Options& options)
    {
        for (int i = 1; i < argc; ++i)
        {
            const std::string_view arg(argv[i]);

            if (arg == "--help" || arg == "-h")
            {
                std::cout
                    << "Usage: substrings_benchmarks --mode <mode> --file <data> "
                    << "[--min N] [--max N] [--skip N] [--top N] [--drop N] "
                    << "[--scale N] [--repeat N] [--ascii] [--nofilter] [--quiet]\n"
                    << "       [--io-variant <variant>] [--io-pattern striped|contiguous] "
                    << "[--slice BYTES] [--threads N] [--cache warm|cold|none] "
                    << "[--thread-factor F] [--io-policy auto|parallel|sequential]\n"
                    << "       [--workers-list 1,2,4] [--io-streams-list 1,4,8] "
                    << "(--mode thread_matrix only)\n"
                    << "Modes: log2, entropy, process, top, matcher, concurrent, "
                    << "concurrent_top, io_policies, reserve, pool, threads, lengths, "
                    << "entropy_variants, ascii_filter, truncate, process_file, "
                    << "thread_matrix, io, all\n"
                    << "I/O variants: whole, sequential, shared_mutex, "
                    << "open_per_chunk_mutex, own_stream\n";
                return false;
            }

            if (arg == "--mode")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("--mode requires a value");
                options.mode = argv[++i];
            }
            else if (arg == "--file")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("--file requires a value");
                options.file = argv[++i];
            }
            else if (arg == "--min")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("--min requires a value");
                options.minl = static_cast<std::size_t>(std::stoull(argv[++i]));
            }
            else if (arg == "--max")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("--max requires a value");
                options.maxl = static_cast<std::size_t>(std::stoull(argv[++i]));
            }
            else if (arg == "--skip")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("--skip requires a value");
                options.skip = static_cast<unsigned>(std::stoul(argv[++i]));
            }
            else if (arg == "--top")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("--top requires a value");
                options.top = static_cast<std::size_t>(std::stoull(argv[++i]));
            }
            else if (arg == "--drop")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("--drop requires a value");
                options.drop = static_cast<unsigned>(std::stoul(argv[++i]));
            }
            else if (arg == "--scale")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("--scale requires a value");
                options.scale = static_cast<std::size_t>(std::stoull(argv[++i]));
            }
            else if (arg == "--io-variant")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("--io-variant requires a value");
                options.io_variant = argv[++i];
            }
            else if (arg == "--io-pattern")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("--io-pattern requires a value");
                options.io_pattern = argv[++i];
            }
            else if (arg == "--slice")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("--slice requires a value");
                options.slice = static_cast<std::size_t>(std::stoull(argv[++i]));
            }
            else if (arg == "--threads")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("--threads requires a value");
                const auto value = std::stoull(argv[++i]);
                if (value > std::numeric_limits<unsigned>::max())
                    throw std::runtime_error("--threads is too large");
                options.threads = static_cast<unsigned>(value);
            }
            else if (arg == "--cache")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("--cache requires a value");
                options.cache = argv[++i];
            }
            else if (arg == "--thread-factor")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("--thread-factor requires a value");
                options.thread_factor = std::stod(argv[++i]);
            }
            else if (arg == "--workers-list")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("--workers-list requires a value");
                options.workers_list = argv[++i];
            }
            else if (arg == "--workers-mult")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("--workers-mult requires a value");
                options.workers_mult = argv[++i];
            }
            else if (arg == "--io-streams-list")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("--io-streams-list requires a value");
                options.streams_list = argv[++i];
            }
            else if (arg == "--io-streams-mult")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("--io-streams-mult requires a value");
                options.streams_mult = argv[++i];
            }
            else if (arg == "--io-policy")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("--io-policy requires a value");
                const std::string value = argv[++i];
                if (value == "auto")
                    options.io_policy = IoPolicy::Auto;
                else if (value == "parallel")
                    options.io_policy = IoPolicy::Parallel;
                else if (value == "sequential")
                    options.io_policy = IoPolicy::Sequential;
                else
                    throw std::runtime_error("unknown --io-policy: " + value);
            }
            else if (arg == "--repeat")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("--repeat requires a value");
                options.repeats = std::stoi(argv[++i]);
            }
            else if (arg == "--ascii")
            {
                options.ascii = true;
            }
            else if (arg == "--nofilter")
            {
                options.filter = false;
            }
            else if (arg == "--quiet")
            {
                options.quiet = true;
            }
            else
            {
                throw std::runtime_error("unknown option: " + std::string(arg));
            }
        }

        if (options.repeats < 1)
            options.repeats = 1;
        if (options.skip == 0)
            throw std::runtime_error("--skip must be positive");
        if (options.minl > options.maxl)
            throw std::runtime_error("--min must not be greater than --max");

        if (options.slice == 0)
            throw std::runtime_error("--slice must be positive");

        if (options.io_variant != "whole" &&
            options.io_variant != "sequential" &&
            options.io_variant != "shared_mutex" &&
            options.io_variant != "open_per_chunk_mutex" &&
            options.io_variant != "own_stream")
            throw std::runtime_error("unknown --io-variant: " + options.io_variant);

        if (options.io_pattern != "striped" && options.io_pattern != "contiguous")
            throw std::runtime_error("unknown --io-pattern: " + options.io_pattern);

        if (options.cache != "warm" && options.cache != "cold" && options.cache != "none")
            throw std::runtime_error("unknown --cache: " + options.cache);

        if (options.thread_factor <= 0.0)
            throw std::runtime_error("--thread-factor must be positive");

        for (unsigned value : parse_count_list(options.workers_list))
            if (value == 0)
                throw std::runtime_error("--workers-list values must be positive");
        for (unsigned value : parse_count_list(options.streams_list))
            if (value == 0)
                throw std::runtime_error("--io-streams-list values must be positive");

        for (double value : parse_factor_list(options.workers_mult))
            if (value <= 0.0)
                throw std::runtime_error("--workers-mult values must be positive");
        for (double value : parse_factor_list(options.streams_mult))
            if (value <= 0.0)
                throw std::runtime_error("--io-streams-mult values must be positive");

        if (options.threads == 0)
            options.threads = std::max(1u, std::thread::hardware_concurrency());

        return true;
    }

    void run(const Options& options)
    {
        const bool is_log2 = options.mode == "log2";
        const bool is_io = options.mode == "io";
        const bool is_matrix = options.mode == "thread_matrix";
        const bool is_all =
            options.mode == "all" ||
            options.mode == "entropy" ||
            options.mode == "process" ||
            options.mode == "top" ||
            options.mode == "matcher" ||
            options.mode == "concurrent" ||
            options.mode == "concurrent_top" ||
            options.mode == "io_policies" ||
            options.mode == "reserve" ||
            options.mode == "pool" ||
            options.mode == "threads" ||
            options.mode == "lengths" ||
            options.mode == "entropy_variants" ||
            options.mode == "ascii_filter" ||
            options.mode == "truncate" ||
            options.mode == "process_file";

        if (!is_log2 && !is_all && !is_io && !is_matrix)
            throw std::runtime_error("unknown mode: " + options.mode);

        if (is_io)
        {
            if (options.file.empty())
                throw std::runtime_error("--file is required for this mode");
            bench_io(options.file, options);
            return;
        }

        if (is_matrix)
        {
            if (options.file.empty())
                throw std::runtime_error("--file is required for this mode");
            bench_thread_matrix(options.file, options);
            return;
        }

        const bool needs_file =
            options.mode == "all" ||
            options.mode == "entropy" ||
            options.mode == "process" ||
            options.mode == "top" ||
            options.mode == "matcher" ||
            options.mode == "concurrent" ||
            options.mode == "concurrent_top" ||
            options.mode == "io_policies" ||
            options.mode == "reserve" ||
            options.mode == "pool" ||
            options.mode == "threads" ||
            options.mode == "lengths" ||
            options.mode == "entropy_variants" ||
            options.mode == "ascii_filter" ||
            options.mode == "truncate" ||
            options.mode == "process_file";

        std::string data;
        if (needs_file)
        {
            if (options.file.empty())
                throw std::runtime_error("--file is required for this mode");
            data = read_file(options.file);
        }

        if (options.mode == "log2" || options.mode == "all")
            bench_log2(options);

        if (options.mode == "entropy" || options.mode == "all")
            bench_entropy(data, options);

        if (options.mode == "process" || options.mode == "all")
            bench_process(data, options);

        if (options.mode == "top" || options.mode == "all")
            bench_top(data, options);

        if (options.mode == "matcher" || options.mode == "all")
            bench_matcher(data, options);

        if (options.mode == "reserve" || options.mode == "all")
            bench_reserve(data, options);

        if (options.mode == "pool" || options.mode == "all")
            bench_pool(data, options);

        if (options.mode == "lengths" || options.mode == "all")
            bench_lengths(data, options);

        if (options.mode == "entropy_variants" || options.mode == "all")
            bench_entropy_variants(data, options);

        if (options.mode == "ascii_filter" || options.mode == "all")
            bench_ascii_filter(data, options);

        if (options.mode == "process_file" || options.mode == "all")
            bench_process_file(options.file, options);

        if (options.mode == "threads" || options.mode == "all")
            bench_threads(options.file, options);

        if (options.mode == "truncate" || options.mode == "all")
            bench_truncate(options.file, options);

        if (options.mode == "concurrent" || options.mode == "all")
            bench_concurrent(options.file, options);

        if (options.mode == "concurrent_top" || options.mode == "all")
            bench_concurrent_top(options.file, options);

        if (options.mode == "io_policies" || options.mode == "all")
            bench_io_policies(options.file, options);
    }
}

int main(int argc, char* argv[])
{
    try
    {
        Options options;
        if (!parse_options(argc, argv, options))
            return 0;

        run(options);
        return 0;
    }
    catch (const std::exception& ex)
    {
        std::cerr << "benchmark error: " << ex.what() << '\n';
        return 1;
    }
}
