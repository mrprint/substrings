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
#include <cstdint>
#include <filesystem>
#include <format>
#include <iomanip>
#include <iostream>
#include <limits>
#include <string>
#include <system_error>
#include <cxxopts.hpp>
#include "cli.hpp"

using namespace std;

std::string input_file;
std::int64_t top;
std::int64_t lmin, lmax;
std::int64_t scale;
unsigned skip, drop;
bool ascii;
bool nofilter;
bool exact;
bool stats_detail;
bool quiet;
bool no_progress;
substrings::IoPolicy io_policy = substrings::IoPolicy::Auto;

bool handle_args(int argc, char* argv[])
{
    cxxopts::Options options("substrings", "The tool designed to find the most frequently occurring sequences in a gigabyte binary file");
    options.add_options()
        ("input", "Input file", cxxopts::value<string>())
        ("t,top", format("Amount of values to get ( 0 < x < {} )", numeric_limits<unsigned>::max()), cxxopts::value<int64_t>()->default_value("30"))
        ("m,min", format("Minimal length of strings to search ( 6 < x < {} )", numeric_limits<unsigned>::max()), cxxopts::value<int64_t>()->default_value("15"))
        ("x,max", format("Maximal length of strings to search ( min < x < {} )", numeric_limits<unsigned>::max()), cxxopts::value<int64_t>()->default_value("30"))
        ("k,skip", format("Lengths to skip for probing step ( 0 < x < {} )", numeric_limits<unsigned>::max()), cxxopts::value<unsigned>()->default_value("3"))
        ("d,drop", format("Maximal volume of occurences to not accumulate ( 0 <= x < {} )", numeric_limits<unsigned>::max()), cxxopts::value<unsigned>()->default_value("1"))
        ("a,ascii", "Search for ascii strings only", cxxopts::value<bool>()->default_value("false"))
        ("f,nofilter", "Do not prefilter by entropy index", cxxopts::value<bool>()->default_value("false"))
        ("e,exact", "Exact mode: implies --skip 1, --drop 0 and --nofilter", cxxopts::value<bool>()->default_value("false"))
        ("s,scale", "Multi-threaded load scaling factor. Using 0 means trying to calculate it heuristically", cxxopts::value<int64_t>()->default_value("0"))
        ("io-policy", "I/O policy: auto, parallel or sequential", cxxopts::value<string>()->default_value("auto"))
        ("stats", "Print detailed run statistics to stderr", cxxopts::value<bool>()->default_value("false"))
        ("q,quiet", "Suppress progress and run reports, leaving only results on stdout", cxxopts::value<bool>()->default_value("false"))
        ("no-progress", "Do not print the progress indicator", cxxopts::value<bool>()->default_value("false"));

    auto print_desc = [&]() { cerr << options.help() << endl; };

    try {
        options.parse_positional("input");
        auto result = options.parse(argc, argv);

        input_file = result["input"].as<string>();
        top = result["top"].as<int64_t>();
        lmin = result["min"].as<int64_t>();
        lmax = result["max"].as<int64_t>();
        skip = result["skip"].as<unsigned>();
        drop = result["drop"].as<unsigned>();
        ascii = result["ascii"].as<bool>();
        nofilter = result["nofilter"].as<bool>();
        exact = result["exact"].as<bool>();
        scale = result["scale"].as<int64_t>();
        stats_detail = result["stats"].as<bool>();
        quiet = result["quiet"].as<bool>();
        no_progress = result["no-progress"].as<bool>();

        if (exact) {
            // Exact mode needs every length, every occurrence, and no entropy
            // prefilter. Explicit conflicting values are rejected rather than
            // silently ignored.
            if (result.count("skip") > 0 && skip != 1u) {
                cerr << "error: --exact requires --skip 1\n";
                print_desc();
                return false;
            }
            if (result.count("drop") > 0 && drop != 0u) {
                cerr << "error: --exact requires --drop 0\n";
                print_desc();
                return false;
            }
            skip = 1;
            drop = 0;
            nofilter = true;
        }

        const string policy = result["io-policy"].as<string>();
        if (policy == "auto")
            io_policy = substrings::IoPolicy::Auto;
        else if (policy == "parallel")
            io_policy = substrings::IoPolicy::Parallel;
        else if (policy == "sequential")
            io_policy = substrings::IoPolicy::Sequential;
        else {
            print_desc();
            return false;
        }

        const auto max_unsigned = static_cast<std::int64_t>(numeric_limits<unsigned>::max());
        std::error_code ec;
        const bool regular_file = filesystem::is_regular_file(input_file, ec);
        if (input_file.empty() ||
            ec ||
            !regular_file ||
            top < 1 || top > max_unsigned ||
            lmin < 7 || lmax < lmin || lmax > max_unsigned ||
            skip < 1 ||
            scale < 0 || scale > max_unsigned)
        {
            print_desc();
            return false;
        }
    }
    catch (cxxopts::exceptions::exception&) {
        print_desc();
        return false;
    }
    return true;
}

