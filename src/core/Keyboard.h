// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once

#include <cstdint>
#include <deque>
#include <utility>

// AT keyboard controller and a 101/102-key enhanced keyboard.
class Keyboard {
public:
    enum class KeyKind { Normal, Extended, PrintScreen, Pause };
    struct Key {
        uint8_t set2 = 0;
        KeyKind kind = KeyKind::Normal;
        bool operator==(const Key&) const = default;
    };

    explicit Keyboard(unsigned bus_hz) : bus_hz_(bus_hz) {}
    void reset() { *this = Keyboard{bus_hz_}; }

    uint8_t status() const {
        return 0x10 | (command_byte_ & 0x04) | (command_write_ ? 8 : 0) |
               (busy_ticks_ ? 2 : 0) | (output_full_ ? 1 : 0);
    }

    void write(bool command, uint8_t value) {
        if (busy_ticks_) {
            return;
        }

        command_write_ = command;
        input_ = value;
        // Give firmware time to observe the input-buffer-full bit before consuming the byte.
        busy_ticks_ = 27 * (bus_hz_ / 1'000'000); // About 27 microseconds.
    }

    void tick() {
        if (busy_ticks_ && --busy_ticks_ == 0) {
            if (command_write_) {
                controllerCommand(input_);
            } else {
                dataWrite(input_);
            }
        }

        if (repeat_ticks_ && !(command_byte_ & 0x10) && --repeat_ticks_ == 0) {
            if (scan_codes_.empty()) {
                emitKey(repeat_key_, true);
            }
            // The rate byte encodes a period of (8 + A) * 2^B / 240 seconds.
            repeat_ticks_ = bus_hz_ * (8 + (rate_ & 7)) * (1u << ((rate_ >> 3) & 3)) / 240;
        }

        if (output_full_) {
            return;
        }

        if (!replies_.empty()) {
            output_ = replies_.front();
            replies_.pop_front();
            output_full_ = true;
        } else if (!(command_byte_ & 0x10) && !scan_codes_.empty()) {
            auto& scan = scan_codes_.front();
            if (--scan.ticks) {
                return;
            }

            output_ = scan.byte;
            scan_codes_.pop_front();
            output_full_ = true;
        }
    }

    bool interruptPending() const {
        return output_full_ && (command_byte_ & 1);
    }

    bool a20Enabled() const { return (output_port_ & kGateA20) != 0; }

    bool takeCpuResetRequest() { return std::exchange(cpu_reset_requested_, false); }

    uint8_t readData() {
        // An IRQ1 hook and the BIOS can both read port 60h for the same key.
        // A read clears OBF and IRQ1, but the data stays latched until replaced.
        output_full_ = false;
        return output_;
    }

    void enqueueScanCode(uint8_t code) {
        if (scanning_ && code) {
            queueScanCode(code);
        }
    }

    void keyEvent(Key key, bool pressed) {
        if (!key.set2) {
            return;
        }

        uint8_t modifier = 0;
        if (key.set2 == 0x14) {
            modifier = key.kind == KeyKind::Extended ? 2 : 1;
        }
        if (key.set2 == 0x11) {
            modifier = key.kind == KeyKind::Extended ? 8 : 4;
        }
        if (key.set2 == 0x12) {
            modifier = 16;
        }
        if (key.set2 == 0x59) {
            modifier = 32;
        }
        if (pressed) {
            modifiers_ |= modifier;
        } else {
            modifiers_ &= ~modifier;
        }

        if (!pressed && key == repeat_key_) {
            repeat_ticks_ = 0;
        }
        if (!scanning_) {
            return;
        }

        emitKey(key, pressed);
        if (pressed && key.kind != KeyKind::PrintScreen && key.kind != KeyKind::Pause) {
            switch (key.set2) {
                case 0x11: case 0x12: case 0x14: case 0x59: // Alt, Shift, Ctrl
                case 0x58: case 0x77: case 0x7e: return; // Lock keys
            }
            repeat_key_ = key;
            repeat_ticks_ = (bus_hz_ / 4) * (1 + ((rate_ >> 5) & 3));
        }
    }

private:
    enum class DataDestination { Keyboard, CommandByte, OutputPort };
    static constexpr uint8_t kResetInactive = 0x01;
    static constexpr uint8_t kGateA20 = 0x02;
    static constexpr uint8_t kOutputBufferFull = 0x10;
    static constexpr uint8_t kInputBufferEmpty = 0x20;

