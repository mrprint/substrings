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

#include <iostream>
#include <fstream>
#include <filesystem>
#include <clocale>
#include <string>
// #include <format>
#include "Substrings.hpp"
#include "cli.hpp"
#include "timing.hpp"

using namespace std;
using namespace substrings;

namespace
{
    // Python-style bytes escaping without the b'...' wrapper. Printable
    // ASCII stays visible, while control bytes become \n, \r, \t or \xNN.
    std::string python_bytes_repr(const std::string& data);
}

int main(int argc, char* argv[])
{
    ios_base::sync_with_stdio(false);
    setlocale(LC_ALL, "");

    const auto total_start = chrono::steady_clock::now();

    try {
        if (!handle_args(argc, argv))
            return 1;

        SubstringsConcurrent subs(lmin, lmax, skip, drop, top, exact);
#if !defined(_DEBUG) && !defined(DEBUG)
        const auto plan = subs.make_plan(input_file, scale, 0, io_policy);
        if (!quiet)
            print_run_header(plan);

        subs.process_c(input_file, ascii, !nofilter, plan);

        size_t printed = 0;
        for (auto&& [key, value] : subs.top_c())
        {
            cout << value << " \t" << python_bytes_repr(key) << '\n';
            // cout << value << " \t" << format("[{:?}]", key) << '\n'; // requires c++23
            ++printed;
        }
        cout.flush();

        if (!quiet)
        {
            const double total_ms =
                milliseconds_between(total_start, chrono::steady_clock::now());
            print_run_summary(subs.stats(), total_ms, peak_rss_size(), printed);
        }
#else
        // Debug builds keep the single-threaded whole-file path for stepping.
        subs.process_file(input_file);
        for (auto&& [key, value] : subs.top(top))
        {
            cout << value << " \t" << python_bytes_repr(key) << '\n';
            // cout << value << " \t" << format("[{:?}]", key) << '\n'; // requires c++23
        }
        cout.flush();
#endif
    }
    catch (const exception &ex) {
        cerr << "Exception occured: " << ex.what() << endl;
        return 2;
    }
    catch (...) {
        cerr << "Unknown exception occured!" << endl;
        return 2;
    }
    return 0;
}

namespace
{
    std::string python_bytes_repr(const std::string& data)
    {
        std::string out;
        out.reserve(data.size() * 4);

        static constexpr char hex[] = "0123456789abcdef";
        for (unsigned char c : data)
        {
            if (c == '\\')
                out += "\\\\";
            else if (c == '\n')
                out += "\\n";
            else if (c == '\r')
                out += "\\r";
            else if (c == '\t')
                out += "\\t";
            else if (c >= 0x20 && c <= 0x7e)
                out += static_cast<char>(c);
            else
            {
                out += "\\x";
                out += hex[c >> 4];
                out += hex[c & 0x0f];
            }
        }

        return out;
    }
}
