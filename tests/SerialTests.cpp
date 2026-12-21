// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "Bus.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {
using xtce::Uart16550A;

void check(bool value, const char* description) {
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", description);
        std::exit(1);
    }
}

void run(auto& device, unsigned clocks) {
    while (clocks--) {
        device.tick();
    }
}

void setup(Uart16550A& uart, uint16_t divisor, uint8_t format) {
    uart.write(3, 0x80);
    uart.write(0, uint8_t(divisor));
    uart.write(1, uint8_t(divisor >> 8));
    check(uart.read(0) == uint8_t(divisor) && uart.read(1) == (divisor >> 8), "DLAB access");
    uart.write(3, format);
}

void registers() {
    Uart16550A uart;
    check(uart.read(5) == 0x60 && uart.read(2) == 1 && uart.read(3) == 0, "reset state");
    uart.write(7, 0xa5);
    uart.write(1, 0xff);
    setup(uart, 0x1234, 0x0c);
    check(uart.frameClocks() == 0x1234 * 136 && uart.read(1) == 15 && uart.read(7) == 0xa5,
          "5 data bits, parity and 1.5 stop bits, independent IER and scratch");

    setup(uart, 1, 3);
    check(uart.frameClocks() == 160, "115200 baud 8N1");
    check(!uart.interruptPending(), "OUT2 gates ISA interrupts");

    uart.write(4, 8);
    check(uart.interruptPending() && uart.read(2) == 2 && !uart.interruptPending(), "acknowledge THRE");

    run(uart, 500);
    check(uart.read(2) == 1, "idle THRE does not continuously reassert");

    uart.write(4, 0x1f);
    check(uart.read(2) == 0 && uart.read(6) == 0xfb && uart.read(6) == 0xf0, "loopback modem input deltas");

    uart.write(4, 0x18);
    check(uart.read(6) == 0x87 && uart.read(2) == 1, "ring delta only on trailing edge");

    uart.setModemInputs(0x30);
    uart.write(4, 8);
    check(uart.read(6) == 0x3b, "leave loopback and sample external modem inputs");

    uart.write(4, 0x18);
    uart.write(0, 0x5a);
    check(uart.read(5) == 0, "write fills holding register");

    run(uart, 159);
    check(uart.read(5) == 0x20, "shifter runs independently of THR");

    uart.tick();
    check(uart.read(2) == 4 && uart.read(0) == 0x5a && uart.read(2) == 2 && uart.read(2) == 0,
          "RX precedes THRE and modem interrupts");

    uart.read(6);
    uart.write(3, 0x43);
    run(uart, 320);
    check(uart.read(2) == 6 && uart.read(5) == 0x79 && uart.read(2) == 4 && uart.read(0) == 0,
          "loopback break produces one framing error and a null");
    check(!uart.interruptPending(), "no duplicate break while held");

    uart.write(3, 3);
    uart.write(4, 8);
    uart.queueReceive(1);
    uart.queueReceive(2);
    run(uart, 320);
    check(uart.read(2) == 6 && uart.read(5) == 0x63 && uart.read(5) == 0x61 && uart.read(0) == 2,
          "non-FIFO overrun replaces unread RBR and clears OE on LSR read");
}