void ProgressIndicator::display(Phase phase)
{
    if (!enabled)
        return;
    unique_lock lock(mtx, defer_lock);
    if (!lock.try_lock())
        return;
    if (phase == Phase::Work) {
        if (!updated)
            return;
        cerr << "\b\b\b\b";
        cerr << setfill(' ') << setw(3) << percent << '%';
        cerr.flush();
        updated = false;
    }
    else if (phase == Phase::Begin) {
        cerr << "  0%";
        cerr.flush();
    }
    else if (phase == Phase::End) {
        cerr << "\b\b\b\b100%" << endl;
        updated = false;
    }
}

namespace
{
    std::string format_bytes(std::size_t bytes)
    {
        static constexpr const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
        constexpr std::size_t unit_count = sizeof(units) / sizeof(units[0]);
        std::size_t unit = 0;
        double value = static_cast<double>(bytes);
        while (value >= 1024.0 && unit + 1 < unit_count)
        {
            value /= 1024.0;
            ++unit;
        }
        if (unit == 0)
            return std::format("{} B", bytes);
        return std::format("{:.2f} {}", value, units[unit]);
    }

    std::string format_duration(double ms)
    {
        if (ms < 0.0)
            ms = 0.0;
        if (ms < 60000.0)
            return std::format("{:.3f} s", ms / 1000.0);

        const auto total = static_cast<unsigned long long>(ms / 1000.0 + 0.5);
        const auto hours = total / 3600;
        const auto minutes = (total % 3600) / 60;
        const auto seconds = total % 60;
        if (hours != 0)
            return std::format("{} h {} min {} s", hours, minutes, seconds);
        return std::format("{} min {} s", minutes, seconds);
    }

    std::string format_rate(std::size_t bytes, double ms)
    {
        if (ms <= 0.0)
            return "n/a";
        const double rate = static_cast<double>(bytes) * 1000.0 / ms;
        return format_bytes(static_cast<std::size_t>(rate)) + "/s";
    }

    // Probed lengths are the multiples of skip inside [minl, maxl]. The list
    // is shortened for very wide ranges so the header stays readable.
    std::string format_lengths()
    {
        if (skip == 0)
            return "none";

        const auto span = static_cast<std::int64_t>(skip);
        const auto first =
            static_cast<std::size_t>((lmin + span - 1) / span) * skip;
        const auto last = static_cast<std::size_t>(lmax / span) * skip;
        if (first > last)
            return std::format("none in {}..{} (step {})", lmin, lmax, skip);

        const auto count = (last - first) / skip + 1;
        if (count <= 8)
        {
            std::string out;
            for (auto length = first; length <= last; length += skip)
            {
                if (!out.empty())
                    out += ", ";
                out += std::to_string(length);
            }
            return out;
        }

        return std::format("{}, {}, {}, ... , {}, {}, {} ({} lengths)",
                           first, first + skip, first + 2 * skip,
                           last - 2 * skip, last - skip, last, count);
    }

    const char* policy_name(substrings::IoPolicy policy)
    {
        switch (policy)
        {
        case substrings::IoPolicy::Parallel:
            return "parallel";
        case substrings::IoPolicy::Sequential:
            return "sequential";
        default:
            return "auto";
        }
    }

    const char* device_name(DeviceType device)
    {
        switch (device)
        {
        case DeviceType::Rotational:
            return "HDD";
        case DeviceType::NonRotational:
            return "SSD/NVMe";
        default:
            return "unknown media";
        }
    }
}

