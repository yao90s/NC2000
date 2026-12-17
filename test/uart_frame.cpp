// g++ -std=c++11 -Idsp061 test/uart_frame.cpp -o out/uart_frame.exe
#include "uart_frame.h"
#include <cassert>

int main()
{
    Dsp061Frame frame;
    auto send = [&](int b) { assert(!frame.sleep_command((uint8_t)b)); };
    auto sleep = [&]() { send(0xaa); assert(frame.sleep_command(1)); };
    send(0xbb); send(0x0a);
    send(0x44); send(0x0b);
    send(0x99); send(0x40);
    // A1600 fixed packets, including the marker in the first song.
    for (int offset = 0; offset < 14; ++offset) {
        send(0x33);
        for (int i = 0; i < 15; ++i)
            send(i == offset ? 0xaa : i == offset + 1 ? 1 : 0x33);
    }
    send(0x22); send(3); send(0xaa); send(1); send(0xaa);
    send(0xaa); send(2);
    sleep();
    send(0x99); send(0x21);
    send(0x11); send(1); send(1);
    send(0x11); send(3); send(0xaa); send(1); send(0x22);
    send(0x22); send(0);
    send(0xaa); send(3);
    sleep();
    send(0x33); send(0xaa);
    frame = {}; // /RESET during payload
    sleep();
}
