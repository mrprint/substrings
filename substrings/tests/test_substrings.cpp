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
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "Substrings.hpp"
#include "EntropyCache.hpp"
#include "Matcher.hpp"
#include "FastLog2.hpp"
#include "system.hpp"

// The escape helper is an internal function of main.cpp. Including the
// file keeps it unexported and lets the tests call it directly.
#define main substrings_main_for_escape_tests
#include "../main.cpp"
#undef main

namespace
{
    using namespace substrings;

    int failures = 0;
    int checks = 0;

    void check(bool condition, const std::string& name)
    {
        ++checks;
        if (condition)
        {
            std::cout << "ok   " << name << '\n';
        }
        else
        {
            ++failures;
            std::cout << "FAIL " << name << '\n';
        }
    }

    bool is_ascii_ref(std::string_view data)
    {
        for (unsigned char c : data)
        {
            if (c > 127)
                return false;
        }
        return true;
    }

    std::map<std::string, std::size_t> reference_counts(
        std::string_view data,
        std::size_t minl,
        std::size_t maxl,
        unsigned to_skip,
        bool ascii_only)
    {
        std::map<std::string, std::size_t> counts;
        if (data.size() < minl)
            return counts;

        for (std::size_t start = 0; start + minl <= data.size(); ++start)
        {
            const auto max_len = std::min(maxl, data.size() - start);
            for (std::size_t length = minl; length <= max_len; ++length)
            {
                if (length % to_skip != 0)
                    continue;

                const auto sub = data.substr(start, length);
                if (ascii_only && !is_ascii_ref(sub))
                    break;

                counts[std::string(sub)]++;
            }
        }
        return counts;
    }

    bool same_counts(const Keys& actual, const std::map<std::string, std::size_t>& expected)
    {
        if (actual.size() != expected.size())
            return false;

        for (const auto& [key, value] : actual)
        {
            const auto it = expected.find(std::string(key));
            if (it == expected.end() || it->second != value)
                return false;
        }
        return true;
    }

    struct InspectableSubstrings : Substrings
    {
        using Substrings::Substrings;

        const Keys& all_keys() const
        {
            return keys;
        }

        Result sorted_from(const Keys& source, std::size_t amount)
        {
            Result result;
            top_w(result, source, amount);
            return result;
        }

        std::size_t reserve_for(std::size_t amount) const
        {
            return calc_reserve(amount);
        }
    };

    struct InspectableConcurrent : SubstringsConcurrent
    {
        using SubstringsConcurrent::SubstringsConcurrent;

        const ReducedKeys& reduced() const
        {
            return rkeys;
        }

        auto tune(const std::string& path, unsigned pool_size, unsigned scale)
        {
            return tune_on_size(path, pool_size, scale);
        }

        static auto estimation(
            std::size_t psize,
            std::size_t dv,
            std::size_t md,
            unsigned pool_size)
        {
            return Estimations{psize, dv, md, pool_size};
        }

        template <class E>
        static auto ranges(const E& estimation, std::size_t maxl)
        {
            return slice(estimation, maxl);
        }
    };

    std::filesystem::path make_temp_file(std::size_t size)
    {
        const auto path =
            std::filesystem::temp_directory_path() /
            ("substrings_test_" + std::to_string(size) + ".bin");

        std::ofstream file(path, std::ios::binary);
        const std::string data(size, '\0');
        file.write(data.data(), static_cast<std::streamsize>(data.size()));
        return path;
    }

    std::filesystem::path make_temp_file(const std::string& data)
    {
        const auto path =
            std::filesystem::temp_directory_path() /
            ("substrings_test_content_" + std::to_string(data.size()) + ".bin");

        std::ofstream file(path, std::ios::binary);
        file.write(data.data(), static_cast<std::streamsize>(data.size()));
        return path;
    }

    bool same_reduced(const ReducedKeys& actual,
                      const std::map<std::string, std::size_t>& expected)
    {
        if (actual.size() != expected.size())
            return false;

        for (const auto& [key, value] : actual)
        {
            const auto it = expected.find(key);
            if (it == expected.end() || it->second != value)
                return false;
        }
        return true;
    }

