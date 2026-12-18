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

#if defined(_MSC_BUILD) || defined(__MINGW32__)
#include <windows.h>
#include <psapi.h>
#include <winioctl.h>
#include <filesystem>
#include <bit>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#if defined(_M_IX86) || defined(_M_X64)
#include <intrin.h>
#endif
#else
#include <cstddef>
#include <set>
#include <string>
#include <thread>
#include <vector>
#if defined(__linux__)
#include <sys/sysinfo.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <fstream>
#include <sched.h>
#else
#include <unistd.h>
#endif
#endif

#include "system.hpp"

using namespace std;

#if defined(_MSC_BUILD) || defined(__MINGW32__)

DeviceType detect_device_type(const string& path)
{
    wstring wpath;
    try {
        wpath = filesystem::path(path).wstring();
    }
    catch (...) {
        return DeviceType::Unknown;
    }

    wchar_t volume[MAX_PATH + 1] = {};
    if (!GetVolumePathNameW(wpath.c_str(), volume, MAX_PATH + 1))
        return DeviceType::Unknown;

    const wstring volume_path(volume);
    if (volume_path.size() < 2 || volume_path[1] != ':')
        return DeviceType::Unknown;

    const wstring device = L"\\\\.\\" + volume_path.substr(0, 2);
    HANDLE h = CreateFileW(
        device.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        0,
        nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return DeviceType::Unknown;

    STORAGE_PROPERTY_QUERY query{};
    query.PropertyId = StorageDeviceSeekPenaltyProperty;
    query.QueryType = PropertyStandardQuery;

    DEVICE_SEEK_PENALTY_DESCRIPTOR result{};
    DWORD bytes = 0;
    const BOOL ok = DeviceIoControl(
        h,
        IOCTL_STORAGE_QUERY_PROPERTY,
        &query,
        sizeof(query),
        &result,
        sizeof(result),
        &bytes,
        nullptr);

    CloseHandle(h);

    if (!ok || bytes < sizeof(result))
        return DeviceType::Unknown;

    return result.IncursSeekPenalty ? DeviceType::Rotational
                                    : DeviceType::NonRotational;
}

size_t get_ram_size()
{
    // Cached: the value is queried once per SubstringsConcurrent construction,
    // and those constructions can run in parallel worker threads.
    static const size_t ram_size = []() -> size_t {
        MEMORYSTATUSEX statex{};
        statex.dwLength = sizeof(statex);
        if (!GlobalMemoryStatusEx(&statex))
            return 0;
        return static_cast<size_t>(statex.ullTotalPhys);
    }();
    return ram_size;
}

size_t peak_rss_size()
{
    PROCESS_MEMORY_COUNTERS counters{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
        return 0;
    return static_cast<size_t>(counters.PeakWorkingSetSize);
}

namespace {

#if defined(_M_IX86) || defined(_M_X64)
    // Core type of a logical processor according to CPUID leaf 0x1F
    // ("Hybrid-capable CPUID Enumeration"), subleaf 0, EBX bits 31:24.
    // 0x100 is an Intel Core (performance) core, 0x200 an Intel Atom
    // (efficiency) core, 0 means that the leaf is not implemented.
    constexpr unsigned CPUID_LEAF_HYBRID = 0x1F;
    constexpr unsigned CPUID_CORE_TYPE_ATOM = 0x200;

    // Pins the calling thread to one logical processor, reads the CPUID core
    // type from the thread's current processor and restores the previous
    // affinity. Returns 0 when the leaf is unavailable or the processor cannot
    // be selected.
    unsigned core_type_on_processor(WORD group, DWORD number)
    {
        GROUP_AFFINITY target{};
        target.Group = group;
        target.Mask = static_cast<KAFFINITY>(1) << number;
        GROUP_AFFINITY previous{};
        if (!SetThreadGroupAffinity(GetCurrentThread(), &target, &previous))
            return 0;

        int registers[4] = {};
        __cpuid(registers, CPUID_LEAF_HYBRID);
        SetThreadGroupAffinity(GetCurrentThread(), &previous, nullptr);

        if (static_cast<unsigned>(registers[0]) != CPUID_LEAF_HYBRID)
            return 0;
        return (static_cast<unsigned>(registers[1]) >> 24) & 0xFFu;
    }

    bool cpu_is_intel()
    {
        int registers[4] = {};
        __cpuid(registers, 0);
        // "GenuineIntel" spread over EBX, EDX, ECX.
        return registers[1] == 0x756e6547 &&
               registers[3] == 0x49656e69 &&
               registers[2] == 0x6c65746e;
    }
#endif

    CpuTopology probe_topology()
    {
        CpuTopology topo{};

        // One RelationProcessorCore record per physical core; the group masks
        // list the logical processors (SMT siblings) of that core. The records
        // are machine-wide and cover every processor group, so cores of all
        // sockets are seen.
        std::vector<std::pair<WORD, DWORD>> processors;
        unsigned core_count = 0;

        DWORD size = 0;
        GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &size);
        if (GetLastError() == ERROR_INSUFFICIENT_BUFFER && size != 0) {
            std::vector<char> buffer(size);
            if (GetLogicalProcessorInformationEx(
                    RelationProcessorCore,
                    reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data()),
                    &size)) {
                for (DWORD offset = 0; offset < size; ) {
                    const auto* item = reinterpret_cast<
                        const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data() + offset);
                    const DWORD item_size = item->Size;
                    if (item->Relationship == RelationProcessorCore) {
                        ++core_count;
                        // GroupMask is a variable-length array of one entry per
                        // processor group this core's logical processors live in.
                        for (WORD index = 0; index < item->Processor.GroupCount; ++index) {
                            const GROUP_AFFINITY& affinity = item->Processor.GroupMask[index];
                            KAFFINITY mask = affinity.Mask;
                            while (mask != 0) {
                                const unsigned number =
                                    static_cast<unsigned>(std::countr_zero(mask));
                                mask &= mask - 1;
                                processors.push_back({ affinity.Group, number });
                            }
                        }
                    }
                    if (item_size == 0)
                        break;
                    offset += item_size;
                }
            }
        }

        const unsigned active = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);

        topo.logical_processors =
            active != 0 ? active : static_cast<unsigned>(processors.size());
        if (topo.logical_processors == 0)
            topo.logical_processors = max(1u, thread::hardware_concurrency());

        // Windows exposes the active processors of the whole machine. A process
        // affinity mask only sets the default thread affinity (a thread can be
        // pinned beyond it), so the machine-wide count is what is reported.
        topo.physical_cores = core_count != 0 ? core_count : topo.logical_processors;

