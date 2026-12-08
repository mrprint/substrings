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
#include "timeit.hpp"

using namespace std;
using namespace substrings;

Substrings::Substrings(size_t minl_, size_t maxl_, unsigned to_skip_, bool exact_)
    : minl(std::max<std::size_t>(minl_, 1))
    , maxl(std::max<std::size_t>(maxl_, std::max<std::size_t>(minl_, 1)))
    , to_skip(to_skip_ == 0 ? 1u : to_skip_)
    , exact(exact_)
{}

Substrings::~Substrings() {}

void Substrings::process_file(const string& path, bool ascii, bool filter)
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
    process(sdata, ascii, filter);
}

void Substrings::process(DataView data, bool ascii, bool filter, size_t start_limit)
{
    EntropyCache ecache(exact);
    keys.clear();
    if (data.length() < minl)
        return;

    // Every start position with at least `minl` bytes left is a candidate.
    // A chunk passes a smaller `start_limit` so that windows are counted once.
    const size_t total_starts = data.length() - minl + 1;
    const size_t starts = min(start_limit, total_starts);
    if (starts == 0)
        return;

    auto skip = [this](auto i) { return i % to_skip == 0; };
    for (size_t start : views::iota(size_t{0}, starts))
    {
        const size_t max_len = min(maxl, data.length() - start);
        for (size_t length : views::iota(minl, max_len + 1) | views::filter(skip))
        {
            DataView subd = data.substr(start, length);
            if (ascii && !is_ascii(subd))
                break; // a longer window has the same non-ascii prefix
            if (filter) {
                float ent = ecache.estimate(subd, start, static_cast<unsigned>(length));
                if (ent >= MAX_ENT || ent <= MIN_ENT) {
                    if (exact)
                        continue; // exact mode: a longer window may still pass
                    break;        // fast mode: prune all longer windows at this start
                }
            }
            keys[subd]++;
        }
    }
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
    prune();
    top_w(result, rkeys, amount);
    Matcher matcher(MATCH_RATIO);
    for (const auto& i :
        result
        | views::filter(
            [&](const auto& i)
            {
                const bool match = matcher.get_close_matches(i.first);
                if (exact) {
                    if (match)
                        return false;
                    matcher.append(i.first); // only accepted candidates are compared later
                    return true;
                }
                // Fast mode keeps the historical suppression set: rejected
                // candidates also suppress later candidates.
                matcher.append(i.first);
                return !match;
            }
        )
        | views::take(amount))
        co_yield i;
}

