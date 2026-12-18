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

#include <ranges>
#include <fstream>
#include <thread>
#include <algorithm>
#include <mutex>
#include <deque>
#include <condition_variable>
#include <exception>
#include <stdexcept>
#include <taskflow/taskflow.hpp>
#include <taskflow/algorithm/for_each.hpp>
#include "Substrings.hpp"
#include "EntropyCache.hpp"
#include "Matcher.hpp"
#include "system.hpp"
#include "cli.hpp"
#include "timing.hpp"

using namespace std;
using namespace substrings;

Substrings::Substrings(size_t minl_, size_t maxl_, unsigned to_skip_, bool exact_)
    : minl(std::max<std::size_t>(minl_, 1))
    , maxl(std::max<std::size_t>(maxl_, std::max<std::size_t>(minl_, 1)))
    , to_skip(to_skip_ == 0 ? 1u : to_skip_)
    , exact(exact_)
{}

Substrings::~Substrings() {}

ScanStats Substrings::process_file(const string& path, bool ascii, bool filter)
{
    {
        ifstream f(path, ios::in | ios::binary);
        if (!f)
            throw runtime_error("Cannot open file: " + path);
        const auto sz = filesystem::file_size(path);
        if (sz > static_cast<std::uintmax_t>(numeric_limits<streamsize>::max()))
            throw runtime_error("File is too large to read: " + path);
        string fdata(static_cast<size_t>(sz), '\0');
        if (sz != 0 && !f.read(fdata.data(), static_cast<streamsize>(sz)))
            throw runtime_error("Cannot read file: " + path);
        sdata.swap(fdata);
    }
    return process(sdata, ascii, filter);
}

ScanStats Substrings::process(DataView data, bool ascii, bool filter, size_t start_limit)
{
    ScanStats stats;
    EntropyCache ecache(exact);
    keys.clear();
    if (data.length() < minl)
        return stats;

    // Every start position with at least `minl` bytes left is a candidate.
    // A chunk passes a smaller `start_limit` so that windows are counted once.
    const size_t total_starts = data.length() - minl + 1;
    const size_t starts = min(start_limit, total_starts);
    if (starts == 0)
        return stats;
    stats.starts = starts;

    auto skip = [this](auto i) { return i % to_skip == 0; };
    for (size_t start : views::iota(size_t{0}, starts))
    {
        const size_t max_len = min(maxl, data.length() - start);
        for (size_t length : views::iota(minl, max_len + 1) | views::filter(skip))
        {
            ++stats.probes;
            DataView subd = data.substr(start, length);
            if (ascii && !is_ascii(subd)) {
                ++stats.ascii_rejected;
                break; // a longer window has the same non-ascii prefix
            }
            if (filter) {
                float ent = ecache.estimate(subd, start, static_cast<unsigned>(length));
                if (ent >= MAX_ENT || ent <= MIN_ENT) {
                    ++stats.entropy_rejected;
                    if (exact)
                        continue; // exact mode: a longer window may still pass
                    break;        // fast mode: prune all longer windows at this start
                }
            }
            keys[subd]++;
        }
    }

    stats.keys = keys.size();
    for (const auto& [key, value] : keys)
        stats.occurrences += value;
    return stats;
}

////////////////////////////////////////////////////////////////////////////////

SubstringsConcurrent::SubstringsConcurrent(size_t minl, size_t maxl, unsigned to_skip, unsigned drop_volume, size_t amount, bool exact) :
    Substrings(minl, maxl, to_skip, exact)
    , amount(amount)
    , drop_volume(drop_volume)
    , trunc_cnt(0)
{
    ram_size = get_ram_size();
}

SubstringsConcurrent::~SubstringsConcurrent() {}

generator_ns::generator<ResultEl> SubstringsConcurrent::top_c()
{
    run_stats.top = TopStats{};
    prune();
    top_w(result, rkeys, amount);
    run_stats.top.pool = result.size();
    Matcher matcher(MATCH_RATIO);
    for (const auto& i :
        result
        | views::filter(
            [&](const auto& i)
            {
                ++run_stats.top.examined;
                const bool match = matcher.get_close_matches(i.first);
                if (exact) {
                    if (match) {
                        ++run_stats.top.suppressed;
                        return false;
                    }
                    matcher.append(i.first); // only accepted candidates are compared later
                    ++run_stats.top.accepted;
                    return true;
                }
                // Fast mode keeps the historical suppression set: rejected
                // candidates also suppress later candidates.
                matcher.append(i.first);
                if (match) {
                    ++run_stats.top.suppressed;
                    return false;
                }
                ++run_stats.top.accepted;
                return true;
            }
        )
        | views::take(amount))
        co_yield i;
}