    void test_process_all_starts()
    {
        std::string data = "abcde";
        InspectableSubstrings subs(2, 2, 1);
        subs.process(data, false, false);

        const auto expected = reference_counts(data, 2, 2, 1, false);
        check(same_counts(subs.all_keys(), expected),
              "process() counts every start through the end of the data");
        check(subs.all_keys().find(std::string_view("de")) != subs.all_keys().end(),
              "process() includes the last two-byte window");
    }

    void test_process_short_data()
    {
        InspectableSubstrings subs(2, 5, 1);
        bool threw = false;
        try
        {
            subs.process("abc", false, false);
        }
        catch (const std::exception&)
        {
            threw = true;
        }

        check(!threw, "process() does not throw when data is shorter than maxl");
    }

    void test_process_empty_data()
    {
        InspectableSubstrings subs(1, 2, 1);
        bool threw = false;
        try
        {
            subs.process("", false, false);
        }
        catch (const std::exception&)
        {
            threw = true;
        }

        check(!threw, "process() handles empty data");
    }

    void test_process_one_char()
    {
        std::string data = "a";
        InspectableSubstrings subs(1, 1, 1);
        subs.process(data, false, false);

        check(subs.all_keys().size() == 1 &&
                  subs.all_keys().find(std::string_view("a")) != subs.all_keys().end(),
              "process() handles one character with minl == maxl == 1");
    }

    void test_process_exact_maxl()
    {
        std::string data = "abc";
        InspectableSubstrings subs(3, 3, 1);
        subs.process(data, false, false);

        check(subs.all_keys().size() == 1 &&
                  subs.all_keys().find(std::string_view("abc")) != subs.all_keys().end(),
              "process() handles data whose length equals maxl");
    }

    void test_process_skip_filter()
    {
        std::string data = "abcdef";
        InspectableSubstrings subs(2, 4, 2);
        subs.process(data, false, false);

        const auto expected = reference_counts(data, 2, 4, 2, false);
        check(same_counts(subs.all_keys(), expected),
              "process() applies the length skip filter");
    }

    void test_process_trailing_suffix()
    {
        std::string data = "abcde";
        InspectableSubstrings subs(2, 3, 1);
        subs.process(data, false, false);

        const auto expected = reference_counts(data, 2, 3, 1, false);
        check(same_counts(subs.all_keys(), expected),
              "process() includes trailing windows shorter than maxl");
        check(subs.all_keys().find(std::string_view("de")) != subs.all_keys().end(),
              "process() includes the two-byte suffix");
    }

    void test_process_ascii()
    {
        std::string data;
        data.push_back('a');
        data.push_back('b');
        data.push_back(static_cast<char>(0x80));
        data.push_back('c');
        data.push_back('d');

        InspectableSubstrings subs(2, 3, 1);
        subs.process(data, true, false);

        const auto expected = reference_counts(data, 2, 3, 1, true);
        check(same_counts(subs.all_keys(), expected),
              "process() stops a start at the first non-ascii substring");
    }

    void test_process_non_ascii()
    {
        std::string data;
        data.push_back('a');
        data.push_back('b');
        data.push_back(static_cast<char>(0x80));
        data.push_back('c');
        data.push_back('d');

        InspectableSubstrings subs(2, 3, 1);
        subs.process(data, false, false);

        const auto expected = reference_counts(data, 2, 3, 1, false);
        check(same_counts(subs.all_keys(), expected),
              "process() keeps non-ascii substrings when ascii is false");
    }

    void test_process_stats()
    {
        const std::string data = "abcabcabc";
        InspectableSubstrings subs(3, 5, 1, false);
        const ScanStats stats = subs.process(data, false, false);

        std::size_t occurrences = 0;
        for (const auto& [key, value] : subs.all_keys())
            occurrences += value;

        check(stats.starts == 7, "process() stats count start positions");
        check(stats.probes == 18, "process() stats count probed windows");
        check(stats.keys == subs.all_keys().size(),
              "process() stats key count matches the map");
        check(stats.occurrences == occurrences,
              "process() stats occurrence count matches the map values");
        check(stats.entropy_rejected == 0 && stats.ascii_rejected == 0,
              "process() stats report no filter rejections when filters are off");
    }