    // The 8042 translates each set-2 byte independently. E0 and E1 pass through.
    static uint8_t translate(uint8_t byte) {
        static constexpr uint8_t table[] = {
            0xff,0x43,0x41,0x3f,0x3d,0x3b,0x3c,0x58,0x64,0x44,0x42,0x40,0x3e,0x0f,0x29,0x59,
            0x65,0x38,0x2a,0x70,0x1d,0x10,0x02,0x5a,0x66,0x71,0x2c,0x1f,0x1e,0x11,0x03,0x5b,
            0x67,0x2e,0x2d,0x20,0x12,0x05,0x04,0x5c,0x68,0x39,0x2f,0x21,0x14,0x13,0x06,0x5d,
            0x69,0x31,0x30,0x23,0x22,0x15,0x07,0x5e,0x6a,0x72,0x32,0x24,0x16,0x08,0x09,0x5f,
            0x6b,0x33,0x25,0x17,0x18,0x0b,0x0a,0x60,0x6c,0x34,0x35,0x26,0x27,0x19,0x0c,0x61,
            0x6d,0x73,0x28,0x74,0x1a,0x0d,0x62,0x6e,0x3a,0x36,0x1c,0x1b,0x75,0x2b,0x63,0x76,
            0x55,0x56,0x77,0x78,0x79,0x7a,0x0e,0x7b,0x7c,0x4f,0x7d,0x4b,0x47,0x7e,0x7f,0x6f,
            0x52,0x53,0x50,0x4c,0x4d,0x48,0x01,0x45,0x57,0x4e,0x51,0x4a,0x37,0x49,0x46,0x54
        };
        if (byte < sizeof(table)) {
            return table[byte];
        }
        if (byte == 0x83) {
            return 0x41;
        } // F7
        if (byte == 0x84) {
            return 0x54;
        } // SysRq
        return byte;
    }

    struct ScanCode {
        uint8_t byte;
        unsigned ticks;
    };

    void queueScanCode(uint8_t byte, unsigned frames = 1) {
        // An AT keyboard clocks 11 bits per frame. Model a 12.5 kHz clock
        // and pause transmission while the controller inhibits the keyboard.
        const unsigned frame_ticks = 11 * bus_hz_ / 12'500;
        scan_codes_.push_back({byte, frames * frame_ticks});
    }

    void emitKey(Key key, bool pressed) {
        // Encode a complete key event before adding it to the host output queue.
        // Both native set 1 and the controller's optional translation consume F0 break prefixes.
        bool release = false;
        auto send = [&](uint8_t byte) {
            if (command_byte_ & 0x40) {
                if (byte == 0xf0) {
                    release = true;
                    return;
                }
                byte = translate(byte) | (release ? 0x80 : 0);
            }

            // A translated break still takes two frames on the wire (F0, code).
            queueScanCode(byte, release ? 2 : 1);
            release = false;
        };

        auto part = [&](uint8_t prefix, uint8_t code, bool down) {
            if (prefix) {
                send(prefix);
            }
            if (scan_set_ == 1) {
                send(translate(code) | (down ? 0 : 0x80));
            } else {
                if (!down) {
                    send(0xf0);
                }
                send(code);
            }
        };
        if (key.kind == KeyKind::Pause) {
            if (pressed && (modifiers_ & 3)) { // Ctrl+Pause sends Break.
                part(0xe0, 0x7e, true);
                part(0xe0, 0x7e, false);
            } else if (pressed) {
                part(0xe1, 0x14, true);
                part(0, 0x77, true);
                part(0xe1, 0x14, false);
                part(0, 0x77, false);
            }
        } else if (key.kind == KeyKind::PrintScreen) {
            if (pressed) {
                print_modifiers_ = modifiers_;
            }
            if (print_modifiers_ & 0x0c) {
                part(0, 0x84, pressed); // Alt+Print Screen sends SysRq.
            } else {
                if (!print_modifiers_ && pressed) {
                    part(0xe0, 0x12, true);
                }
                part(0xe0, 0x7c, pressed);
                if (!print_modifiers_ && !pressed) {
                    part(0xe0, 0x12, false);
                }
            }
        } else {
            part(key.kind == KeyKind::Extended ? 0xe0 : 0, key.set2, pressed);
        }
    }