namespace
{
    // process_c() treats 0 as "use the library default".
    unsigned resolved_procs_count(unsigned procs_count)
    {
        return procs_count != 0 ? procs_count : default_procs_count();
    }
}

unsigned substrings::default_procs_count()
{
    return max(perf_logical_cores() * DFLT_THREADS_MULT, 1u);
}

unsigned substrings::io_stream_cap()
{
    const unsigned cores = cpu_topology().physical_cores;
    return min(IO_STREAM_CAP_MAX, max(1u, cores / 2u));
}

SubstringsConcurrent::Plan SubstringsConcurrent::make_plan(const string& path, size_t scale,
                                                           unsigned procs_count, IoPolicy io_policy)
{
    return make_plan_impl(path, scale, procs_count, 0, io_policy);
}

SubstringsConcurrent::Plan SubstringsConcurrent::make_plan_impl(const string& path, size_t scale,
                                                               unsigned procs_count,
                                                               unsigned io_streams,
                                                               IoPolicy io_policy)
{
    Plan plan;
    plan.requested_policy = io_policy;
    plan.exact = exact;

    procs_count = resolved_procs_count(procs_count);

    // Chunking is fixed by the machine and the RAM budget, not by the requested
    // worker count. tune_on_size() derives the chunk size from the pool below,
    // so the per-chunk frequency filter sees the same slices for x1, x2 or x3.
    const unsigned chunk_pool = max(1u, perf_logical_cores() * DFLT_CHUNKS_PER_CORE);
    const unsigned drop_before = drop_volume;
    const auto estms = tune_on_size(path, chunk_pool, static_cast<unsigned>(scale));

    plan.file_size = estms.psize * estms.dv + estms.md;
    plan.chunk_pool = estms.pool_size;
    plan.chunks = estms.psize;
    plan.chunk_bytes = estms.dv;
    plan.tail_bytes = estms.md;
    plan.drop_volume = drop_volume;
    plan.drop_forced_off = drop_before != 0 && drop_volume == 0;

    plan.workers = static_cast<unsigned>(
        max<size_t>(1, min<size_t>(procs_count, plan.chunks)));

    // Probe the device only when the policy depends on it. The benchmark-only
    // split entry point passes explicit stream counts and would otherwise pay
    // for a device probe on every measured run.
    if (io_streams == 0 || io_policy == IoPolicy::Auto)
        plan.device = detect_device_type(path);

    plan.io_policy = io_policy;
    if (io_policy == IoPolicy::Auto)
    {
        plan.io_policy =
            plan.device == DeviceType::Rotational ? IoPolicy::Sequential :
            plan.device == DeviceType::NonRotational ? IoPolicy::Parallel :
                                                       IoPolicy::Sequential;
    }

    // io_streams != 0 is the benchmark-only split entry point; a release run
    // lets the policy choose the stream count.
    if (io_streams != 0)
        plan.streams = static_cast<unsigned>(min<size_t>(io_streams, plan.chunks));
    else if (plan.io_policy == IoPolicy::Parallel)
        plan.streams = static_cast<unsigned>(
            max<size_t>(1, min<size_t>(plan.workers,
                plan.device == DeviceType::Rotational ? size_t{1} : io_stream_cap())));
    else
        plan.streams = 1;
    plan.streams = static_cast<unsigned>(
        max<size_t>(1, min<size_t>(plan.streams, plan.chunks)));

    if (plan.io_policy == IoPolicy::Parallel && plan.streams == plan.workers)
        plan.queue_limit = 0;
    else if (plan.streams == 1)
        plan.queue_limit = static_cast<unsigned>(
            min<size_t>(4, max<size_t>(2, plan.workers)));
    else
        plan.queue_limit = static_cast<unsigned>(
            min<size_t>(8, max<size_t>(2, 2 * plan.streams)));
    plan.queue_limit = static_cast<unsigned>(
        min<size_t>(plan.queue_limit, plan.chunks));

    plan.ram_size = ram_size;
    if (ram_size != 0)
    {
        plan.chunk_budget = ram_size / WORK_MEM_DIV;
        plan.merged_budget = ram_size / KEYS_MEM_DIV;
        plan.truncate_threshold = plan.merged_budget / RKEY_COST;
    }
    return plan;
}