void print_run_header(const substrings::SubstringsConcurrent::Plan& plan)
{
    cerr << "[substrings] run\n";
    cerr << "  file          " << input_file << '\n';
    cerr << "  size          " << format_bytes(plan.file_size)
         << " (" << plan.file_size << " bytes)\n";
    cerr << "  mode          "
         << (plan.exact ? "exact (every occurrence, unbounded memory)"
                        : "fast (approximate counts)")
         << '\n';
    const std::string lengths = format_lengths();
    cerr << "  lengths       " << lengths << '\n';
    cerr << "  filters       entropy "
         << (nofilter ? "off" : "2.5..3.5 bits/byte")
         << ", ascii " << (ascii ? "on" : "off") << '\n';

    cerr << "  drop          ";
    if (plan.exact)
        cerr << "not used (exact mode)";
    else if (plan.drop_volume == 0)
        cerr << "off";
    else
        cerr << "keys with <= " << plan.drop_volume
             << " occurrences per chunk are not merged";
    cerr << '\n';
    cerr << "  top           " << top << " sequence" << (top == 1 ? "" : "s")
         << '\n';

    cerr << "  workers       " << plan.workers << " worker"
         << (plan.workers == 1 ? "" : "s") << ", " << plan.chunks
         << " chunk" << (plan.chunks == 1 ? "" : "s");
    if (plan.chunks == 1)
        cerr << " (whole file)";
    else
    {
        cerr << " (" << format_bytes(plan.chunk_bytes) << " each";
        if (plan.tail_bytes != 0)
            cerr << ", tail " << format_bytes(plan.tail_bytes);
        cerr << ")";
    }
    cerr << '\n';

    cerr << "  I/O           ";
    if (plan.requested_policy == substrings::IoPolicy::Auto)
        cerr << "auto -> " << policy_name(plan.io_policy);
    else
        cerr << policy_name(plan.io_policy);
    cerr << ", " << plan.streams << " reader" << (plan.streams == 1 ? "" : "s");
    if (plan.queue_limit != 0)
        cerr << ", prefetch " << plan.queue_limit << " chunk"
             << (plan.queue_limit == 1 ? "" : "s");
    cerr << " (" << device_name(plan.device) << ")\n";

    cerr << "  memory        ";
    if (plan.ram_size == 0)
        cerr << "RAM unknown, memory budgets unavailable\n";
    else
    {
        cerr << format_bytes(plan.ram_size) << " RAM; budgets "
             << format_bytes(plan.chunk_budget) << " live chunk maps, "
             << format_bytes(plan.merged_budget) << " merged map";
        if (plan.truncate_threshold != 0)
            cerr << " (truncation considers maps above "
                 << plan.truncate_threshold << " keys)";
        cerr << '\n';
    }

    if (lengths.starts_with("none"))
        cerr << "  note          no probed length is divisible by --skip; "
                "nothing will be counted\n";
    if (plan.drop_forced_off)
        cerr << "  note          drop filter disabled: chunks are not larger than "
                "the maximum window length\n";
    if (plan.exact)
        cerr << "  note          exact mode bypasses the usual memory budget\n";
    else
        cerr << "  note          fast mode counts are lower bounds; near-duplicates "
                "are collapsed\n";
}

void print_run_summary(const substrings::RunStats& stats, double total_ms,
                       std::size_t peak_rss, std::size_t printed)
{
    cerr << "[substrings] summary\n";
    cerr << "  total time    " << format_duration(total_ms) << '\n';
    cerr << "  calculation   " << format_duration(stats.calculation_ms) << '\n';
    cerr << "  throughput    " << format_rate(stats.file_size, stats.calculation_ms)
         << '\n';
    cerr << "  starts        " << stats.scan.starts << " start positions\n";
    cerr << "  windows       " << stats.scan.probes << " evaluated, "
         << stats.scan.occurrences << " passed filters\n";
    cerr << "  filters       " << stats.scan.entropy_rejected
         << " entropy rejected, " << stats.scan.ascii_rejected
         << " ascii stopped\n";
    cerr << "  chunk keys    " << stats.scan.keys
         << " distinct keys across chunk maps\n";
    cerr << "  merged keys   " << stats.merge.peak_keys << " peak, "
         << stats.merge.before_prune_keys << " before prune, "
         << stats.merge.final_keys << " final\n";
    if (stats.merge.truncations != 0)
        cerr << "  truncation    " << stats.merge.truncations << " pass"
             << (stats.merge.truncations == 1 ? "" : "es") << ", "
             << stats.merge.truncated_keys << " keys removed\n";
    cerr << "  drop          " << stats.merge.dropped_keys
         << " key-chunk pairs dropped, " << stats.merge.pruned_keys
         << " pruned globally\n";
    cerr << "  result        pool " << stats.top.pool << ", examined "
         << stats.top.examined << ", printed " << printed << ", suppressed "
         << stats.top.suppressed << '\n';
    if (peak_rss != 0)
        cerr << "  peak memory   " << format_bytes(peak_rss) << '\n';

    if (stats_detail)
    {
        cerr << "  chunks        " << stats.chunks << '\n';
        cerr << "  reader busy   " << format_duration(stats.read_ms)
             << " (summed over readers)\n";
        cerr << "  worker busy   " << format_duration(stats.process_ms)
             << " (summed over workers)\n";
    }

    if (stats.merge.truncations != 0)
        cerr << "  warning       merged map was truncated; fast-mode counts are "
                "approximate\n";
    if (stats.merge.dropped_keys != 0)
        cerr << "  warning       per-chunk drop filter discarded keys; counts are "
                "lower bounds\n";
}