void receiveFifo() {
    Uart16550A uart;
    setup(uart, 1, 3);
    uart.write(1, 5);
    uart.write(4, 8);
    constexpr unsigned levels[] = {1, 4, 8, 14};

    for (unsigned i = 0; i < 4; ++i) {
        uart.write(2, uint8_t((i << 6) | 7));
        check(uart.read(2) == 0xc1, "detect working 16550A FIFOs");
        for (unsigned j = 0; j < levels[i]; ++j) {
            uart.queueReceive(uint8_t(j));
        }
        run(uart, levels[i] * 160 - 1);
        check(!uart.interruptPending(), "below trigger");
        uart.tick();
        check(uart.interruptPending() && uart.read(2) == 0xc4 && uart.read(0) == 0 && !uart.interruptPending(),
              "trigger and immediate deassertion on drain");
    }

    uart.write(2, 0xc3);
    uart.queueReceive(1);
    uart.queueReceive(2);
    run(uart, 320 + 639);
    check(uart.read(2) == 0xc1 && (uart.read(5) & 1), "data ready before timeout");

    uart.tick();
    check(uart.read(2) == 0xcc && uart.read(2) == 0xcc && uart.read(0) == 1 && uart.read(2) == 0xc1,
          "timeout acknowledged by RBR, not IIR");

    run(uart, 640);
    check(uart.read(2) == 0xcc && uart.read(0) == 2 && !uart.interruptPending(), "read restarts timeout");

    const auto received = uart.debugState().received;
    for (unsigned i = 0; i < 17; ++i) {
        uart.queueReceive(uint8_t(i), i == 1 ? Uart16550A::ParityError : 0);
    }

    run(uart, 17 * 160);
    const auto status = uart.debugState();
    check(status.received == received + 17 && status.overruns == 1 && status.rx_waiting == 16 && status.iir == 0xc6,
          "debugger reports FIFO state without consuming data or interrupts");
    check(uart.read(2) == 0xc6 && uart.read(5) == 0xe3 && uart.read(2) == 0xc4 && uart.read(0) == 0,
          "overrun wins over trigger, error summary includes deeper characters");
    check(uart.read(2) == 0xc6 && uart.read(5) == 0xe5 && uart.read(5) == 0x61, "per-byte parity status");

    for (unsigned i = 1; i < 16; ++i) {
      check(uart.read(0) == i, "RX FIFO preserves oldest 16 bytes");
    }

    check(uart.read(5) == 0x60, "incoming seventeenth byte dropped");

    uart.queueReceive(0xab);
    run(uart, 159);
    uart.write(2, 3);
    uart.tick();
    check(uart.read(0) == 0xab, "RX FIFO reset leaves a character in flight");

    uart.queueReceive(0x33);
    run(uart, 160);
    uart.write(2, 0);
    check(uart.read(2) == 1 && uart.read(5) == 0x60, "disabling FIFOs flushes unread data");
}

void transmitFifo() {
    Uart16550A uart;
    setup(uart, 1, 3);

    std::vector<uint8_t> bytes;

    uart.setTransmitHandler([&](uint8_t value) { bytes.push_back(value); });
    uart.write(2, 7);
    uart.write(1, 2);

    check(uart.read(2) == 0xc2, "enable empty TX interrupt");

    for (unsigned i = 0; i < 17; ++i) {
      uart.write(0, uint8_t(i));
    }

    run(uart, 15 * 160);
    check(bytes.size() == 15 && uart.read(2) == 0xc2 && uart.read(5) == 0x20, "TX FIFO empty before shifter");

    run(uart, 160);
    check(bytes.size() == 16 && uart.read(5) == 0x60, "only 16 waiting bytes fit");

    for (unsigned i = 0; i < 16; ++i) {
      check(bytes[i] == i, "TX FIFO byte order");
    }

    uart.write(0, 93);
    run(uart, 143);
    check(uart.read(2) == 0xc1, "single-character FIFO THRE delay");

    uart.tick();
    check(uart.read(2) == 0xc2, "THRE at last stop bit");

    uart.write(0, 94);
    uart.write(2, 5);
    run(uart, 320);
    check(bytes.size() == 17 && bytes.back() == 93, "TX reset only clears waiting bytes");
}

uint8_t in(Bus& bus, uint16_t port) {
    bus.startAccess(port, BusStatus::IoRead);
    return bus.read();
}

void out(Bus& bus, uint16_t port, uint8_t data) {
    bus.startAccess(port, BusStatus::IoWrite);
    bus.write(data);
}

void busPorts() {
    Bus bus(640, 0);
    bus.reset();

    out(bus, 0x3ff, 0x12);
    out(bus, 0x2ff, 0x34);
    check(in(bus, 0x3ff) == 0x12 && in(bus, 0x2ff) == 0x34, "independent COM1/COM2 scratch registers");

    out(bus, 0x3fc, 8);
    out(bus, 0x3f9, 2);
    check((bus.getIRQLines() & 0x18) == 0x10 && in(bus, 0x3fa) == 2 && !(bus.getIRQLines() & 0x10),
          "COM1 IRQ4 assertion and acknowledgment");

    out(bus, 0x2fb, 3);    // 8N1
    out(bus, 0x2f9, 1);    // Receive interrupt
    out(bus, 0x2fc, 0x18); // Loopback with OUT2 enabled
    out(bus, 0x2f8, 0x5a);

    run(bus, bus.clock().busHz() / 500); // 2 ms covers one frame at 9600 baud.
    check((bus.getIRQLines() & 0x18) == 8 && in(bus, 0x2fa) == 4 && in(bus, 0x2f8) == 0x5a &&
          !(bus.getIRQLines() & 8), "COM2 loopback asserts IRQ3 until the receive register is read");

    bus.reset();
    check(!(bus.getIRQLines() & 0x18) && in(bus, 0x2fc) == 0 && in(bus, 0x3ff) == 0, "reset both ports");
}