void SubstringsConcurrent::process_c(const string& path, bool ascii, bool filter, size_t scale,
                                     unsigned procs_count, IoPolicy io_policy)
{
    const Plan plan = make_plan(path, scale, procs_count, io_policy);
    process_c_impl(path, ascii, filter, plan);
}

void SubstringsConcurrent::process_c(const string& path, bool ascii, bool filter, const Plan& plan)
{
    process_c_impl(path, ascii, filter, plan);
}

#if defined(SUBSTRINGS_THREAD_SPLIT)
// Bench-only entry point: the CPU worker count and the number of independent
// input streams are requested separately. io_streams = 0 keeps the default
// layout of the selected policy.
void SubstringsConcurrent::process_c(const string& path, bool ascii, bool filter, size_t scale,
                                     const ThreadPlan& plan, IoPolicy io_policy)
{
    const Plan resolved = make_plan_impl(path, scale, plan.workers, plan.io_streams, io_policy);
    process_c_impl(path, ascii, filter, resolved);
}
#endif

void SubstringsConcurrent::process_c_impl(const string& path, bool ascii, bool filter,
                                          const Plan& plan)
{
    run_stats = RunStats{};
    run_stats.file_size = plan.file_size;
    run_stats.chunks = plan.chunks;

    const auto calculation_start = chrono::steady_clock::now();

    const Estimations estms{plan.chunks, plan.chunk_bytes, plan.tail_bytes, plan.chunk_pool};

    ProgressIndicator indicator(plan.chunks, !quiet && !no_progress);
    mutex accmtx;

    indicator.display(ProgressIndicator::Phase::Begin);

    struct ChunkInfo
    {
        size_t index;
        size_t start;
        size_t end;
        size_t start_limit;
    };

    struct PendingChunk
    {
        ChunkInfo chunk;
        string data;
        double read_ms;
    };

    vector<ChunkInfo> chunks;
    chunks.reserve(estms.psize);
    for (const auto& [ino, rng] : slice(estms, maxl))
    {
        // Adjacent chunks share their boundary start position. A chunk that is
        // not the last one counts only its own start positions, while the last
        // chunk counts through the file's final (possibly short) window.
        size_t start_limit = numeric_limits<size_t>::max();
        if (estms.psize > 1)
        {
            if (ino == 0)
                start_limit = estms.dv > maxl ? estms.dv - maxl : 0;
            else if (ino + 1 < estms.psize)
                start_limit = estms.dv;
        }
        chunks.push_back({ino, rng.first, rng.second, start_limit});
    }

    auto read_chunk = [&](ifstream& file, const ChunkInfo& chunk) -> string
    {
        const size_t length = chunk.end - chunk.start;
        string tdata(length, '\0');
        if (length == 0)
            return tdata;

        file.clear();
        file.seekg(static_cast<streamoff>(chunk.start));
        if (!file.read(tdata.data(), static_cast<streamsize>(length)))
            throw runtime_error("Cannot read file: " + path);
        return tdata;
    };

    auto process_chunk = [&](const ChunkInfo& chunk, string tdata, double read_ms)
    {
        SubstringsConcurrent subs(minl, maxl, to_skip, drop_volume, amount, exact);
        const auto process_start = chrono::steady_clock::now();
        const ScanStats chunk_stats = subs.process(tdata, ascii, filter, chunk.start_limit);
        const double process_ms =
            milliseconds_between(process_start, chrono::steady_clock::now());

        {
            scoped_lock lock(accmtx);
            run_stats.scan.add(chunk_stats);
            subs.accumulate(rkeys, run_stats.merge);
            run_stats.read_ms += read_ms;
            run_stats.process_ms += process_ms;
            if (!exact && drop_volume && ++trunc_cnt >= TRUNC_EVERY)
            {
                trunc_cnt = 0;
                truncate();
            }
        }

        indicator.update(chunk.index);
        indicator.display();
    };

    const size_t worker_count = plan.workers;
    const size_t stream_count = plan.streams;
    const IoPolicy policy = plan.io_policy;

    if (policy == IoPolicy::Parallel && stream_count == worker_count)
    {
        // SSD/NVMe: every worker has its own stream and owns a contiguous range
        // of chunks, so reads are independent and no I/O mutex is needed.
        tf::Executor executor(worker_count);
        tf::Taskflow taskflow;

        taskflow.for_each_index(size_t{0}, worker_count, size_t{1}, [&](size_t worker)
        {
            const size_t begin = chunks.size() * worker / worker_count;
            const size_t end = chunks.size() * (worker + 1) / worker_count;

            ifstream file(path, ios::in | ios::binary);
            if (!file)
                throw runtime_error("Cannot open file: " + path);

            for (size_t i = begin; i < end; ++i)
            {
                const auto read_start = chrono::steady_clock::now();
                string tdata = read_chunk(file, chunks[i]);
                const double read_ms =
                    milliseconds_between(read_start, chrono::steady_clock::now());
                process_chunk(chunks[i], std::move(tdata), read_ms);
            }
        });

        executor.run(taskflow).get();
    }
    else
    {
        // One or more readers own their streams and feed a bounded prefetch
        // queue; workers consume it. With a single reader this is the HDD
        // (sequential) layout: reads stay in file order but overlap with CPU
        // work. With several readers the stream count is decoupled from the
        // worker count, which is what the split-thread benchmark measures.
        const size_t queue_limit = plan.queue_limit;

        mutex queue_mtx;
        condition_variable queue_cv, space_cv;
        deque<PendingChunk> queue;
        bool done = false;
        bool aborted = false;
        size_t active_readers = stream_count;
        exception_ptr reader_error;

        auto reader_body = [&](size_t begin, size_t end)
        {
            try
            {
                ifstream file(path, ios::in | ios::binary);
                if (!file)
                    throw runtime_error("Cannot open file: " + path);

                for (size_t i = begin; i < end; ++i)
                {
                    {
                        unique_lock lock(queue_mtx);
                        space_cv.wait(lock, [&]()
                        {
                            return queue.size() < queue_limit || aborted;
                        });
                        if (aborted)
                            break;
                    }

                    const auto read_start = chrono::steady_clock::now();
                    string tdata = read_chunk(file, chunks[i]);
                    const double read_ms =
                        milliseconds_between(read_start, chrono::steady_clock::now());

                    {
                        lock_guard lock(queue_mtx);
                        if (aborted)
                            break;
                        queue.push_back({chunks[i], std::move(tdata), read_ms});
                    }
                    queue_cv.notify_one();
                }
            }
            catch (...)
            {
                lock_guard lock(queue_mtx);
                if (!reader_error)
                    reader_error = current_exception();
            }

            {
                lock_guard lock(queue_mtx);
                if (--active_readers == 0)
                    done = true;
            }
            queue_cv.notify_all();
        };

        vector<thread> readers;
        readers.reserve(stream_count);
        for (size_t r = 0; r < stream_count; ++r)
        {
            const size_t begin = chunks.size() * r / stream_count;
            const size_t end = chunks.size() * (r + 1) / stream_count;
            readers.emplace_back(reader_body, begin, end);
        }

        tf::Executor executor(worker_count);
        tf::Taskflow taskflow;

        taskflow.for_each_index(size_t{0}, worker_count, size_t{1}, [&](size_t)
        {
            while (true)
            {
                PendingChunk item;
                {
                    unique_lock lock(queue_mtx);
                    queue_cv.wait(lock, [&]()
                    {
                        return !queue.empty() || done || aborted;
                    });
                    if (queue.empty())
                        break;

                    item = std::move(queue.front());
                    queue.pop_front();
                }

                space_cv.notify_one();
                process_chunk(item.chunk, std::move(item.data), item.read_ms);
            }
        });

        try
        {
            executor.run(taskflow).get();
        }
        catch (...)
        {
            {
                lock_guard lock(queue_mtx);
                aborted = true;
                done = true;
            }
            space_cv.notify_all();
            queue_cv.notify_all();
            for (auto& reader : readers)
                reader.join();
            throw;
        }

        for (auto& reader : readers)
            reader.join();
        if (reader_error)
            rethrow_exception(reader_error);
    }

    prune();
    run_stats.calculation_ms =
        milliseconds_between(calculation_start, chrono::steady_clock::now());
    indicator.display(ProgressIndicator::Phase::End);
}