void SubstringsConcurrent::process_c(const string& path, bool ascii, bool filter, size_t scale,
                                     unsigned procs_count, IoPolicy io_policy)
{
    TimeIt time_it("Calculation time is");

    if (procs_count == 0)
        procs_count = max(thread::hardware_concurrency() * 2, 1u);
    const auto estms = tune_on_size(path, procs_count, static_cast<unsigned>(scale));

    ProgressIndicator indicator(estms.psize);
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

    auto process_chunk = [&](const ChunkInfo& chunk, string tdata)
    {
        SubstringsConcurrent subs(minl, maxl, to_skip, drop_volume, amount, exact);
        subs.process(tdata, ascii, filter, chunk.start_limit);

        {
            scoped_lock lock(accmtx);
            subs.accumulate(rkeys);
            if (!exact && drop_volume && ++trunc_cnt >= TRUNC_EVERY)
            {
                trunc_cnt = 0;
                truncate();
            }
        }

        indicator.update(chunk.index);
        indicator.display();
    };

    IoPolicy policy = io_policy;
    if (policy == IoPolicy::Auto)
    {
        const DeviceType device = detect_device_type(path);
        if (device == DeviceType::Rotational)
            policy = IoPolicy::Sequential;
        else if (device == DeviceType::NonRotational)
            policy = IoPolicy::Parallel;
        else if (estms.dv >= IO_PARALLEL_THRESHOLD ||
                 estms.psize <= estms.pool_size)
            policy = IoPolicy::Parallel;
        else
            policy = IoPolicy::Sequential;
    }

    const size_t worker_count =
        max<size_t>(1, min<size_t>(static_cast<size_t>(estms.pool_size), chunks.size()));

    if (policy == IoPolicy::Parallel)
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
                process_chunk(chunks[i], read_chunk(file, chunks[i]));
        });

        executor.run(taskflow).get();
    }
    else
    {
        // HDD: one reader reads chunks in file order, workers consume a bounded
        // prefetch queue. I/O therefore stays sequential, but overlaps with CPU work.
        const size_t queue_limit = min<size_t>(4, max<size_t>(2, worker_count));

        mutex queue_mtx;
        condition_variable queue_cv, space_cv;
        deque<PendingChunk> queue;
        bool done = false;
        bool aborted = false;
        exception_ptr reader_error;

        thread reader([&]()
        {
            try
            {
                ifstream file(path, ios::in | ios::binary);
                if (!file)
                    throw runtime_error("Cannot open file: " + path);

                for (const auto& chunk : chunks)
                {
                    {
                        unique_lock lock(queue_mtx);
                        space_cv.wait(lock, [&]()
                        {
                            return queue.size() < queue_limit || aborted;
                        });
                        if (aborted)
                            return;
                    }

                    string tdata = read_chunk(file, chunk);

                    {
                        lock_guard lock(queue_mtx);
                        if (aborted)
                            return;
                        queue.push_back({chunk, std::move(tdata)});
                    }
                    queue_cv.notify_one();
                }

                {
                    lock_guard lock(queue_mtx);
                    done = true;
                }
                queue_cv.notify_all();
            }
            catch (...)
            {
                {
                    lock_guard lock(queue_mtx);
                    reader_error = current_exception();
                    done = true;
                }
                queue_cv.notify_all();
            }
        });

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
                process_chunk(item.chunk, std::move(item.data));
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
            reader.join();
            throw;
        }

        reader.join();
        if (reader_error)
            rethrow_exception(reader_error);
    }

    prune();
    indicator.display(ProgressIndicator::Phase::End);
}

void SubstringsConcurrent::accumulate(ReducedKeys& rkeys)
{
    for (const auto& [key, value] : keys)
    {
        // Exact mode keeps every occurrence. Fast mode keeps the historical
        // per-chunk filter, which is what bounds memory and insertion cost.
        if (exact || value > drop_volume)
            rkeys[key] += value;
    }
}

void SubstringsConcurrent::prune()
{
    // Exact mode never discards rare keys. In fast mode the per-chunk filter
    // above already removes rare keys; this global pass is only a safety net.
    if (exact || drop_volume == 0)
        return;
    erase_if(rkeys, [this](const auto& i) { return i.second <= drop_volume; });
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
                static_cast<unsigned>((fsize * (maxl - minl + 1) * (sizeof(WorkEl) * 5 / 4)) / (ram * to_skip))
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
    if (sz < (ram_size / KEYS_MEM_DIV) / ((sizeof(ResultEl) * 5 / 4) + (minl + maxl) / 2))
        return;

    if (!exact) {
        // Historical fast path: an approximate frequency threshold. It can
        // free more entries than requested, including wiping the map when all
        // frequencies are equal.
        size_t minv = numeric_limits<size_t>::max();
        size_t maxv = 0;
        for (const auto& i : rkeys)
        {
            if (i.second < minv)
                minv = i.second;
            if (i.second > maxv)
                maxv = i.second;
        }
        const auto lbnd = (maxv - minv) / sz * (sz - vol) + minv;
        erase_if(rkeys, [=](const auto& i) { return i.second <= lbnd; });
        return;
    }

    // Exact mode: keep exactly the `keep` most frequent entries instead of
    // erasing every entry at or below an integer threshold.
    const size_t keep = min(vol, sz);
    const size_t remove_count = sz - keep;

    vector<const ReducedKeys::value_type*> entries;
    entries.reserve(sz);
    for (const auto& item : rkeys)
        entries.push_back(&item);

    nth_element(entries.begin(), entries.begin() + remove_count, entries.end(),
        [](const auto* l, const auto* r) { return l->second < r->second; });

    for (size_t i = 0; i < remove_count; ++i)
    {
        Data key = entries[i]->first;
        rkeys.erase(key);
    }
}