    void test_process_stats_entropy()
    {
        const std::string data(64, 'A');

        InspectableSubstrings fast(4, 8, 1, false);
        const ScanStats fast_stats = fast.process(data, false, true);
        check(fast_stats.starts == 61, "fast entropy stats count every start");
        check(fast_stats.probes == 61,
              "fast entropy stats count only the first window per start");
        check(fast_stats.entropy_rejected == 61,
              "fast entropy stats count rejected windows");

        InspectableSubstrings exact(4, 8, 1, true);
        const ScanStats exact_stats = exact.process(data, false, true);
        check(exact_stats.probes == 295,
              "exact entropy stats count every probed window");
        check(exact_stats.entropy_rejected == 295,
              "exact entropy stats count every rejected window");
        check(exact_stats.keys == 0, "exact entropy stats keep no rejected keys");
    }

    void test_process_stats_ascii()
    {
        std::string data;
        data.push_back(static_cast<char>(0x80));
        data += "abc";

        InspectableSubstrings subs(1, 3, 1);
        const ScanStats stats = subs.process(data, true, false);
        check(stats.starts == 4, "ascii stats count every start");
        check(stats.probes == 7, "ascii stats count windows up to the first failure");
        check(stats.ascii_rejected == 1, "ascii stats count the failed window");
    }

    void test_make_plan()
    {
        const auto path = make_temp_file(4096);
        InspectableConcurrent subs(7, 10, 1, 1, 30);
        const auto plan = subs.make_plan(path.string(), 1, 2, IoPolicy::Sequential);

        check(plan.file_size == 4096, "make_plan() reports the file size");
        check(plan.chunks >= 1, "make_plan() reports at least one chunk");
        check(plan.chunk_bytes * plan.chunks + plan.tail_bytes == plan.file_size,
              "make_plan() chunk layout adds up to the file size");
        check(plan.workers >= 1 && plan.workers <= plan.chunks,
              "make_plan() worker count fits the chunk count");
        check(plan.io_policy == IoPolicy::Sequential && plan.streams == 1,
              "make_plan() honours an explicit sequential policy");
        check(plan.requested_policy == IoPolicy::Sequential,
              "make_plan() keeps the requested I/O policy");

        std::filesystem::remove(path);
    }

    void test_make_plan_small_file()
    {
        const auto path = make_temp_file(5);
        InspectableConcurrent subs(7, 10, 1, 1, 30);
        const auto plan = subs.make_plan(path.string(), 1, 2, IoPolicy::Sequential);

        check(plan.chunks == 1 && plan.chunk_bytes == 5,
              "make_plan() uses one chunk for a file shorter than maxl");
        check(plan.drop_forced_off && plan.drop_volume == 0,
              "make_plan() reports a disabled drop filter for a whole-file chunk");

        std::filesystem::remove(path);
    }

    void test_concurrent_stats()
    {
        const std::string data = "abcdefgabcdefgabcdefgabcdefgabcdefgabc";
        const auto path = make_temp_file(data);

        InspectableConcurrent subs(4, 6, 1, 1, 10);
        subs.process_c(path.string(), false, false, 1, 2, IoPolicy::Sequential);

        check(subs.stats().file_size == data.size(),
              "process_c() stats report the file size");
        check(subs.stats().scan.starts == data.size() - 4 + 1,
              "process_c() stats count every start position once");
        check(subs.stats().merge.final_keys == subs.reduced().size(),
              "process_c() stats final key count matches the merged map");

        std::size_t printed = 0;
        for ([[maybe_unused]] auto&& item : subs.top_c())
            ++printed;

        const TopStats& top = subs.stats().top;
        check(top.pool > 0, "top_c() stats report a non-empty candidate pool");
        check(top.accepted == printed, "top_c() stats count the printed results");
        check(top.examined == top.accepted + top.suppressed,
              "top_c() stats split examined candidates into accepted and suppressed");

        std::filesystem::remove(path);
    }

    void test_process_file_short()
    {
        const auto path =
            std::filesystem::path(TEST_DATA_DIR) / "edge_short.bin";

        InspectableSubstrings subs(2, 5, 1);
        bool threw = false;
        try
        {
            subs.process_file(path.string());
        }
        catch (const std::exception&)
        {
            threw = true;
        }

        check(!threw, "process_file() does not throw on a short file");
    }