#if defined(_M_IX86) || defined(_M_X64)
        int registers[4] = {};
        __cpuid(registers, 0);
        if (cpu_is_intel() && static_cast<unsigned>(registers[0]) >= CPUID_LEAF_HYBRID) {
            unsigned perf = 0;
            bool atom = false;

            // Probe on a short-lived thread: pinning changes the thread affinity,
            // and Windows restores an explicit mask rather than the inherited one.
            std::thread prober([&]() {
                for (const auto& [group, number] : processors) {
                    if (core_type_on_processor(group, number) == CPUID_CORE_TYPE_ATOM)
                        atom = true;
                    else
                        ++perf;
                }
            });
            prober.join();

            if (atom && perf != 0 && perf < topo.logical_processors) {
                topo.hybrid = true;
                topo.perf_logical_processors = perf;
            } else {
                topo.perf_logical_processors = topo.logical_processors;
            }
        } else {
            topo.perf_logical_processors = topo.logical_processors;
        }
#else
        // ARM64 Windows is out of scope: the performance/efficiency tier is not
        // detected there, so every logical processor counts as a performance one.
        topo.perf_logical_processors = topo.logical_processors;
#endif

        return topo;
    }

} // namespace

#else

#if defined(__linux__)
DeviceType detect_device_type(const string& path)
{
    struct stat st{};
    if (stat(path.c_str(), &st) != 0)
        return DeviceType::Unknown;

    const string node =
        "/sys/dev/block/" +
        to_string(major(st.st_dev)) + ":" +
        to_string(minor(st.st_dev)) +
        "/queue/rotational";

    ifstream file(node);
    int value = -1;
    if (!(file >> value))
        return DeviceType::Unknown;

    return value ? DeviceType::Rotational : DeviceType::NonRotational;
}
#else
DeviceType detect_device_type(const string&)
{
    return DeviceType::Unknown;
}
#endif

