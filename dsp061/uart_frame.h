#pragma once
#include <stdint.h>

// SPCE061A host commands. Only a complete AA 01 at a command boundary
// releases the shared UART. Compressed data can contain any byte pair.
struct Dsp061Frame {
    uint8_t command = 0;
    uint8_t remaining = 0;

    bool sleep_command(uint8_t byte) {
        if (remaining) {
            --remaining;
            return false;
        }
        if (command) {
            const uint8_t op = command;
            command = 0;
            if (op == 0x11 || op == 0x22) remaining = byte;
            return op == 0xaa && byte == 1;
        }
        if (byte == 0x33) remaining = 15;
        else command = byte;
        return false;
    }
};