void mousePackets() {
    Bus bus(640, 0);
    bus.reset();

    auto& serial = bus.serial();
    auto& uart = serial.port(1);

    auto advance = [&](uint64_t clocks) {
        const auto end = uart.clock() + clocks;
        while (uart.clock() < end) {
            bus.tick();
        }
    };

    constexpr unsigned byte = 13'824;
    out(bus, 0x2fb, 0x82);
    out(bus, 0x2f8, 96);
    out(bus, 0x2f9, 0);
    out(bus, 0x2fb, 2);
    out(bus, 0x2f9, 1);
    check(uart.frameClocks() == byte, "1200 baud 7N1");

    advance(18'431);
    out(bus, 0x2fc, 0x0b);
    advance(byte);
    check(in(bus, 0x2fd) == 0x60, "short RTS pulse does not identify");

    out(bus, 0x2fc, 9);
    serial.mouseInput(30, 22, false, false);
    advance(18'432);
    out(bus, 0x2fc, 0x0b);
    advance(byte - 1);
    check(!(bus.getIRQLines() & 8) && in(bus, 0x2fa) == 1, "ID takes a full frame");

    advance(1);
    check((bus.getIRQLines() & 8) && in(bus, 0x2fa) == 4 && in(bus, 0x2f8) == 'M' &&
          !(bus.getIRQLines() & 8), "Microsoft identification byte on IRQ3");

    auto packet = [&](std::array<uint8_t, 3> expected) {
        for (auto value : expected) {
            advance(byte);
            check((bus.getIRQLines() & 8) && in(bus, 0x2f8) == value, "relative packet framing and data");
        }
    };

    serial.mouseInput(1, -1, false, false);
    advance(byte * 3);
    check(in(bus, 0x2fd) == 0x60, "sub-count motion stays pending, reset discarded stale motion");

    serial.mouseInput(7, -7, false, false);
    serial.mouseInput(0, 0, true, false);
    serial.mouseInput(0, 0, false, false);

    packet({0x4c, 3, 61});
    packet({0x60, 0, 0});
    packet({0x40, 0, 0});

    serial.mouseInput(400, -400, true, true);
    packet({0x79, 63, 0});
    packet({0x7c, 23, 42});
}

void mouseOptions() {
    xtce::SerialController serial({0, 2.0});
    setup(serial.port(0), 96, 2);
    serial.write(0x3fc, 3);
    serial.mouseInput(8, 0, false, true);

    constexpr auto packet_clocks = Uart16550A::ClockHz / 1200 * 9 * 3;
    run(serial, packet_clocks);
    check(serial.port(0).debugState().received == 3 && serial.port(0).read(0) == 0 &&
          serial.port(1).debugState().received == 0, "configured mouse only sends to COM1");

    serial.write(0x3fa, 7);
    serial.mouseInput(8, 0, false, false);
    run(serial, packet_clocks);
    check(serial.read(0x3f8) == 0x40 && serial.read(0x3f8) == 6 && serial.read(0x3f8) == 0,
          "speed multiplier scales only movement");

    xtce::SerialController disconnected({std::nullopt, 1.0});
    run(disconnected, 50'000);
    disconnected.write(0x3fc, 3);
    disconnected.write(0x2fc, 3);
    disconnected.mouseInput(40, 20, true, true);
    run(disconnected, 150'000);
    check(disconnected.read(0x3fd) == 0x60 && disconnected.read(0x2fd) == 0x60,
          "no identification or motion with mouse disconnected");
}

} // namespace

int main() {
    registers();
    receiveFifo();
    transmitFifo();
    busPorts();
    mousePackets();
    mouseOptions();
}
