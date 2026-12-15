// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once
#include <cstdint>
#include <optional>

// Intel 8254 programmable interval timer. One tick advances all three channels by one CLK pulse.
class PIT {
public:
    void reset() {
        ticks_ = 0;
        for (auto& counter : counters_) {
            const bool gate = counter.gate;
            counter = Counter{};
            counter.gate = gate; // The motherboard still drives the same GATE pin.
        }
    }

    void stubInit() {
        for (auto& counter : counters_) {
            counter.program(0x34);
            counter.gate = true;
            counter.write(0xff);
            counter.write(0xff);
            counter.tick();
        }
    }

    void write(const uint32_t address, const uint8_t data) {
        if (address != 3) {
            counters_[address].write(data);
            return;
        }

        const unsigned channel = data >> 6;
        if (channel == 3) {
            for (unsigned i = 0; i < 3; ++i) {
                if (data & (2u << i)) {
                    counters_[i].readBack(data);
                }
            }
        } else if ((data & kAccessMask) == 0) {
            counters_[channel].latchCount();
        } else {
            counters_[channel].program(data & 0x3f);
        }
    }

    uint8_t read(const uint32_t address) {
        if (address == 3) {
            return 0xff;
        }
        return counters_[address].read();
    }

    void tick() {
        ++ticks_;
        for (auto& counter : counters_) {
            counter.tick();
        }
    }

    [[nodiscard]] uint64_t getTicks() const { return ticks_; }
    void setGate(const int counter, const bool gate) { counters_[counter].setGate(gate); }
    [[nodiscard]] bool getOutput(const int counter) const { return counters_[counter].output; }

private:
    static constexpr uint8_t kAccessMask = 0x30;
    static constexpr uint8_t kLowOnly = 0x10;
    static constexpr uint8_t kHighOnly = 0x20;
    static constexpr uint8_t kLowThenHigh = 0x30;
    static constexpr uint8_t kBcd = 0x01;
    static constexpr uint8_t kOutputHigh = 0x80;
    static constexpr uint8_t kNullCount = 0x40;
    static constexpr uint8_t kSkipCountLatch = 0x20;
    static constexpr uint8_t kSkipStatusLatch = 0x10;

    enum class Mode { TerminalCount, OneShot, RateGenerator, SquareWave, SoftwareStrobe, HardwareStrobe };
    enum class State { AwaitingCount, AwaitingTrigger, LoadNextClock, Counting, PastTerminal };

    struct Counter {
        uint8_t control = kLowThenHigh;
        Mode mode = Mode::TerminalCount;
        State state = State::AwaitingCount;
        uint16_t reload = 0; // Count register written through the data port.
        uint16_t value = 0;  // Counting element sampled by reads and latch commands.
        std::optional<uint16_t> latched_count;
        std::optional<uint8_t> latched_status;
        std::optional<uint8_t> written_low;
        bool read_high_next = false;
        bool null_count = true;
        bool odd_high_half = false;
        bool gate = false;
        bool output = true;

        void program(const uint8_t word) {
            control = word;
            unsigned mode_bits = (word >> 1) & 7;
            if (mode_bits >= 6) {
                mode_bits -= 4; // Encodings 6 and 7 select modes 2 and 3.
            }
            mode = static_cast<Mode>(mode_bits);
            output = mode != Mode::TerminalCount;
            state = State::AwaitingCount;
            null_count = true;
            read_high_next = false;
            written_low.reset();
            latched_count.reset();
            latched_status.reset();
        }

        void latchCount() {
            if (!latched_count) {
                latched_count = value;
            }
        }

        void readBack(const uint8_t command) {
            if (!(command & kSkipCountLatch)) {
                latchCount();
            }
            if (!(command & kSkipStatusLatch) && !latched_status) {
                latched_status = control | (output ? kOutputHigh : 0) | (null_count ? kNullCount : 0);
            }
        }

        uint8_t read() {
            if (latched_status) {
                const uint8_t status = *latched_status;
                latched_status.reset();
                return status;
            }

            const uint16_t count = latched_count.value_or(value);
            const auto access = control & kAccessMask;
            if (access == kLowThenHigh && !read_high_next) {
                read_high_next = true;
                return static_cast<uint8_t>(count);
            }

            const bool high = access == kHighOnly || read_high_next;
            read_high_next = false;
            latched_count.reset();
            return static_cast<uint8_t>(high ? count >> 8 : count);
        }