void SubstringsConcurrent::accumulate(ReducedKeys& rkeys, MergeStats& merge)
{
    for (const auto& [key, value] : keys)
    {
        // Exact mode keeps every occurrence. Fast mode keeps the historical
        // per-chunk filter, which is what bounds memory and insertion cost.
        if (exact || value > drop_volume)
            rkeys[key] += value;
        else
            ++merge.dropped_keys;
    }
    merge.peak_keys = max(merge.peak_keys, rkeys.size());
}

void SubstringsConcurrent::prune()
{
    // Exact mode never discards rare keys. In fast mode the per-chunk filter
    // above already removes rare keys; this global pass is only a safety net.
    const auto before = rkeys.size();
    run_stats.merge.before_prune_keys = before;
    if (exact || drop_volume == 0)
    {
        run_stats.merge.final_keys = before;
        return;
    }
    erase_if(rkeys, [this](const auto& i) { return i.second <= drop_volume; });
    run_stats.merge.pruned_keys += before - rkeys.size();
    run_stats.merge.final_keys = rkeys.size();
}

SubstringsConcurrent::Estimations SubstringsConcurrent::tune_on_size(const string& path, unsigned pool_size, unsigned scale)
{
    const auto fsize = filesystem::file_size(path);
    if (pool_size == 0)
        pool_size = 1;
    if (fsize / pool_size <= maxl) {
        pool_size = 1;
        scale = 1;
    }
    else if (!scale) {
        if (ram_size) {
            auto ram = ram_size / WORK_MEM_DIV;
            scale = max(
                DFLT_SCALE,
                static_cast<unsigned>((fsize * (maxl - minl + 1) * KEY_COST) / (ram * to_skip))
            );
        }
        else
            scale = pool_size;
    }
    size_t psize = static_cast<size_t>(pool_size) * scale;
    if (psize == 0)
        psize = 1;
    size_t dv = fsize / psize;
    if (dv < maxl) {
        psize = fsize / maxl;
        if (psize == 0) {
            // The file is shorter than maxl: one chunk, no truncation.
            psize = 1;
            dv = fsize;
        }
        else {
            dv = maxl;
        }
        drop_volume = 0;
    }
    // fsize == psize * dv + md by construction, in every branch above.
    size_t md = fsize - psize * dv;
    return { psize, dv, md, pool_size };
}