size_t get_ram_size()
{
    static const size_t ram_size = []() -> size_t {
#if defined(__linux__)
        struct sysinfo sys_info;
        if (sysinfo(&sys_info) == -1)
            return 0;
        return static_cast<size_t>(sys_info.totalram) * sys_info.mem_unit;
#else
        const long pages = sysconf(_SC_PHYS_PAGES);
        const long page_size = sysconf(_SC_PAGE_SIZE);
        if (pages <= 0 || page_size <= 0)
            return 0;
        return static_cast<size_t>(pages) * static_cast<size_t>(page_size);
#endif
    }();
    return ram_size;
}

#if defined(__linux__)
std::size_t peak_rss_size()
{
    ifstream file("/proc/self/status");
    string line;
    while (getline(file, line))
    {
        if (line.starts_with("VmHWM:"))
        {
            const string value = line.substr(6);
            return static_cast<std::size_t>(stoull(value) * 1024ull);
        }
    }
    return 0;
}
#else
std::size_t peak_rss_size()
{
    return 0;
}
#endif

#if defined(__linux__)

namespace {

    unsigned read_uint_file(const string& path)
    {
        ifstream file(path);
        unsigned long long value = 0;
        if (!(file >> value))
            return 0;
        return static_cast<unsigned>(value);
    }

    string read_string_file(const string& path)
    {
        ifstream file(path);
        string value;
        if (!(file >> value))
            return string{};
        return value;
    }

    bool file_exists(const string& path)
    {
        return ifstream(path).is_open();
    }

    // CPU ids the process is allowed to run on (taskset/cgroup cpuset included).
    // The affinity mask is sized from _SC_NPROCESSORS_CONF instead of the fixed
    // CPU_SETSIZE, so machines with more than 1024 CPUs are handled.
    std::vector<unsigned> available_processors()
    {
        std::vector<unsigned> cpus;

#if defined(CPU_ALLOC)
        long configured = sysconf(_SC_NPROCESSORS_CONF);
        if (configured <= 0)
            configured = CPU_SETSIZE;

        const std::size_t count = static_cast<std::size_t>(configured);
        const std::size_t set_size = CPU_ALLOC_SIZE(count);
        cpu_set_t* set = CPU_ALLOC(count);
        if (set != nullptr) {
            CPU_ZERO_S(set_size, set);
            if (sched_getaffinity(0, set_size, set) == 0) {
                for (unsigned cpu = 0; cpu < static_cast<unsigned>(count); ++cpu)
                    if (CPU_ISSET_S(cpu, set_size, set))
                        cpus.push_back(cpu);
            }
            CPU_FREE(set);
        }
#else
        cpu_set_t set;
        CPU_ZERO(&set);
        if (sched_getaffinity(0, sizeof(set), &set) == 0) {
            for (unsigned cpu = 0; cpu < static_cast<unsigned>(CPU_SETSIZE); ++cpu)
                if (CPU_ISSET(cpu, &set))
                    cpus.push_back(cpu);
        }
#endif

        if (cpus.empty()) {
            const unsigned fallback = max(1u, thread::hardware_concurrency());
            for (unsigned cpu = 0; cpu < fallback; ++cpu)
                cpus.push_back(cpu);
        }
        return cpus;
    }

    // Fallback for kernels or containers where sysfs topology is unavailable.
    // /proc/cpuinfo still normally exposes the physical id and core id pair.
    unsigned physical_cores_from_proc()
    {
        std::ifstream file("/proc/cpuinfo");
        if (!file)
            return 0;

        std::set<std::string> cores;
        std::string package, core;

        auto flush = [&]() {
            if (!package.empty() && !core.empty())
                cores.insert(package + ":" + core);
            package.clear();
            core.clear();
        };

        std::string line;
        while (std::getline(file, line)) {
            const auto colon = line.find(':');
            if (colon == std::string::npos)
                continue;

            std::string key = line.substr(0, colon);
            const auto key_first = key.find_first_not_of(" \t");
            if (key_first == std::string::npos)
                continue;
            const auto key_last = key.find_last_not_of(" \t");
            key = key.substr(key_first, key_last - key_first + 1);

            std::string value = line.substr(colon + 1);
            const auto value_first = value.find_first_not_of(" \t");
            if (value_first == std::string::npos)
                continue;
            value = value.substr(value_first);
            const auto value_last = value.find_last_not_of(" \t\r");
            if (value_last != std::string::npos)
                value = value.substr(0, value_last + 1);

            if (key == "processor") {
                flush();
            } else if (key == "physical id") {
                package = value;
            } else if (key == "core id") {
                core = value;
            }
        }
        flush();

        return cores.empty() ? 0 : static_cast<unsigned>(cores.size());
    }