    void test_process_file_empty()
    {
        const auto path =
            std::filesystem::path(TEST_DATA_DIR) / "edge_empty.bin";

        InspectableSubstrings subs(1, 2, 1);
        bool threw = false;
        try
        {
            subs.process_file(path.string());
        }
        catch (const std::exception&)
        {
            threw = true;
        }

        check(!threw, "process_file() does not throw on an empty file");
    }

    void test_process_file_golden()
    {
        const auto data_dir = std::filesystem::path(TEST_DATA_DIR);
        std::ifstream input(data_dir / "small_ascii.txt", std::ios::binary);
        if (!input)
        {
            check(false, "generated small_ascii.txt is missing; run generate_data.py");
            return;
        }

        const std::string data(
            (std::istreambuf_iterator<char>(input)),
            std::istreambuf_iterator<char>());

        std::map<std::string, std::size_t> expected;
        std::ifstream expected_file(data_dir / "expected_small_ascii.tsv");
        std::string line;
        while (std::getline(expected_file, line))
        {
            const auto pos = line.find('\t');
            if (pos == std::string::npos)
                continue;
            expected[line.substr(0, pos)] =
                static_cast<std::size_t>(std::stoull(line.substr(pos + 1)));
        }

        InspectableSubstrings subs(2, 4, 2);
        subs.process(data, false, false);
        check(same_counts(subs.all_keys(), expected),
              "process() matches the Python golden counts");
    }

    void test_top_order()
    {
        std::string ab = "ab";
        std::string ba = "ba";
        std::string aa = "aa";

        Keys keys;
        keys[ab] = 2;
        keys[ba] = 2;
        keys[aa] = 1;

        InspectableSubstrings subs(1, 2, 1);
        const auto result = subs.sorted_from(keys, 3);

        check(result.size() == 3, "top_w() keeps all three keys");
        check(result[0].first == "ba", "top_w() orders equal counts by descending key");
        check(result[1].first == "ab", "top_w() orders the next equal-count key");
        check(result[2].first == "aa", "top_w() orders the lower count last");
    }

    void test_top_amount()
    {
        std::string data = "abab";
        InspectableSubstrings subs(1, 2, 1);
        subs.process(data, false, false);

        const auto result = subs.top(2);
        check(result.size() == 2, "top() returns the requested amount when enough keys exist");

        const auto all = subs.top(100);
        check(all.size() == subs.all_keys().size(),
              "top() does not return more elements than the key map has");
    }

    void test_reserve()
    {
        InspectableSubstrings subs(6, 10, 3);
        check(subs.reserve_for(30) == 30 * 10 * (10 - 6 + 1) / 3,
              "calc_reserve() uses the documented formula");
    }

    float reference_entropy(std::string_view data)
    {
        std::array<unsigned, 256> freqs{};
        for (unsigned char c : data)
            ++freqs[c];

        const auto size = static_cast<double>(data.size());
        double entropy = 0.0;
        for (unsigned freq : freqs)
        {
            if (freq != 0)
            {
                const double p = freq / size;
                entropy -= p * std::log2(p);
            }
        }
        return static_cast<float>(entropy);
    }

    void test_entropy_cache()
    {
        std::string data = "aaaaabbbbb";
        EntropyCache cache;

        for (std::size_t start = 0; start + 3 <= data.size(); ++start)
        {
            const auto window = std::string_view(data).substr(start, 3);
            const float actual = cache.estimate(window, start, 3);
            const float expected = reference_entropy(window);
            check(std::abs(actual - expected) < 1e-3f,
                  "EntropyCache.estimate() matches Shannon entropy at start " +
                      std::to_string(start));
        }
    }

    void test_entropy_cache_lengths()
    {
        std::string data = "aaaaabbbbbcccccdddddeeeee";
        EntropyCache cache;
        const unsigned lengths[] = {3, 5, 6};

        for (std::size_t start = 0; start + 6 <= data.size(); ++start)
        {
            for (unsigned length : lengths)
            {
                const auto window = std::string_view(data).substr(start, length);
                const float actual = cache.estimate(window, start, length);
                const float expected = reference_entropy(window);
                check(std::abs(actual - expected) < 1e-3f,
                      "EntropyCache.estimate() matches Shannon entropy for length " +
                          std::to_string(length) + " at start " + std::to_string(start));
            }
        }
    }

