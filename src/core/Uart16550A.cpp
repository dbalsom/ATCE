// SPDX-License-Identifier: MIT
// Copyright (C) 2022-2027 Daniel Balsom
// FIFO and interrupt reference: TI PC16550D, https://www.ti.com/lit/ds/symlink/pc16550d.pdf
#include "Uart16550A.h"
#include <algorithm>

namespace xtce {

void Uart16550A::reset() {
    auto handler = std::move(transmit_);
    const auto inputs = modem_inputs_;

    *this = Uart16550A{};
    transmit_ = std::move(handler);
    modem_inputs_ = msr_ = inputs;
}

uint32_t Uart16550A::frameClocks() const {
    const unsigned bits = 1 + 5 + (lcr_ & 3) + ((lcr_ >> 3) & 1); // start, data and parity
    const unsigned stop_halves = !(lcr_ & 4) ? 2 : (lcr_ & 3) ? 4 : 3;

    return bitClocks() * (bits * 2 + stop_halves) / 2;
}

uint8_t Uart16550A::lineStatus() const {
    uint8_t status = overrun_ ? Overrun : 0;

    if (!rx_.empty()) {
        status |= DataReady | rx_.front().errors;
        if (fifo() && std::ranges::any_of(rx_, [](Character c) { return c.errors != 0; })) {
            status |= FifoError;
        }
    }

    if (tx_.empty()) {
        status |= ThrEmpty;
        if (tx_end_ == Never) {
            status |= TxEmpty;
        }
    }

    return status;
}

uint8_t Uart16550A::interruptId() const {
    static constexpr unsigned triggers[] = {1, 4, 8, 14};

    if ((ier_ & LineEnable) && (overrun_ || (!rx_.empty() && rx_.front().errors))) {
        return LineId;
    }

    if (ier_ & RxEnable) {
        if (rx_.size() >= triggers[fcr_ >> 6]) {
            return RxId;
        }
        if (timeout_) {
            return TimeoutId;
        }
    }

    if ((ier_ & TxEnable) && thre_pending_) {
        return TxId;
    }

    if ((ier_ & ModemEnable) && (msr_ & 0x0f)) {
        return ModemId;
    }

    return IdleId;
}

bool Uart16550A::interruptPending() const {
    // OUT2 gates the ISA interrupt pin, independently of what the IIR reports.
    return (mcr_ & 8) && interruptId() != IdleId;
}

Uart16550A::DebugState Uart16550A::debugState() const {
    // Unlike IN instructions a debugger refresh must never acknowledge an interrupt.
    return {double(ClockHz) / bitClocks(), ier_, uint8_t(interruptId() | (fifo() ? 0xc0 : 0)),
            fcr_, lcr_, mcr_, lineStatus(), msr_, scratch_, unsigned(rx_.size()), unsigned(tx_.size()),
            received_, transmitted_, overruns_, rx_.empty() ? last_rx_ : rx_.back().data, shift_, interruptPending()};
}

uint8_t Uart16550A::read(unsigned reg) {
    switch (reg) {
        case 0:
            if (lcr_ & 0x80) {
                return uint8_t(divisor_);
            }

            if (!rx_.empty()) {
                last_rx_ = rx_.front().data;
                rx_.pop_front();
                restartTimeout();
                reschedule();
            }

            return last_rx_;

        case 1:
            return (lcr_ & 0x80) ? uint8_t(divisor_ >> 8) : ier_;

        case 2:
            {
                const auto id = interruptId();
                if (id == TxId) {
                    thre_pending_ = false;
                }

                return id | (fifo() ? 0xc0 : 0);
            }

        case 3:
            return lcr_;

        case 4:
            return mcr_;

        case 5:
            {
                const auto status = lineStatus();
                overrun_ = false;
                if (!rx_.empty()) {
                    rx_.front().errors = 0;
                }

                return status;
            }

        case 6:
            return std::exchange(msr_, uint8_t(msr_ & 0xf0));

        case 7:
            return scratch_;

        default:
            return 0xff;
    }
}

void Uart16550A::write(unsigned reg, uint8_t data) {
    const bool was_break = loopBreak();

    switch (reg) {
        case 0:
            if (lcr_ & 0x80) {
                divisor_ = (divisor_ & 0xff00) | data;
            } else if (tx_.size() < capacity()) {
                tx_.push_back(data);
                if (tx_.size() >= 2) {
                    tx_burst_ = true;
                }

                thre_pending_ = false;
                thre_at_ = Never;

                if (tx_end_ == Never && tx_start_ == Never) {
                    tx_start_ = clock_ + 1;
                }
            }
            break;

        case 1:
            if (lcr_ & 0x80) {
                divisor_ = (divisor_ & 0xff) | (uint16_t(data) << 8);
            } else {
                if ((data & TxEnable) && !(ier_ & TxEnable) && tx_.empty()) {
                    thre_pending_ = true;
                }

                ier_ = data & 0x0f;
            }
            break;

        case 2:
            writeFifoControl(data);
            break;

        case 3:
            lcr_ = data;
            break;

        case 4:
            mcr_ = data & 0x1f;
            updateModem();
            break;

        case 7:
            scratch_ = data;
            break;

        default:
            return; // LSR and MSR are read-only
    }

    if (was_break != loopBreak()) {
        break_at_ = loopBreak() ? clock_ + frameClocks() : Never;
    }

    reschedule();
}

void Uart16550A::writeFifoControl(uint8_t data) {
    const bool changed = (data ^ fcr_) & 1;
    fcr_ = (data & 1) ? data & 0xc9 : 0;

    // The two reset bits self-clear. Neither reset cancels a character in a shifter.
    if (changed || (fifo() && (data & 2))) {
        rx_.clear();
        overrun_ = false;
        restartTimeout();
    }

    if (changed || (fifo() && (data & 4))) {
        tx_.clear();
        tx_start_ = thre_at_ = Never;
        tx_burst_ = false;
        thre_pending_ = true;
    }
}

void Uart16550A::setModemInputs(uint8_t lines) {
    modem_inputs_ = lines & 0xf0;
    updateModem();
    next_event_ = clock_ + 1; // resample the ISA interrupt line on the next UART clock
}

void Uart16550A::updateModem() {
    // In loopback RTS, DTR, OUT1 and OUT2 drive CTS, DSR, RI and DCD, respectively.
    const uint8_t lines = loopback() ? uint8_t(((mcr_ & 2) << 3) | ((mcr_ & 1) << 5) | ((mcr_ & 12) << 4))
                                     : modem_inputs_;
    const uint8_t changes = (lines ^ msr_) >> 4;
    const bool trailing_ring = (msr_ & 0x40) && !(lines & 0x40);

    msr_ = lines | (msr_ & 0x0f) | (changes & 0x0b) | (trailing_ring ? 4 : 0);
}

void Uart16550A::restartTimeout() {
    timeout_ = false;
    timeout_at_ = fifo() && !rx_.empty() ? clock_ + 4ull * frameClocks() : Never;
}

void Uart16550A::receive(Character byte) {
    ++received_;

    if (rx_.size() == capacity()) {
        ++overruns_;
        overrun_ = true;

        if (fifo()) {
            return; // discard the incoming character when the FIFO is full
        }

        rx_.pop_front(); // the unbuffered RBR is overwritten
    }

    byte.data &= dataMask();
    rx_.push_back(byte);
    restartTimeout();
}

void Uart16550A::queueReceive(uint8_t data, uint8_t errors, uint32_t clocks) {
    if (!clocks) {
        clocks = frameClocks();
    }

    if (wire_.empty()) {
        // By default, the RX shifter will take a full character time to deliver the first byte.
        rx_end_ = clock_ + clocks;
    }

    wire_.push_back({{data, uint8_t(errors & ErrorMask)}, clocks});
    reschedule();
}

void Uart16550A::cancelReceive() {
    wire_.clear();
    rx_end_ = Never;
    reschedule();
}

void Uart16550A::startTransmit() {
    // Loading an idle shifter is observed on the first clock after THR is written.
    const auto start = tx_start_ == Never ? clock_ : clock_ - 1;
    tx_start_ = Never;
    shift_ = tx_.front() & dataMask();
    tx_.pop_front();
    tx_end_ = start + frameClocks();

    if (tx_.empty()) {
        // A lone byte in FIFO mode delays the empty interrupt until the last stop bit.
        if (fifo() && !tx_burst_) {
            thre_at_ = tx_end_ - bitClocks();
        } else {
            thre_pending_ = true;
        }

        tx_burst_ = false;
    }
}

void Uart16550A::reschedule() {
    next_event_ = std::min({rx_end_, tx_start_, tx_end_, timeout_at_, thre_at_, break_at_});
}

void Uart16550A::service() {
    if (clock_ == timeout_at_) {
        timeout_at_ = Never;
        timeout_ = true;
    }

    if (clock_ == rx_end_) {
        if (!loopback()) {
            receive(wire_.front().byte);
        }

        wire_.pop_front();
        rx_end_ = wire_.empty() ? Never : clock_ + wire_.front().clocks;
    }

    if (clock_ == break_at_) {
        break_at_ = Never;
        receive({0, Break | FramingError});
    }

    if (clock_ == thre_at_) {
        thre_at_ = Never;
        thre_pending_ = true;
    }

    if (clock_ == tx_end_) {
        tx_end_ = Never;
        ++transmitted_;

        if (!(lcr_ & 0x40)) {
            if (loopback()) {
                receive({shift_, 0});
            } else if (transmit_) {
                transmit_(shift_);
            }
        }

        if (!tx_.empty()) {
            startTransmit();
        }
    }

    if (clock_ == tx_start_) {
        startTransmit();
    }

    reschedule();
}

} // namespace xtce
