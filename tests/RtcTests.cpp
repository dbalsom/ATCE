// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "Bus.h"
#include "TemporaryFilePath.h"
#include <fstream>
#include <stdexcept>

namespace {
void check(const bool condition, const char* const message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void write(RTC& rtc, const uint8_t index, const uint8_t data) {
    rtc.select(index);
    rtc.write(data);
}

uint8_t read(RTC& rtc, const uint8_t index) {
    rtc.select(index);
    return rtc.read();
}

void ticks(RTC& rtc, const unsigned count) {
    for (unsigned i = 0; i < count; ++i) {
        rtc.tick();
    }
}

void shutdownStatusPersistence() {
    const xtce::TemporaryFilePath image(std::filesystem::temp_directory_path() / "atce-rtc");
    const auto savedStatus = [&] {
        std::ifstream file(image.path(), std::ios::binary);
        return file.seekg(0x0f).get();
    };

    {
        RTC rtc;
        rtc.attachBackingFile(image.path());

        write(rtc, 0x0f, 9);
        rtc.reset();
        check(read(rtc, 0x0f) == 9 && savedStatus() == 0, "shutdown code survives reset without a disk write");

        write(rtc, 0x3f, 1);
        check(savedStatus() == 9, "an ordinary CMOS save includes the shutdown code");

        write(rtc, 0x0f, 0);
        check(savedStatus() == 9, "clearing the shutdown code is also deferred");
    }

    check(savedStatus() == 0, "clean exit saves the last shutdown code");
}

void calendarAndAlarm() {
    RTC rtc;
    write(rtc, 0x0b, 0x80); // SET, 12-hour BCD.
    write(rtc, 0, 0x59);
    write(rtc, 2, 0x59);
    write(rtc, 4, 0x91); // 11 PM.
    write(rtc, 6, 4);
    write(rtc, 7, 0x28);
    write(rtc, 8, 2);
    write(rtc, 9, 0x24);
    write(rtc, 1, 0);
    write(rtc, 3, 0xc0); // Match any minute.
    write(rtc, 5, 0x12); // Midnight.
    ticks(rtc, 32768);
    check(read(rtc, 0) == 0x59 && !(read(rtc, 0x0c) & 0x30), "SET freezes time and alarm updates");

    write(rtc, 0x0b, 0x30); // Alarm and update interrupts.
    ticks(rtc, 32768 - 72);
    check(read(rtc, 0x0a) & 0x80, "update in progress before midnight");
    ticks(rtc, 72);
    check(!(read(rtc, 0x0a) & 0x80) && read(rtc, 4) == 0x12 && read(rtc, 2) == 0 &&
          read(rtc, 0) == 0 && read(rtc, 7) == 0x29 && read(rtc, 6) == 5, "BCD leap day and AM rollover");
    check(rtc.interruptPending() && read(rtc, 0x0c) == 0xf0 && !rtc.interruptPending() &&
          read(rtc, 0x0c) == 0, "register C reports and clears all three flags");
    write(rtc, 0x0c, 0xff);
    write(rtc, 0x0d, 0);
    check(read(rtc, 0x0c) == 0 && read(rtc, 0x0d) == 0x80, "C and D are read-only");

    write(rtc, 0x0b, 0x86); // SET, 24-hour binary.
    write(rtc, 0, 59);
    write(rtc, 2, 59);
    write(rtc, 4, 23);
    write(rtc, 7, 31);
    write(rtc, 8, 12);
    write(rtc, 9, 99);
    write(rtc, 0x32, 0x19);
    write(rtc, 0x0a, 0x60); // Hold divider in reset.
    write(rtc, 0x0b, 6);
    ticks(rtc, 32768);
    check(read(rtc, 0) == 59, "divider reset stops the clock");
    write(rtc, 0x0a, 0x26);
    ticks(rtc, 16384);
    check(read(rtc, 0) == 0 && read(rtc, 4) == 0 && read(rtc, 7) == 1 && read(rtc, 8) == 1 &&
          read(rtc, 9) == 0 && read(rtc, 0x32) == 0x19, "binary new year preserves BIOS century RAM");
}

// Cross 2 AM on either side of each DST transition using the guest-visible registers.
void daylightSavingTransitions() {
    RTC rtc;
    write(rtc, 0x0b, 0x07); // 24-hour binary clock with DST enabled.
    write(rtc, 9, 24);
    write(rtc, 6, 1); // RTC weekday 1 is Sunday.

    const auto crossTwoAm = [&rtc] {
        write(rtc, 4, 1);
        write(rtc, 2, 59);
        write(rtc, 0, 59);
        ticks(rtc, 32768);
        return read(rtc, 4);
    };

    write(rtc, 8, 4);
    write(rtc, 7, 21);
    check(crossTwoAm() == 2, "ordinary April Sunday reaches 2 AM");
    write(rtc, 7, 28);
    check(crossTwoAm() == 3, "last Sunday in April skips to 3 AM");

    write(rtc, 8, 10);
    write(rtc, 7, 27);
    write(rtc, 0x0b, 0x06);
    check(crossTwoAm() == 2, "disabled DST leaves the clock at 2 AM");
    write(rtc, 0x0b, 0x07);
    check(crossTwoAm() == 1, "last Sunday in October repeats 1 AM");
    check(crossTwoAm() == 2, "the repeated hour ends at 2 AM");
}

void periodicIrq8() {
    Bus bus;
    bus.reset();
    const auto out = [&](const uint16_t port, const uint8_t data) {
        bus.startAccess(port, BusStatus::IoWrite);
        bus.write(data);
    };
    const auto in = [&](const uint16_t port) {
        bus.startAccess(port, BusStatus::IoRead);
        return bus.read();
    };
    out(0x20, 0x11);
    out(0xa0, 0x11);
    out(0x21, 0x08);
    out(0xa1, 0x70);
    out(0x21, 4);
    out(0xa1, 2);
    out(0x21, 1);
    out(0xa1, 1);
    out(0x21, 0xfb); // Only the cascade is unmasked on the primary PIC.
    out(0xa1, 0xff);
    out(0x70, 0x8b);
    out(0x71, 0x42); // Periodic IRQ, 24-hour clock.
    for (unsigned n = 0; n < bus.clock().busHz() / 1000; ++n) {
        bus.tick();
    }
    check(!bus.interruptPending(), "masked IRQ8 stays pending on the secondary PIC");
    out(0xa1, 0xfe);
    for (int n = 0; n < 2; ++n) {
        check(bus.interruptPending(), "IRQ0 on the secondary PIC reaches IRQ2 on the primary PIC");
        bus.startAccess(0, BusStatus::InterruptAcknowledge);
        check(bus.read() == 0xff && !bus.interruptPending() && bus.read() == 0x70,
              "second INTA returns the secondary PIC's programmed vector");
        out(0x70, 0x0c);
        check(in(0x71) == 0xc0 && in(0x71) == 0, "periodic IRQ clears on status C read");
        out(0xa0, 0x20);
        out(0x20, 0x20);
        for (unsigned i = 0; i < bus.clock().busHz() / 1000; ++i) {
            bus.tick();
        }
    }
}
} // namespace

int main() {
    shutdownStatusPersistence();
    calendarAndAlarm();
    daylightSavingTransitions();
    periodicIrq8();
}