    void test_entropy_single_char()
    {
        EntropyCache cache;
        const float entropy = cache.estimate("a", 0, 1);
        check(std::abs(entropy) < 1e-6f,
              "EntropyCache.estimate() returns zero for one character");
    }

    void test_fast_log2()
    {
        myfastmath::Log2<float> log2;

        const double values[] = {0.001, 0.1, 0.5, 1.0, 1.5, 2.0, 3.7, 1000000.0};
        for (double value : values)
        {
            const double actual = log2.log2(static_cast<float>(value));
            const double expected = std::log2(value);
            check(std::abs(actual - expected) < 2e-4,
                  "fast log2 matches std::log2 for " + std::to_string(value));
        }
    }

    void test_matcher()
    {
        Matcher matcher(0.8);

        check(!matcher.get_close_matches("hello"),
              "Matcher returns false when nothing has been appended");

        matcher.append("hello");
        check(matcher.get_close_matches("hello"),
              "Matcher matches an identical string");
        check(!matcher.get_close_matches("world"),
              "Matcher rejects a dissimilar string");

        matcher.append("world");
        check(matcher.get_close_matches("hello"),
              "Matcher still finds the earlier stored string");
        check(matcher.get_close_matches("world"),
              "Matcher finds a stored string after append");
    }

    void test_concurrent_counts()
    {
        const std::string data = "abcdefgabcdefgabcdefgabcdefgabcdefgabc";
        const auto path = make_temp_file(data);

        InspectableConcurrent subs(4, 6, 1, 0, 100);
        subs.process_c(path.string(), false, false, 1, 3);

        const auto expected = reference_counts(data, 4, 6, 1, false);
        check(same_reduced(subs.reduced(), expected),
              "process_c() counts every start exactly once across chunks");

        std::filesystem::remove(path);
    }

    void test_concurrent_io_policies()
    {
        const std::string data = "abcdefgabcdefgabcdefgabcdefgabcdefgabc";
        const auto path = make_temp_file(data);
        const auto expected = reference_counts(data, 4, 6, 1, false);

        const std::array<std::pair<IoPolicy, const char*>, 3> policies = {
            std::pair{IoPolicy::Parallel, "parallel"},
            std::pair{IoPolicy::Sequential, "sequential"},
            std::pair{IoPolicy::Auto, "auto"}
        };

        for (const auto& [policy, name] : policies)
        {
            InspectableConcurrent subs(4, 6, 1, 0, 100);
            subs.process_c(path.string(), false, false, 1, 3, policy);
            check(same_reduced(subs.reduced(), expected),
                  std::string("process_c() matches reference for I/O policy ") + name);
        }

        const auto empty_path = make_temp_file(std::string());
        InspectableConcurrent empty_subs(4, 6, 1, 0, 100);
        empty_subs.process_c(empty_path.string(), false, false, 1, 3, IoPolicy::Sequential);
        check(empty_subs.reduced().empty(),
              "sequential I/O handles an empty file");

        const auto short_path = make_temp_file(std::string("abc"));
        InspectableConcurrent short_subs(4, 6, 1, 0, 100);
        short_subs.process_c(short_path.string(), false, false, 1, 3, IoPolicy::Sequential);
        check(short_subs.reduced().empty(),
              "sequential I/O handles a file shorter than minl");

        std::filesystem::remove(path);
        std::filesystem::remove(empty_path);
        std::filesystem::remove(short_path);
    }

#if defined(SUBSTRINGS_THREAD_SPLIT)
    // Exercises the bench-only entry point that requests the CPU worker count
    // and the number of input streams separately.
    void test_concurrent_thread_split()
    {
        const std::string data = "abcdefgabcdefgabcdefgabcdefgabcdefgabc";
        const auto path = make_temp_file(data);
        const auto expected = reference_counts(data, 4, 6, 1, false);

        const std::array<std::pair<ThreadPlan, const char*>, 5> plans = {
            std::pair{ThreadPlan{3, 1}, "3 workers, 1 stream"},
            std::pair{ThreadPlan{3, 2}, "3 workers, 2 streams"},
            std::pair{ThreadPlan{3, 3}, "3 workers, 3 streams"},
            std::pair{ThreadPlan{3, 8}, "3 workers, more streams than chunks"},
            std::pair{ThreadPlan{1, 3}, "1 worker, 3 streams"}
        };

        const std::array<std::pair<IoPolicy, const char*>, 2> policies = {
            std::pair{IoPolicy::Parallel, "parallel"},
            std::pair{IoPolicy::Sequential, "sequential"}
        };

        for (const auto& [plan, plan_name] : plans)
        {
            for (const auto& [policy, policy_name] : policies)
            {
                InspectableConcurrent subs(4, 6, 1, 0, 100);
                subs.process_c(path.string(), false, false, 1, plan, policy);
                check(same_reduced(subs.reduced(), expected),
                      std::string("process_c() matches reference for ") + plan_name +
                      ", " + policy_name + " policy");
            }
        }

        std::filesystem::remove(path);
    }
#endif

