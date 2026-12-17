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

// Small helper: report whether a path is on a rotational (HDD) or
// non-rotational (SSD/NVMe) device.
#include <iostream>
#include <string>
#include "system.hpp"

int main(int argc, char* argv[])
{
    if (argc != 2)
    {
        std::cerr << "usage: disktype <path>\n";
        return 2;
    }

    switch (detect_device_type(argv[1]))
    {
    case DeviceType::Rotational:
        std::cout << "Rotational\n";
        return 0;
    case DeviceType::NonRotational:
        std::cout << "NonRotational\n";
        return 0;
    default:
        std::cout << "Unknown\n";
        return 1;
    }
}
