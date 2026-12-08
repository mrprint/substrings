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
#include <winioctl.h>
#include <filesystem>
#else
#include <sys/sysinfo.h>
#if defined(__linux__)
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <fstream>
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
        struct sysinfo sys_info;
        if (sysinfo(&sys_info) == -1)
            return 0;
        return static_cast<size_t>(sys_info.totalram) * sys_info.mem_unit;
    }();
    return ram_size;
}

#endif