    // The worker count that process_c() uses when the caller passes 0 has to be
    // anchored on the performance cores of the CPU, not on the logical
    // processor count, which also counts efficiency cores on hybrid CPUs.
    void test_default_procs_count()
    {
        const CpuTopology& topology = cpu_topology();
        const unsigned base = perf_logical_cores();

        check(base >= 1, "perf_logical_cores() reports a non-zero x1 reference");
        check(topology.perf_logical_processors == base || base == 1,
              "x1 is the performance-core logical processor count");
        check(topology.logical_processors >= base,
              "x1 does not exceed the logical processors of the CPU");
        check(topology.physical_cores >= 1 && topology.physical_cores <= topology.logical_processors,
              "the reported core count lies between one and the logical processor count");
        check(default_procs_count() == base * DFLT_THREADS_MULT,
              "the default worker count is x1 scaled by DFLT_THREADS_MULT");

        // Reported once: the x1 reference is the reference the thread-scaling
        // benchmark results are read against.
        std::cout << "     cpu: logical=" << topology.logical_processors
                  << " cores=" << topology.physical_cores
                  << " perf_logical=" << topology.perf_logical_processors
                  << " hybrid=" << (topology.hybrid ? "yes" : "no")
                  << " default_procs=" << default_procs_count() << '\n';
    }

    void test_tune_on_size()
    {
        const auto path_300 = make_temp_file(300);
        const auto path_20 = make_temp_file(20);

        InspectableConcurrent subs(6, 10, 3, 1, 30);

        const auto large = subs.tune(path_300.string(), 3, 1);
        check(large.pool_size == 3 && large.psize == 3 &&
                  large.dv == 100 && large.md == 0,
              "tune_on_size() splits a 300-byte file into three 100-byte chunks");

        const auto small = subs.tune(path_20.string(), 4, 1);
        check(small.pool_size == 1 && small.psize == 1 &&
                  small.dv == 20 && small.md == 0,
              "tune_on_size() falls back to one pool for a small file");

        std::filesystem::remove(path_300);
        std::filesystem::remove(path_20);
    }

    void test_slice_single_chunk()
    {
        const auto estimation = InspectableConcurrent::estimation(1, 20, 0, 1);
        const auto view = InspectableConcurrent::ranges(estimation, 10);

        std::vector<std::pair<std::size_t, std::size_t>> ranges;
        for (const auto& item : view)
            ranges.push_back(item.second);

        if (ranges.size() != 1)
        {
            check(false, "slice() returns the expected number of chunks");
            return;
        }

        check(ranges[0].first == 0 && ranges[0].second == 20,
              "slice() ends a single chunk at the file size");
    }

    void test_slice_two_chunks()
    {
        const auto estimation = InspectableConcurrent::estimation(2, 150, 0, 2);
        const auto view = InspectableConcurrent::ranges(estimation, 10);

        std::vector<std::pair<std::size_t, std::size_t>> ranges;
        for (const auto& item : view)
            ranges.push_back(item.second);

        if (ranges.size() != 2)
        {
            check(false, "slice() returns the expected number of chunks");
            return;
        }

        check(ranges[0].first == 0 && ranges[0].second == 150,
              "slice() first chunk covers exactly dv bytes");
        check(ranges[1].first == 140 && ranges[1].second == 300,
              "slice() last chunk reaches the end of the file");
    }

