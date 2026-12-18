/* g++ -std=c++11 -O2 test/dac_capture.cpp -o out/dac_capture.exe */
#include <cassert>
#include <vector>
#include "../headless/dac_capture.h"

int main()
{
    std::vector<int16_t> out;
    auto emit = [&](int16_t v) { out.push_back(v); };
    DacCapture boot;
    boot.push(0, 0, true, emit);
    assert(boot.rate == 31958 && out.size() == 1);
    out.clear();
    DacCapture cap;
    cap.push(64, 31958, true, emit);
    cap.push(64, 31958, false, emit);
    assert(out.size() == 1 && cap.rate == 31958);
    cap.push(-64, 31958, true, emit);
    assert(out.size() == 3 && out[1] == 64 && out[2] == -64);
    for (int i = 0; i < 63833; ++i) cap.push(128, 63833, true, emit);
    assert(out.size() == 3 + 31958);
    cap.push(128, 63833, false, emit);
    cap.push(128, 63833, false, emit);
    assert(out.size() == 3 + 31958); /* terminal holds are excluded */

    out.clear();
    DacCapture song;
    song.push(0, 63833, true, emit);
    for (int i = 0; i < 31958; ++i) song.push(192, 31958, true, emit);
    assert(out.size() == 1 + 63833 && out.back() == 192);

    out.clear();
    DacCapture raw;
    raw.raw = true;
    raw.push(-32768, 63833, true, emit);
    raw.push(32704, 31958, true, emit);
    raw.push(32704, 31958, false, emit);
    assert(out.size() == 3 && out[0] == -32768 && out[2] == 32704);
}