    void keyboardDefaults(bool scanning) {
        scanning_ = scanning;
        scan_set_ = 2;
        rate_ = 0x2b;
        repeat_ticks_ = 0;
        scan_codes_.clear();
    }

    void controllerCommand(uint8_t command) {
        data_destination_ = DataDestination::Keyboard;

        // F0h–FFh pulse the output pins selected by zero bits. Pin 0 resets the CPU.
        if ((command & 0xf0) == 0xf0) {
            if (!(command & kResetInactive)) {
                cpu_reset_requested_ = true;
            }
            return;
        }

        switch (command) {
            case 0x60:
                data_destination_ = DataDestination::CommandByte;
                break;
            case 0x20:
                replies_.push_back(command_byte_);
                break;
            case 0xaa:
                command_byte_ |= 0x04;
                replies_.push_back(0x55);
                break;
            case 0xab:
                replies_.push_back(0x00);
                // Keyboard interface test passed.
                break;
            case 0xad:
                command_byte_ |= 0x10;
                break;
            case 0xae:
                command_byte_ &= ~0x10;
                break;
            case 0xc0:
                replies_.push_back(0xa0);
                // Unlocked, normal operation, color display.
                break;
            case 0xd0:
                // The command has consumed the input byte. Sample OBF before queuing this reply.
                replies_.push_back((output_port_ & ~(kOutputBufferFull | kInputBufferEmpty)) |
                                   kInputBufferEmpty | (output_full_ ? kOutputBufferFull : 0));
                break;
            case 0xd1:
                data_destination_ = DataDestination::OutputPort;
                break;
        }
    }

    void dataWrite(uint8_t value) {
        switch (std::exchange(data_destination_, DataDestination::Keyboard)) {
            case DataDestination::CommandByte:
                command_byte_ = value;
                return;
            case DataDestination::OutputPort:
                if ((output_port_ & kResetInactive) && !(value & kResetInactive)) {
                    cpu_reset_requested_ = true;
                }
                output_port_ = value;
                return;
            case DataDestination::Keyboard:
                break;
        }

        if (keyboard_parameter_ != 0) {
            if (keyboard_parameter_ == 0xf0) {
                if (value > 2) {
                    replies_.push_back(0xfe);
                    return;
                }
                if (value) {
                    scan_set_ = value;
                }
            } else if (keyboard_parameter_ == 0xf3) {
                rate_ = value;
            }
            replies_.push_back(0xfa);
            if (keyboard_parameter_ == 0xf0 && !value) {
                replies_.push_back(command_byte_ & 0x40 ? translate(scan_set_) : scan_set_);
            }
            keyboard_parameter_ = 0;
            return;
        }

        switch (value) {
            case 0xed: // LEDs
            case 0xf0: // Select or query the scan-code set
            case 0xf3: // Typematic rate
                keyboard_parameter_ = value;
                break;
            case 0xf2:
                replies_.push_back(0xfa);
                replies_.push_back(0xab);
                replies_.push_back(command_byte_ & 0x40 ? translate(0x83) : 0x83);
                return;
            case 0xf4: scanning_ = true; break;
            case 0xf5: keyboardDefaults(false); break;
            case 0xf6: keyboardDefaults(true); break;
            case 0xee: replies_.push_back(0xee); return;
            case 0xff:
                keyboardDefaults(true);
                replies_.push_back(0xfa);
                replies_.push_back(0xaa);
                return;
            default: replies_.push_back(0xfe); return;
        }
        replies_.push_back(0xfa);
    }

    uint8_t command_byte_ = 0x10;
    uint8_t input_ = 0;
    unsigned busy_ticks_ = 0;
    bool command_write_ = false;
    bool cpu_reset_requested_ = false;
    DataDestination data_destination_ = DataDestination::Keyboard;
    uint8_t output_port_ = 0xff;
    uint8_t keyboard_parameter_ = 0;
    uint8_t scan_set_ = 2;
    uint8_t rate_ = 0x2b;
    unsigned bus_hz_;
    unsigned repeat_ticks_ = 0;
    Key repeat_key_{};
    uint8_t modifiers_ = 0;
    uint8_t print_modifiers_ = 0;
    bool scanning_ = true;

    uint8_t output_ = 0xff;
    bool output_full_ = false;
    std::deque<uint8_t> replies_;
    std::deque<ScanCode> scan_codes_;
};