    CpuTopology probe_topology()
    {
        CpuTopology topo{};

        const std::vector<unsigned> cpus = available_processors();
        topo.logical_processors = static_cast<unsigned>(cpus.size());

        // core_type is 0 for an unknown core, 1 for a performance core and 2
        // for an efficiency core (kernel 6.8 and later). Older kernels expose
        // no core_type at all and only the maximum clock per CPU.
        std::vector<unsigned> types, frequencies;
        std::set<string> cores;
        unsigned topology_cpus = 0;

        // Only the processors this process may run on are inspected, so a
        // container with a narrow cpuset does not inherit the host topology.
        for (unsigned cpu : cpus) {
            const string cpu_dir = "/sys/devices/system/cpu/cpu" + to_string(cpu);
            if (!file_exists(cpu_dir + "/topology/core_id"))
                continue;

            ++topology_cpus;
            types.push_back(read_uint_file(cpu_dir + "/topology/core_type"));
            frequencies.push_back(read_uint_file(cpu_dir + "/cpufreq/cpuinfo_max_freq"));

            // SMT siblings share thread_siblings_list, so it identifies a core.
            const string siblings = read_string_file(cpu_dir + "/topology/thread_siblings_list");
            if (!siblings.empty()) {
                cores.insert("s:" + siblings);
            } else {
                const string core_id = read_string_file(cpu_dir + "/topology/core_id");
                if (!core_id.empty()) {
                    const string package =
                        read_string_file(cpu_dir + "/topology/physical_package_id");
                    cores.insert(package + ":" + core_id);
                }
            }
        }

        bool atom = false, performance = false;
        for (unsigned type : types) {
            if (type == 2)
                atom = true;
            else if (type == 1)
                performance = true;
        }

        unsigned perf = topo.logical_processors;

        if (atom) {
            unsigned counted = 0;
            for (unsigned type : types)
                if (type != 2)
                    ++counted;
            if (counted != 0) {
                topo.hybrid = true;
                perf = counted;
            }
        } else if (!performance) {
            // No core_type (kernels before 6.8): separate the tiers by the
            // maximum clock. The 15 % threshold keeps a non-hybrid CPU with
            // per-core boost bins (AMD preferred cores) from being called
            // hybrid.
            unsigned fastest = 0, slowest = 0;
            for (unsigned frequency : frequencies) {
                if (frequency == 0)
                    continue;
                fastest = max(fastest, frequency);
                slowest = slowest == 0 ? frequency : min(slowest, frequency);
            }
            if (fastest != 0 && slowest != 0 &&
                static_cast<unsigned long long>(fastest) * 100 >=
                static_cast<unsigned long long>(slowest) * 115) {
                unsigned counted = 0;
                for (unsigned frequency : frequencies)
                    if (frequency == fastest)
                        ++counted;
                if (counted != 0 && counted < topo.logical_processors) {
                    topo.hybrid = true;
                    perf = counted;
                }
            }
        }

        topo.perf_logical_processors = max(1u, min(perf, topo.logical_processors));

        unsigned cores_found = 0;
        if (topology_cpus == cpus.size() && !cores.empty()) {
            cores_found = static_cast<unsigned>(cores.size());
        } else {
            // Partial or missing sysfs topology: use /proc/cpuinfo, and if that
            // is unavailable fall back to the logical count rather than a
            // meaningless single core.
            const unsigned proc_cores = physical_cores_from_proc();
            cores_found = proc_cores != 0 ? proc_cores : topo.logical_processors;
        }
        if (cores_found == 0)
            cores_found = topo.logical_processors;

        topo.physical_cores = min(cores_found, topo.logical_processors);
        return topo;
    }

} // namespace

#else

namespace {

    CpuTopology probe_topology()
    {
        CpuTopology topo{};
        topo.logical_processors = max(1u, thread::hardware_concurrency());
        // No topology source here: every logical processor counts as a core.
        topo.physical_cores = topo.logical_processors;
        topo.perf_logical_processors = topo.logical_processors;
        return topo;
    }

} // namespace

#endif

#endif

const CpuTopology& cpu_topology()
{
    static const CpuTopology topology = probe_topology();
    return topology;
}

unsigned perf_logical_cores()
{
    const unsigned base = cpu_topology().perf_logical_processors;
    return base != 0 ? base : 1u;
}