void SubstringsConcurrent::truncate()
{
    const auto vol = calc_reserve();
    const auto sz = rkeys.size();
    if (vol == 0 || sz == 0 || vol >= sz / 2)
        return;
    if (sz < (ram_size / KEYS_MEM_DIV) / RKEY_COST)
        return;

    // Deterministic: keep the most frequent half, but never fewer than the
    // result pool needs. The key is the tie-breaker, so the surviving set does
    // not depend on hash-map iteration order or on the order in which chunks
    // were merged. Pruning gradually avoids the old cliff where crossing the
    // threshold erased ~177M entries down to a few thousand in one pass.
    const size_t keep = min(sz, max(vol, sz / 2));
    const size_t remove_count = sz - keep;

    vector<const ReducedKeys::value_type*> entries;
    entries.reserve(sz);
    for (const auto& item : rkeys)
        entries.push_back(&item);

    nth_element(entries.begin(), entries.begin() + remove_count, entries.end(),
        [](const auto* l, const auto* r)
        {
            if (l->second != r->second)
                return l->second < r->second;
            return l->first < r->first;
        });

    for (size_t i = 0; i < remove_count; ++i)
    {
        Data key = entries[i]->first;
        rkeys.erase(key);
    }
    ++run_stats.merge.truncations;
    run_stats.merge.truncated_keys += remove_count;
}
