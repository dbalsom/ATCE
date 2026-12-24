// SPDX-License-Identifier: MIT
// Exercise the normal AT clock path without requiring ROMs, disks or CMOS.
#include "Machine.h"
#include <algorithm>
#include <cstdio>
#include <memory>
#include <vector>

int main() {
    constexpr uint8_t program[] = {
        0xb8, 0x00, 0x20,       // mov ax,2000h
        0x8e, 0xd8,             // mov ds,ax
        0x8e, 0xc0,             // mov es,ax
        0xbc, 0x00, 0x80,       // mov sp,8000h
        0xb8, 0xa5, 0x5a,       // mov ax,5aa5h
        0x89, 0xc2,             // again: mov dx,ax
        0x31, 0xff,             // xor di,di
        0xb9, 0x00, 0x20,       // mov cx,2000h
        0xf3, 0xab,             // rep stosw
        0x31, 0xff,             // xor di,di
        0xb9, 0x00, 0x20,       // mov cx,2000h
        0xf3, 0xaf,             // repe scasw
        0x75, 0x30,             // jne failure
        0x31, 0xf6,             // xor si,si
        0xb9, 0x00, 0x08,       // mov cx,800h
        0x26, 0x8a, 0x64, 0x01, // read: mov ah,es:[si+1]
        0x26, 0x8a, 0x04,       // mov al,es:[si]
        0x83, 0xc6, 0x02,       // add si,2
        0x39, 0xd0,             // cmp ax,dx
        0x75, 0x1d,             // jne failure
        0xe2, 0xf0,             // loop read
        0xb9, 0x00, 0x08,       // mov cx,800h
        0xe4, 0x64,             // poll: in al,64h
        0x24, 0x01,             // and al,1
        0x74, 0x02,             // jz next
        0x50, 0x58,             // push ax / pop ax
        0xf6, 0x06, 0x00, 0x00, 0x80, // next: test byte [0],80h
        0x75, 0x01,             // jnz ready
        0x47,                   // inc di
        0xe2, 0xee,             // ready: loop poll
        0x89, 0xd0,             // mov ax,dx
        0xf7, 0xd0,             // not ax
        0xeb, 0xbe,             // jmp again
        0xf4,                   // failure: hlt
    };

    std::vector<uint8_t> rom(65536);
    constexpr uint8_t reset[] = {0xea, 0, 0, 0, 0xf0}; // jmp f000:0000
    std::ranges::copy(reset, rom.begin() + 0xfff0);
    std::ranges::copy(program, rom.begin());

    auto machine = std::make_unique<Machine>();
    machine->getBus()->loadBios(rom);
    machine->run();
    machine->runCycles(4'000'000);

    // Include instruction observation used by --benchmark and the debugger.
    machine->setSoftwareInterruptBreakpoint(0x19);
    machine->runCycles(200'000);

    if (!machine->isRunning() || machine->instructionCount() < 100'000) {
        std::fprintf(stderr, "mc286 profile training failed (%s)\n", machine->getStateString().c_str());
        return 1;
    }

    // DOS console polling saves registers, calls drivers, and returns through software interrupts.
    // Here we exercise those paths from RAM with text scanout on.
    constexpr uint8_t poll[] = {
        0xbc, 0x00, 0x80,       // mov sp,8000h
        0x9c,                   // loop: pushf
        0x36, 0x80, 0x3e, 0x00, 0x02, 0x00, // cmp byte ss:[0200h],0
        0x75, 0x02,             // jne skip
        0xcd, 0x60,             // int 60h
        0xe8, 0x03, 0x00,       // skip: call check
        0x9d,                   // popf
        0xeb, 0xef,             // jmp loop
        0x53, 0x56, 0x1e,       // check: push bx / si / ds
        0xbe, 0x00, 0x02,       // mov si,0200h
        0x2e, 0x8b, 0x1c,       // mov bx,cs:[si]
        0x26, 0x3b, 0x5c, 0x02, // cmp bx,es:[si+2]
        0x1f, 0x5e, 0x5b,       // pop ds / si / bx
        0xc3,                   // ret
    };

    constexpr uint8_t handler[] = {
        0x50, 0x55,             // push ax / bp
        0x89, 0xe5,             // mov bp,sp
        0x8b, 0x46, 0x04,       // mov ax,[bp+4]
        0xa8, 0x01,             // test al,1
        0x5d, 0x58, 0xcf,       // pop bp / ax / iret
    };

    machine->clearSoftwareInterruptBreakpoint();
    machine->resetMachine();

    auto& bus = *machine->getBus();
    const auto install = [&](unsigned address, const auto& bytes) {
        for (uint8_t value : bytes) { bus.writeMemoryByte(address++, value); }
    };

    constexpr uint8_t vector[] = {0x40, 0x10, 0, 0};
    install(0x60 * 4, vector);
    install(0x1000, poll);
    install(0x1040, handler);

    constexpr uint8_t resetDos[] = {0xea, 0, 0x10, 0, 0}; // jmp 0000:1000

    std::ranges::copy(resetDos, rom.begin() + 0xfff0);

    bus.loadBios(rom);
    bus.vga().writeIO(0x3c0, 0x20);

    machine->run();
    machine->runCycles(3'000'000);

    if (!machine->isRunning() || machine->instructionCount() < 100'000) {
        std::fprintf(stderr, "DOS profile training failed (%s)\n", machine->getStateString().c_str());
        return 1;
    }
}
