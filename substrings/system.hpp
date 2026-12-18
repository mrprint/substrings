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

enum class DeviceType {
    Unknown,
    Rotational,
    NonRotational
};

// CPU layout as far as the operating system discloses it. The thread-count
// default of SubstringsConcurrent::process_c() and the thread-scaling
// benchmarks are both expressed in performance-core logical processors, so a
// hybrid CPU is not measured against its efficiency cores.
struct CpuTopology {
    // Logical processors the utility can use: the active processors of the
    // system on Windows, the CPUs allowed to the process (affinity or cpuset)
    // on Linux. SMT siblings included.
    unsigned logical_processors = 0;
    // Physical cores behind those logical processors. When the system does not
    // report the SMT layout every logical processor counts as a core.
    unsigned physical_cores = 0;
    // Logical processors of performance cores. Equals logical_processors on a
    // CPU without an efficiency tier. Hybrid tiers are detected on Intel x86
    // (CPUID leaf 0x1F) and on Linux sysfs; ARM64 is out of scope, so every
    // available logical processor counts as a performance processor there.
    unsigned perf_logical_processors = 0;
    // True when the CPU mixes performance and efficiency cores and the tiers
    // were actually detected. It stays false when detection is unsupported
    // (for example ARM64).
    bool hybrid = false;
};

// Probed once per process and cached.
const CpuTopology& cpu_topology();

// The x1 reference for thread scaling: logical processors of performance cores.
// Never returns zero and never exceeds cpu_topology().logical_processors.
unsigned perf_logical_cores();

std::size_t get_ram_size();
// Peak resident set size of this process in bytes, or 0 when the platform
// does not expose it.
std::size_t peak_rss_size();
DeviceType detect_device_type(const std::string& path);
