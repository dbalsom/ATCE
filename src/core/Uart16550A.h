// SPDX-License-Identifier: MIT
// Copyright (C) 2022-2027 Daniel Balsom
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <utility>

namespace xtce {

// PC-compatible UART with FIFO mode disabled at reset. All times are in
// periods of the UART crystal, independent of the emulated CPU speed.
class Uart16550A {
public:
    static constexpr unsigned ClockHz = 1'843'200;
    static constexpr uint8_t ParityError = 0x04, FramingError = 0x08, Break = 0x10;

    void reset();
    uint8_t read(unsigned reg);
    void write(unsigned reg, uint8_t data);
    bool interruptPending() const;
    uint64_t clock() const { return clock_; }
    uint32_t frameClocks() const;

    struct DebugState {
        double baud;
        uint8_t ier, iir, fcr, lcr, mcr, lsr, msr, scratch;
        unsigned rx_waiting, tx_waiting;
        uint64_t received, transmitted, overruns;
        uint8_t rx_byte, tx_byte;
        bool irq;
    };

    DebugState debugState() const;

    bool tick() {
        if (++clock_ < next_event_) { return false; }
        service();
        return true;
    }

    // Device-facing byte stream.
    void queueReceive(uint8_t data, uint8_t errors = 0, uint32_t clocks = 0);
    bool receiveIdle() const { return wire_.empty(); }
    void cancelReceive();
    void setTransmitHandler(std::function<void(uint8_t)> handler) { transmit_ = std::move(handler); }
    void setModemInputs(uint8_t lines);
    bool rts() const { return !loopback() && (mcr_ & 2); }
    bool dtr() const { return !loopback() && (mcr_ & 1); }

private:
    struct Character {
        uint8_t data, errors;
    };

    struct Incoming {
        Character byte;
        uint32_t clocks;
    };

    static constexpr uint64_t Never = UINT64_MAX;
    static constexpr unsigned FifoSize = 16;
    static constexpr uint8_t DataReady = 0x01, Overrun = 0x02, ThrEmpty = 0x20, TxEmpty = 0x40, FifoError = 0x80;
    static constexpr uint8_t ErrorMask = ParityError | FramingError | Break;
    static constexpr uint8_t RxEnable = 1, TxEnable = 2, LineEnable = 4, ModemEnable = 8;
    static constexpr uint8_t ModemId = 0, IdleId = 1, TxId = 2, RxId = 4, LineId = 6, TimeoutId = 12;

    bool fifo() const { return fcr_ & 1; }
    bool loopback() const { return mcr_ & 0x10; }
    bool loopBreak() const { return loopback() && (lcr_ & 0x40); }
    unsigned capacity() const { return fifo() ? FifoSize : 1; }
    uint8_t dataMask() const { return uint8_t(0xff >> (3 - (lcr_ & 3))); }
    uint32_t bitClocks() const { return (divisor_ ? divisor_ : 65536u) * 16; }
    uint8_t lineStatus() const;
    uint8_t interruptId() const;
    void updateModem();
    void writeFifoControl(uint8_t data);
    void restartTimeout();
    void receive(Character byte);
    void startTransmit();
    void reschedule();
    void service();

    uint16_t divisor_ = 12; // 9600 baud at reset
    uint8_t ier_ = 0, fcr_ = 0, lcr_ = 0, mcr_ = 0, msr_ = 0, scratch_ = 0;
    uint8_t modem_inputs_ = 0;
    uint8_t last_rx_ = 0, shift_ = 0;
    uint64_t received_ = 0, transmitted_ = 0, overruns_ = 0;
    bool overrun_ = false, timeout_ = false, thre_pending_ = true;
    bool tx_burst_ = false;
    std::deque<Character> rx_;
    std::deque<uint8_t> tx_;
    std::deque<Incoming> wire_;
    std::function<void(uint8_t)> transmit_;
    uint64_t clock_ = 0, next_event_ = Never;
    uint64_t rx_end_ = Never, tx_start_ = Never, tx_end_ = Never;
    uint64_t timeout_at_ = Never, thre_at_ = Never, break_at_ = Never;
};

} // namespace xtce
