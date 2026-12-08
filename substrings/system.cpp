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
#else
#include <sys/sysinfo.h>
#endif

#include "system.hpp"

using namespace std;

#if defined(_MSC_BUILD) || defined(__MINGW32__)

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

#else

size_t get_ram_size()
{
    static const size_t ram_size = []() -> size_t {
        struct sysinfo sys_info;
        if (sysinfo(&sys_info) == -1)
            return 0;
        return static_cast<size_t>(sys_info.totalram) * sys_info.mem_unit;
    }();
    return ram_size;
}

#endif