        void write(const uint8_t data) {
            const auto access = control & kAccessMask;
            if (mode == Mode::TerminalCount) {
                output = false;
                state = State::AwaitingCount;
            }

            if (access == kLowThenHigh && !written_low) {
                written_low = data;
                return;
            }

            if (access == kLowOnly) {
                reload = data;
            } else {
                reload = static_cast<uint16_t>((data << 8) | written_low.value_or(0));
                written_low.reset();
            }
            null_count = true;

            switch (mode) {
                case Mode::TerminalCount:
                case Mode::SoftwareStrobe:
                    state = State::LoadNextClock;
                    break;
                case Mode::RateGenerator:
                case Mode::SquareWave:
                    if (state == State::AwaitingCount) {
                        state = State::LoadNextClock;
                    }
                    break;
                case Mode::OneShot:
                case Mode::HardwareStrobe:
                    if (state == State::AwaitingCount) {
                        state = State::AwaitingTrigger;
                    }
                    break;
            }
        }

        void setGate(const bool level) {
            if (gate == level) {
                return;
            }
            gate = level;

            switch (mode) {
                case Mode::TerminalCount:
                case Mode::SoftwareStrobe:
                    // GATE enables counting in these modes.
                    return;

                case Mode::RateGenerator:
                case Mode::SquareWave:
                    if (!gate) {
                        output = true;
                        return;
                    }
                    break;

                case Mode::OneShot:
                case Mode::HardwareStrobe:
                    if (!gate) {
                        return;
                    }
                    break;
            }

            // A rising edge reloads the programmed count on the next clock.
            if (state != State::AwaitingCount) {
                state = State::LoadNextClock;
            }
        }

        void loadCount() {
            value = reload;
            null_count = false;
            state = State::Counting;
            if (mode == Mode::SquareWave) {
                odd_high_half = output && (reload & 1);
                value &= 0xfffe;
            }
        }

        void decrement() {
            if (!(control & kBcd) || (value & 0x000f)) {
                --value;
            } else if (value & 0x00f0) {
                value -= 0x10 - 9;
            } else if (value & 0x0f00) {
                value -= 0x100 - 0x99;
            } else if (value & 0xf000) {
                value -= 0x1000 - 0x999;
            } else {
                value = 0x9999;
            }
        }

        void tickToTerminal(const bool output_at_zero) {
            decrement();
            if (value == 0 && state == State::Counting) {
                output = output_at_zero;
                state = State::PastTerminal;
            }
        }

        void tick() {
            if (state == State::LoadNextClock) {
                output = mode != Mode::TerminalCount && mode != Mode::OneShot;
                loadCount();
                return;
            }

            if (state != State::Counting && state != State::PastTerminal) {
                return;
            }

            if (state == State::PastTerminal) {
                output = true; // A strobe stays low for exactly one clock.
            }

            switch (mode) {
                case Mode::TerminalCount:
                    if (gate) {
                        tickToTerminal(true);
                    }
                    break;

                case Mode::OneShot:
                    tickToTerminal(true);
                    break;

                case Mode::RateGenerator:
                    if (gate) {
                        decrement();
                        if (value == 0) {
                            loadCount();
                        }
                        output = value != 1;
                    }
                    break;

                case Mode::SquareWave:
                    if (!gate) {
                        break;
                    }

                    // With an odd divisor, zero is visible for the last clock of the high half.
                    if (!(odd_high_half && value == 0)) {
                        decrement();
                        decrement();
                        if (value != 0 || odd_high_half) {
                            break;
                        }
                    }

                    output = !output;
                    loadCount();
                    break;

                case Mode::SoftwareStrobe:
                    if (gate) {
                        tickToTerminal(false);
                    }
                    break;

                case Mode::HardwareStrobe:
                    tickToTerminal(false);
                    break;
            }
        }
    };

    uint64_t ticks_{0};
    Counter counters_[3]{};
};