    void test_slice_three_chunks()
    {
        const auto estimation = InspectableConcurrent::estimation(3, 100, 0, 3);
        const auto view = InspectableConcurrent::ranges(estimation, 10);

        std::vector<std::pair<std::size_t, std::size_t>> ranges;
        for (const auto& item : view)
            ranges.push_back(item.second);

        if (ranges.size() != 3)
        {
            check(false, "slice() returns the expected number of chunks");
            return;
        }

        check(ranges[0].first == 0 && ranges[0].second == 100,
              "slice() first chunk covers exactly dv bytes");
        check(ranges[1].first == 90 && ranges[1].second == 200,
              "slice() middle chunk overlaps by maxl and covers dv bytes");
        check(ranges[2].first == 190 && ranges[2].second == 300,
              "slice() last chunk reaches the end of the file");
    }

    void test_tune_and_slice_exact_maxl()
    {
        const auto path = make_temp_file(10);
        InspectableConcurrent subs(6, 10, 3, 1, 30);
        const auto estimation = subs.tune(path.string(), 1, 1);
        const auto view = InspectableConcurrent::ranges(estimation, 10);

        std::vector<std::pair<std::size_t, std::size_t>> ranges;
        for (const auto& item : view)
            ranges.push_back(item.second);

        check(ranges.size() == 1 &&
                  ranges[0].first == 0 && ranges[0].second == 10,
              "tune_on_size() plus slice() do not read past a file of maxl bytes");

        std::filesystem::remove(path);
    }

    void test_process_entropy_modes()
    {
        const std::string data = "abcdef";

        InspectableSubstrings fast(3, 6, 1, false);
        fast.process(data, false, true);
        check(fast.all_keys().find("abcdef") == fast.all_keys().end(),
              "fast entropy mode stops at the first failing length");

        InspectableSubstrings exact(3, 6, 1, true);
        exact.process(data, false, true);
        const auto it = exact.all_keys().find("abcdef");
        check(it != exact.all_keys().end() && it->second == 1,
              "exact entropy mode checks longer windows after a failure");
    }

    void test_entropy_cache_exact_lengths()
    {
        const std::string data = "aaaaabbbbbcccccdddddeeeee";
        EntropyCache cache(true);
        const unsigned lengths[] = {3, 5, 6};

        for (std::size_t start = 0; start + 6 <= data.size(); ++start)
        {
            for (unsigned length : lengths)
            {
                const auto window = std::string_view(data).substr(start, length);
                const float actual = cache.estimate(window, start, length);
                const float expected = reference_entropy(window);
                check(std::abs(actual - expected) < 1e-3f,
                      "exact EntropyCache matches Shannon entropy for length " +
                          std::to_string(length) + " at start " + std::to_string(start));
            }
        }
    }

    void test_concurrent_drop_modes()
    {
        // Large enough that the fixed chunk pool (perf cores * 2) splits the
        // file into more than one chunk, so the per-chunk filter can act.
        const std::string data = "ab" + std::string(148, '.') + "ab" + std::string(148, '.');
        const auto path = make_temp_file(data);

        InspectableConcurrent fast(2, 2, 1, 1, 100, false);
        fast.process_c(path.string(), false, false, 1, 2, IoPolicy::Parallel);
        check(fast.reduced().find("ab") == fast.reduced().end(),
              "fast mode filters a key that is rare in every chunk");

        InspectableConcurrent exact(2, 2, 1, 0, 100, true);
        exact.process_c(path.string(), false, false, 1, 2, IoPolicy::Parallel);
        const auto it = exact.reduced().find("ab");
        check(it != exact.reduced().end() && it->second == 2,
              "exact mode keeps a key that is rare per chunk but common globally");

        std::map<std::string, std::size_t> expected_map(fast.reduced().begin(), fast.reduced().end());
        InspectableConcurrent fast8(2, 2, 1, 1, 100, false);
        fast8.process_c(path.string(), false, false, 1, 8, IoPolicy::Parallel);
        check(same_reduced(fast8.reduced(), expected_map),
              "fast-mode key set does not depend on the worker count");

        std::filesystem::remove(path);
    }

    void test_matcher_suppression_modes()
    {
        const std::vector<std::string_view> candidates = {
            "abcxeg", // processed first; close to the next candidate
            "abcdeg", // rejected by fast mode, but not stored by exact mode
            "abcdef"  // close to the rejected middle candidate, not to the first
        };

        auto accepted = [&](bool exact)
        {
            Matcher matcher(0.8);
            int count = 0;
            for (const auto candidate : candidates)
            {
                const bool match = matcher.get_close_matches(candidate);
                if (exact)
                {
                    if (!match)
                    {
                        matcher.append(candidate);
                        ++count;
                    }
                }
                else
                {
                    matcher.append(candidate);
                    if (!match)
                        ++count;
                }
            }
            return count;
        };

        check(accepted(false) == 1,
              "fast matcher keeps rejected candidates in the suppression set");
        check(accepted(true) == 2,
              "exact matcher only stores accepted candidates");
    }

    void test_python_bytes_repr()
    {
        check(::python_bytes_repr("").empty(),
              "escape empty data to empty output");
        check(::python_bytes_repr("hello") == "hello",
              "escape printable ASCII unchanged");
        check(::python_bytes_repr(" hello ") == " hello ",
              "escape spaces unchanged");
        check(::python_bytes_repr("a'b\"c") == "a'b\"c",
              "escape quotes unchanged without wrapper");
        check(::python_bytes_repr("\\") == "\\\\",
              "escape backslash");
        check(::python_bytes_repr("\n\r\t") == "\\n\\r\\t",
              "escape newline, carriage return and tab");
        check(::python_bytes_repr(std::string(1, '\0')) == "\\x00",
              "escape NUL byte");
        check(::python_bytes_repr(std::string(1, '\x0b')) == "\\x0b",
              "escape vertical tab as hex");
        check(::python_bytes_repr(std::string(1, '\x7f')) == "\\x7f",
              "escape DEL byte");
        check(::python_bytes_repr(std::string(1, static_cast<char>(0x80))) == "\\x80",
              "escape high byte lowercase");
        check(::python_bytes_repr(std::string(1, static_cast<char>(0xff))) == "\\xff",
              "escape 255 lowercase");

        std::string combined = "A";
        combined += static_cast<char>(0);
        combined += "B";
        combined += static_cast<char>(0x80);
        combined += '\\';
        combined += '\n';
        combined += '\t';

        std::string expected = "A\\x00B\\x80";
        expected += "\\\\";
        expected += "\\n";
        expected += "\\t";
        check(::python_bytes_repr(combined) == expected,
              "escape a mixed printable and control sequence");
    }

    void run_tests()
    {
        test_process_all_starts();
        test_process_short_data();
        test_process_empty_data();
        test_process_one_char();
        test_process_exact_maxl();
        test_process_skip_filter();
        test_process_trailing_suffix();
        test_process_ascii();
        test_process_non_ascii();
        test_process_stats();
        test_process_stats_entropy();
        test_process_stats_ascii();
        test_process_file_short();
        test_process_file_empty();
        test_process_file_golden();

        test_top_order();
        test_top_amount();
        test_reserve();

        test_entropy_cache();
        test_entropy_cache_lengths();
        test_entropy_cache_exact_lengths();
        test_entropy_single_char();
        test_fast_log2();
        test_matcher();
        test_matcher_suppression_modes();
        test_python_bytes_repr();
        test_process_entropy_modes();

        test_concurrent_counts();
        test_concurrent_stats();
        test_concurrent_drop_modes();
        test_concurrent_io_policies();
#if defined(SUBSTRINGS_THREAD_SPLIT)
        test_concurrent_thread_split();
#endif
        test_tune_on_size();
        test_make_plan();
        test_make_plan_small_file();
        test_default_procs_count();
        test_slice_single_chunk();
        test_slice_two_chunks();
        test_slice_three_chunks();
        test_tune_and_slice_exact_maxl();
    }
}

int main(int argc, char* argv[])
{
    bool verbose = false;
    for (int i = 1; i < argc; ++i)
    {
        if (std::string_view(argv[i]) == "--verbose")
            verbose = true;
    }

    run_tests();

    std::cout << '\n'
              << checks << " checks, "
              << failures << " failures\n";

    if (verbose)
        std::cout << "Run with SUBSTRINGS_BUILD_TESTS=ON and the Debug configuration.\n";

    return failures == 0 ? 0 : 1;
}
