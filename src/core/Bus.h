// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once

#include <array>
#include <cassert>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>
#include "../atce.h"
#include "Log.h"
#include "cpu_types.h"

#include "AtClock.h"
#include "Memory.h"
#include "Dmac.h"
#include "Fdc.h"
#include "IdeController.h"
#include "Keyboard.h"
#include "Pic.h"
#include "Pit.h"
#include "Rtc.h"
#include "Serial.h"
#include "vga/Vga.h"

class Bus
{
public:
    // A 16-bit ISA adapter exchanges one word per DACK on channels 5-7.
    class WordDmaDevice {
    public:
        virtual ~WordDmaDevice() = default;
        virtual uint16_t readDmaWord() = 0;
        virtual void writeDmaWord(uint16_t value) = 0;
        virtual void dmaTerminalCount() = 0;
    };

    // CPU-side signals for the current physical transfer. The host API carries
    // a byte in bits 7..0; an odd byte travels on D15..8 on the motherboard.
    struct DataBus {
        uint32_t address = 0;
        uint16_t data = 0;
        bool bhe_n = true;
        bool lowEnabled() const { return !(address & 1); }
        bool highEnabled() const { return !bhe_n; }
        void drive(uint16_t value) {
            if (!lowEnabled()) { data = uint16_t((value & 0xff) << 8); }
            else { data = highEnabled() ? value : uint16_t(value & 0xff); }
        }
        uint16_t value() const { return lowEnabled() ? data : uint16_t(data >> 8); }
    };
    const DataBus& dataBus() const { return data_bus_; }
    std::optional<uint8_t> postCode() const { return post_code_; }
    [[nodiscard]] const AtClock& clock() const { return clock_; }

    explicit Bus(const uint32_t conventional_kib = Memory::kMaxConventionalKiB,
                 const uint32_t extended_kib = Memory::kMaxExtendedKiB,
                 VideoConfig video = {}, xtce::SerialConfig serial = {},
                 FloppyDriveTypes floppy_types = kDefaultFloppyDrives,
                 AtCrystal crystal = AtClock::kDefaultCrystal)
        : clock_(crystal), memory_(conventional_kib, extended_kib), vga_(video), ide_(clock_.busHz()),
          serial_(serial), fdc_(floppy_types), kb_(clock_.busHz()) {
        pit_.setGate(0, true);
        pit_.setGate(1, true);
        // Wire DMAC & PIC to the FDC so it can perform DMA and execute interrupts.
        fdc_.attachDMAC(&dmac_);
        fdc_.attachPIC(&pic_);
    }

    Memory& memory() { return memory_; }
    const Memory& memory() const { return memory_; }
    void loadBios(std::span<const uint8_t> image, std::optional<uint32_t> base = {}) {
        memory_.loadBios(image, base);
    }
    void mountRom(uint32_t base, std::span<const uint8_t> image) { memory_.mountRom(base, image); }
    [[nodiscard]] bool isRom(uint32_t address) const { return memory_.romByte(address) != nullptr; }

    // Device accessors
    Vga& vga() { return vga_; }
    const Vga& vga() const { return vga_; }
    PIC* pic() { return &pic_; }
    RTC& rtc() { return rtc_; }
    PIT* pit() { return &pit_; }
    IdeController& ide() { return ide_; }
    xtce::SerialController& serial() { return serial_; }
    FDC* fdc() { return &fdc_; }
    DMAC* dmac() { return &dmac_; }
    DMAC* secondaryDmac() { return &secondary_dmac_; }

    void attachWordDmaDevice(const unsigned channel, WordDmaDevice* device) {
        if (channel < 5 || channel > 7) {
            throw std::invalid_argument("word DMA requires channel 5, 6 or 7");
        }
        word_dma_devices_[channel - 5] = device;
    }

    void setDMARequestLine(const unsigned channel, const bool asserted) {
        if (channel == 4 || channel > 7) {
            throw std::invalid_argument("invalid ISA DMA request channel");
        }
        auto& controller = channel < 4 ? dmac_ : secondary_dmac_;
        controller.setDMARequestLine(channel & 3, asserted);
    }

    void keyEvent(Keyboard::Key key, bool pressed) { kb_.keyEvent(key, pressed); }
    void enqueueScanCode(const uint8_t scancode) { kb_.enqueueScanCode(scancode); }

    bool takeCpuResetRequest() {
        const bool keyboard_reset = kb_.takeCpuResetRequest();

        // The 286 drives A1 low for SHUTDOWN and high for ordinary HLT.
        // Wait until READY ends the status cycle before pulsing CPU RESET.
        // The shutdown decoder is type-2 sheet 21 of the 5170 Technical Reference.
        if (bus_status_ == BusStatus::Halt && passive_or_halt_ && !(address_ & 2)) {
            bus_status_ = BusStatus::Passive;
            return true;
        }

        return keyboard_reset;
    }

    // Read a byte from a physical address without changing bus state.
    // This allows tools (disassembler/UI) to inspect memory (RAM or ROM) directly.
    [[nodiscard]] uint8_t peek(const uint32_t address) const {
        if (const auto* byte = memory_.romByte(address)) { return *byte; }
        if (memory_.isRam(address)) { return memory_.readRam(address); }
        return vga_.peekMem(address);
    }

    // Debug writes use the same writable RAM and video regions as CPU writes.
    void writeMemoryByte(uint32_t address, uint8_t data) {
        if (isRom(address)) { return; }
        if (memory_.isRam(address)) {
            memory_.writeRam(address, data);
        } else {
            vga_.writeMem(address, data);
        }
    }

    void reset() {
        memory_.clearRam();
        data_bus_ = {};
        post_code_.reset();
        nmi_masked_ = true;
        dmac_.reset();
        secondary_dmac_.reset();
        std::ranges::fill(dma_pages_, 0);
        pic_.reset();
        secondary_pic_.reset();
        rtc_.reset();
        pit_.reset();
        system_control_b_ = kDisableParityCheck | kDisableChannelCheck;
        pit_.setGate(2, false);
        last_counter2_output_ = pit_.getOutput(2);
        ide_.reset();
        serial_.reset();
        fdc_.reset();
        kb_.reset();
        vga_.reset();
        clock_.reset();
        serial_clock_ = 0;
        pit_phase_ = 0;
        last_counter0_output_ = false;
        last_counter1_output_ = true;
        refresh_pending_ = false;
        servicing_refresh_ = false;
        refresh_toggle_ = false;
        refresh_row_ = 0;
        address_ = 0;
        bus_status_ = BusStatus::Passive;
        cycle_ = 0;
        conversion_phase_ = ConversionPhase::Idle;
        conversion_write_valid_ = false;
        dma_state_ = sIdle;
        passive_or_halt_ = true;
        lock_ = false;
        previous_passive_or_halt_ = true;
        last_non_dma_ready_ = true;
        last_irq6_ = false;
    }

    void stubInit() {
        pic_.stubInit();
        pit_.stubInit();
        pit_.setGate(2, system_control_b_ & kTimer2Gate);
        updateSpeaker();
        pit_phase_ = 0;
        last_counter0_output_ = true;
    }

    void setSpeakerCallback(PcSpeakerCallback callback) { speaker_callback_ = std::move(callback); }

    [[nodiscard]] bool speakerLevel() const { return pit_.getOutput(2) && (system_control_b_ & kSpeakerEnable); }

    void startAccess(const uint32_t address, const BusStatus bus_status, const unsigned width = 1) {
        if (width != 1 && (width != 2 || (address & 1))) {
            throw std::invalid_argument("a 286 bus cycle requires a byte or an aligned word");
        }
        cpu_address_mask_ = addressMask(bus_status);
        if (!kb_.a20Enabled() && (bus_status == BusStatus::InstructionFetch || bus_status == BusStatus::MemoryRead ||
                                  bus_status == BusStatus::MemoryWrite)) {
            cpu_address_mask_ &= ~(1u << 20);
        }
        data_bus_ = {address & cpu_address_mask_, 0, width == 1 && !(address & 1)};
        startByteAccess(data_bus_.address, bus_status);
        conversion_phase_ = ConversionPhase::Idle;
        if (width == 2 && needsDataConversion(address_, bus_status)) {
            conversion_phase_ = ConversionPhase::Data;
            conversion_address_ = address_;
            conversion_lane_ = 0;
            conversion_read_data_ = 0;
            conversion_write_valid_ = false;
        }
    }

    // The CPU drives write data before sampling READY. A converted write must
    // reach both ISA bytes before the CPU's word transfer can complete.
    void driveWriteData(uint16_t value) {
        if (conversion_phase_ == ConversionPhase::Idle) {
            data_bus_.drive(value);
        } else if (!conversion_write_valid_) {
            data_bus_.drive(value);
            conversion_write_data_ = value;
            conversion_write_valid_ = true;
        }
    }

    void tick() {
        const auto osc_ticks = clock_.tick();
        // The RTC and UARTs have independent crystals, each slower than CLK.
        rtc_clock_ += 32768;
        if (rtc_clock_ >= clock_.busHz()) {
            rtc_clock_ -= clock_.busHz();
            rtc_.tick();
            setIRQLine(8, rtc_.interruptPending());
        }
        serial_clock_ += xtce::Uart16550A::ClockHz;
        if (serial_clock_ >= clock_.busHz()) {
            serial_clock_ -= clock_.busHz();
            if (serial_.tick()) { updateSerialIrqs(); }
        }
        if (ide_.isEnabled()) {
            if (ide_.isBusy()) {
                ide_.tick();
            }
            setIRQLine(14, ide_.interruptPending());
        }
        vga_.advanceOsc(osc_ticks);
        setIRQLine(9, vga_.interruptPending()); // ISA IRQ2 on the AT
        pit_phase_ += osc_ticks;
        if (pit_phase_ >= AtClock::kPitDivider) {
            pit_phase_ -= AtClock::kPitDivider;
            pit_.tick();
            bool counter0Output = pit_.getOutput(0);
            if (last_counter0_output_ != counter0Output) {
                pic_.setIRQLine(0, counter0Output);
            }
            last_counter0_output_ = counter0Output;

            // PIT channel 1 requests an AT refresh bus cycle independently of ISA DMA.
            const bool counter1Output = pit_.getOutput(1);
            if (counter1Output && !last_counter1_output_) {
                refresh_pending_ = true;
            }
            last_counter1_output_ = counter1Output;

            updateSpeaker();

            // Keep the floppy controller's coarse delay timer at OSC / 49152.
            if ((pit_.getTicks() & 0xfff) == 0) {
                fdc_.tick();
            }
        }

        kb_.tick();
        setIRQLine(1, kb_.interruptPending());

        // // Handle FDC interrupts
        // if (_fdc.pollIrq()) {
        //     //xtce::log::debug() << "FDC IRQ 6 detected\n" << std::flush;
        //     if (!_lastIRQ6) {
        //         xtce::log::debug() << "FDC IRQ 6 asserted\n" << std::flush;
        //     }
        //     _pic.setIRQLine(6, true);
        //     _lastIRQ6 = true;
        // }
        // else {
        //     _pic.setIRQLine(6, false);
        //     _lastIRQ6 = false;
        // }

        updateDmaCascade();
        switch (dma_state_) {
            case sIdle:
                if (refresh_pending_ || secondary_dmac_.getHoldRequestLine()) {
                    dma_state_ = sDREQ;
                }
                break;
            case sDREQ:
                dma_state_ = sHRQ; //(_passiveOrHalt && !_previousLock) ? sHRQ : sHoldWait;
                break;
            case sHRQ: {
                // A write to DMA port 00h samples the previous clock's READY
                // (the U90/U101 fix). Only the HOLD grant needs this sample.
                const bool use_previous_ready = bus_status_ == BusStatus::IoWrite && decodeIoPort(address_) == 0x00;
                const bool ready = use_previous_ready ? last_non_dma_ready_ : nonDMAReady();
                if ((passive_or_halt_ || previous_passive_or_halt_) && !lock_ && ready &&
                    dataConversionReady()) {
                    servicing_refresh_ = refresh_pending_;
                    refresh_pending_ = false;
                    dma_state_ = (servicing_refresh_ || acknowledgeDma()) ? sAEN : sIdle;
                }
                break;
            }
            // case sHoldWait:
            //     if (_passiveOrHalt && !_previousLock)
            //         _dmaState = _lastNonDMAReady ? sAEN : sPreAEN;
            //     break;
            // case sPreAEN:
            //     if (_lastNonDMAReady)
            //         _dmaState = sAEN;
            //     break;
            case sAEN:
                dma_state_ = s0;
                break;
            case s0:
                dma_state_ = s1;
                break;
            case s1:
                dma_state_ = s2;
                break;
            case s2:
                if (servicing_refresh_) {
                    refresh_toggle_ = !refresh_toggle_;
                } else {
                    serviceDmaTransfer();
                }

                dma_state_ = s3;
                break;
            case s3:
                dma_state_ = s4;
                break;
            case s4:
                dma_state_ = sDelayedT1;
                dmac_.dmaCompleted();
                secondary_dmac_.dmaCompleted();
                if (servicing_refresh_) {
                    ++refresh_row_;
                }
                servicing_refresh_ = false;
                break;
            case sDelayedT1:
                dma_state_ = sDelayedT2;
                cycle_ = 0;
                break;
            case sDelayedT2:
                dma_state_ = sDelayedT3;
                break;
            case sDelayedT3:
                dma_state_ = sIdle;
                break;
            default:
                break;
        }
        previous_passive_or_halt_ = passive_or_halt_;

        // Capture READY before advancing the bus phase, for the next HOLD decision.
        if (dma_state_ == sHRQ) {
            last_non_dma_ready_ = nonDMAReady();
        }
        if (conversion_phase_ == ConversionPhase::Idle || (!getAEN() && dmaReady())) {
            ++cycle_;
            tickDataConverter();
        }
    }

    bool ready() {
        return dmaReady() && nonDMAReady() && dataConversionReady() &&
            (conversion_phase_ == ConversionPhase::Idle || !getAEN());
    }

    // Complete the native CPU transfer. ISA words were already transferred by
    // the converter while READY was low; reads here consume its latched data.
    // Motherboard RAM and ROM accept either width in the original CPU cycle.
    uint16_t readTransfer(uint32_t address, unsigned width, BusStatus operation) {
        assert(width == 1 || width == 2);
        address &= cpu_address_mask_;
        assert(address == data_bus_.address);
        if (conversion_phase_ != ConversionPhase::Idle) {
            assert(width == 2 && conversion_phase_ == ConversionPhase::Complete && address == conversion_address_);
            data_bus_.drive(conversion_read_data_);
        } else if (operation == BusStatus::IoRead) {
            assert(address == address_ && operation == bus_status_);
            data_bus_.drive(width == 2 ? ide_.readData() : read());
        } else if (memory_.directRam(address)) {
            data_bus_.drive(width == 2 ? memory_.readRamWord(address) : memory_.readRam(address));
        } else {
            data_bus_.data = 0;
            if (data_bus_.lowEnabled()) { data_bus_.data = readMemoryByte(address); }
            if (data_bus_.highEnabled()) { data_bus_.data |= static_cast<uint16_t>(readMemoryByte(address | 1u)) << 8; }
        }
        return data_bus_.value();
    }

    void writeTransfer(uint32_t address, uint16_t value, unsigned width, BusStatus operation) {
        address &= cpu_address_mask_;
        assert(address == data_bus_.address);
        if (conversion_phase_ != ConversionPhase::Idle) {
            assert(width == 2 && conversion_phase_ == ConversionPhase::Complete && address == conversion_address_);
            assert(conversion_write_valid_ && value == conversion_write_data_);
            return;
        }
        data_bus_.drive(value);
        if (operation == BusStatus::IoWrite) {
            assert(address == address_ && operation == bus_status_);
            if (width == 2) {
                ide_.writeData(value);
            } else {
                write(uint8_t(data_bus_.value()));
            }
        } else if (memory_.directRam(address)) {
            if (width == 2) { memory_.writeRamWord(address, value); }
            else { memory_.writeRam(address, uint8_t(value)); }
        } else {
            if (data_bus_.lowEnabled()) { writeMemoryByte(address, uint8_t(data_bus_.data)); }
            if (data_bus_.highEnabled()) { writeMemoryByte(address | 1u, uint8_t(data_bus_.data >> 8)); }
        }
    }

    void write(uint8_t data) {
        if (bus_status_ != BusStatus::IoWrite) {
            writeMemoryByte(address_, data);
            return;
        }

        // The POST card observes the port on the bus before the planar decodes its aliases.
        if (address_ == 0x0080) {
            post_code_ = data;
        }

        switch (decodeIoPort(address_)) {
            case 0x00:
                dmac_.write(address_ & 0x0f, data);
                break;
            case 0xc0:
                secondary_dmac_.write((address_ >> 1) & 0x0f, data);
                break;
            case 0x20:
                pic_.write(address_ & 1, data);
                break;
            case 0x40:
                pit_.write(address_ & 3, data);
                updateSpeaker();
                break;
            case 0x60:
                kb_.write(false, data);
                break;
            case 0x61:
                writeSystemControlPortB(data);
                break;
            case 0x64:
                kb_.write(true, data);
                break;
            case 0x70:
                nmi_masked_ = (data & 0x80) != 0;
                rtc_.select(data);
                break;
            case 0x71:
                rtc_.write(data);
                setIRQLine(8, rtc_.interruptPending());
                break;
            case 0xa0:
                secondary_pic_.write(address_ & 1, data);
                updatePicCascade();
                break;
            case 0x80:
                dma_pages_[address_ & 0x0f] = data;
                break;
            case 0x03c0:
                vga_.writeIO(address_ & 0x3ff, data);
                setIRQLine(9, vga_.interruptPending());
                break;
            case IdeController::kDataPort:
            case IdeController::kControlPort:
                ide_.writeRegister(address_, data);
                setIRQLine(14, ide_.interruptPending());
                break;
            case 0x03f0:
                fdc_.writeIO(address_ - 0x03f0, data);
                break;
            case xtce::SerialController::Com1:
            case xtce::SerialController::Com2:
                serial_.write(address_, data);
                updateSerialIrqs();
                break;
        }
    }

    uint8_t read() {
        if (bus_status_ == BusStatus::InterruptAcknowledge) {
            // Interrupt acknowledge
            const auto i = pic_.interruptAcknowledge(&secondary_pic_);
            updatePicCascade();
            if (i != 0xFF && i != 0x08) {
                xtce::log::trace() << "Interrupt acknowledge: vector " << std::hex << static_cast<int>(i) << std::dec
                                   << "\n"
                                   << std::flush;
            }
            return i;
        }
        if (bus_status_ == BusStatus::IoRead) {
            switch (decodeIoPort(address_)) {
                case 0x00:
                    return dmac_.read(address_ & 0x0f);
                case 0xc0:
                    updateDmaCascade();
                    return secondary_dmac_.read((address_ >> 1) & 0x0f);
                case 0x20:
                    return pic_.read(address_ & 1);
                case 0x40:
                    return pit_.read(address_ & 3);
                case 0x60:
                    {
                        const auto data = kb_.readData();
                        pic_.setIRQLine(1, false);
                        return data;
                    }
                case 0x61:
                    return readSystemControlPortB();
                case 0x64:
                    return kb_.status();
                case 0x71:
                    {
                        const auto value = rtc_.read();
                        setIRQLine(8, rtc_.interruptPending());
                        return value;
                    }
                case 0xa0:
                    {
                        const auto value = secondary_pic_.read(address_ & 1);
                        updatePicCascade();
                        return value;
                    }
                case 0x80:
                    return dma_pages_[address_ & 0x0f];
                case 0x03c0:
                    return vga_.readIO(address_ & 0x3ff);
                case IdeController::kDataPort:
                case IdeController::kControlPort: {
                    const auto value = ide_.readRegister(address_);
                    setIRQLine(14, ide_.interruptPending());
                    return value;
                }
                case 0x03f0:
                    return fdc_.readIO(address_ - 0x03f0);
                case xtce::SerialController::Com1:
                case xtce::SerialController::Com2: {
                    const auto value = serial_.read(address_);
                    updateSerialIrqs();
                    return value;
                }
                default:
                    return 0xff;
            }
        }

        return readMemoryByte(address_);
    }

    // Device IRQs 8-15 connect to inputs 0-7 of the secondary PIC.
    void setIRQLine(unsigned irq, bool asserted) {
        assert(irq < 16);
        auto& controller = irq < 8 ? pic_ : secondary_pic_;
        const unsigned input = irq & 7;
        if (asserted == bool(controller.getIRQLines() & (1u << input))) {
            return;
        }

        controller.setIRQLine(input, asserted);
        if (irq >= 8) {
            updatePicCascade();
        }
    }

    bool interruptPending() { return pic_.interruptPending(); }

    [[nodiscard]] int pitBits() const {
        return (pit_phase_ >= AtClock::kPitDivider / 2 ? 1 : 0) | ((system_control_b_ & kTimer2Gate) ? 2 : 0) |
               (pit_.getOutput(2) ? 4 : 0);
    }

    void setPassiveOrHalt(const bool v) { passive_or_halt_ = v; }

    [[nodiscard]] bool getAEN() const {
        return dma_state_ == sAEN || dma_state_ == s0 || dma_state_ == s1 || dma_state_ == s2 || dma_state_ == s3 ||
            dma_state_ == sWait || dma_state_ == s4;
    }

    [[nodiscard]] uint8_t getDMA() const { return dmac_.getRequestLines() | (dack0() ? 0x10 : 0); }

    [[nodiscard]] BusStatus getBusOperation() const {
        switch (dma_state_) {
            case s2:
                return BusStatus::MemoryRead;
            case s3:
                return servicing_refresh_ ? BusStatus::Passive : BusStatus::IoWrite;
            default:
                return BusStatus::Passive;
        }
    }

    [[nodiscard]] bool getDMAS3() const { return dma_state_ == s3; }
    [[nodiscard]] bool getDMADelayedT2() const { return dma_state_ == sDelayedT2; }

    [[nodiscard]] uint32_t getDMAAddress() const {
        if (servicing_refresh_) {
            // The refresh page drives A16-A23 and the LS590 row counter drives A0-A7.
            return (static_cast<uint32_t>(dma_pages_[kRefreshPage]) << 16) | refresh_row_;
        }

        const int local = secondary_dmac_.getActiveChannel();
        if (local > 0) {
            // A word channel drives A1-A16. Its page supplies only A17-A23.
            const uint8_t page = dma_pages_[kWordChannelPages[local - 1]];
            return (static_cast<uint32_t>(page & 0xfe) << 16) |
                   (static_cast<uint32_t>(secondary_dmac_.getAddress()) << 1);
        }
        const int channel = dmac_.getActiveChannel();
        if (channel < 0) {
            return 0;
        }
        return (static_cast<uint32_t>(dma_pages_[kByteChannelPages[channel]]) << 16) | dmac_.getAddress();
    }

    void setLock(bool lock) { lock_ = lock; }
    [[nodiscard]] uint8_t getIRQLines() const { return pic_.getIRQLines(); }

    [[nodiscard]] uint8_t getDMAS() const {
        if (dma_state_ == sAEN || dma_state_ == s0 || dma_state_ == s1 || dma_state_ == s2 || dma_state_ == s3 ||
            dma_state_ == sWait) {
            return 3;
        }
        if (dma_state_ == sHRQ || dma_state_ == sHoldWait || dma_state_ == sPreAEN) {
            return 1;
        }
        return 0;
    }

private:
    void updateSerialIrqs() {
        setIRQLine(4, serial_.port(0).interruptPending());
        setIRQLine(3, serial_.port(1).interruptPending());
    }

    // Peeks should not set the EGA/VGA latches
    uint8_t readMemoryByte(uint32_t address) {
        if (address >= 0xa0000 && address < Vga::RomBase && !isRom(address)) {
            return vga_.readMem(address);
        }
        return peek(address);
    }

    void updatePicCascade() {
        // The secondary PIC's INT output drives IRQ2 on the primary PIC.
        const bool asserted = secondary_pic_.interruptPending();
        if (asserted != bool(pic_.getIRQLines() & 4)) {
            pic_.setIRQLine(2, asserted);
        }
    }

    enum class ConversionPhase
    {
        Idle,
        Data,
        Recovery,
        NextByte,
        Complete
    };

    static uint16_t decodeIoPort(const uint16_t port) {
        // IBM 5170 U123 selects a 32-port block with A5-A7 when A8 and A9 are low.
        // A10-A15 are unconnected to the planar decoder (Type 1 sheet 13, Type 2 sheet 12).
        if ((port & 0x0300) == 0) {
            switch (port & 0x00e0) {
                case 0x00:
                    return 0x00; // DMA controller 1 uses A0-A3.
                case 0x20:
                    return 0x20; // Primary PIC uses A0.
                case 0x40:
                    return 0x40; // PIT uses A0-A1.
                case 0x60:
                    // A4 selects the RTC bank. In the keyboard bank, odd ports
                    // select system port B and A2 selects 8042 data or status/command.
                    if (port & 0x10) { return 0x70 | (port & 1); }
                    if (port & 1) { return 0x61; }
                    return 0x60 | (port & 4);
                case 0x80:
                    return 0x80; // LS612 register select uses A0-A3.
                case 0xa0:
                    return 0xa0; // Secondary PIC uses A0.
                case 0xc0:
                    return 0xc0; // DMA controller 2 selects registers with A1-A4.
            }
        }

        // The card selects the active monochrome or color CRTC.
        const auto video_block = port & 0x03f0;
        if (video_block >= 0x03b0 && video_block <= 0x03d0) { return 0x03c0; }
        if (port >= IdeController::kDataPort && port <= IdeController::kDataPort + 7) {
            return IdeController::kDataPort;
        }
        if (port == IdeController::kControlPort) { return port; }
        if (port >= 0x03f0 && port <= 0x03f7) { return 0x03f0; }
        const auto serial_base = port & 0xfff8;
        if (serial_base == xtce::SerialController::Com1 || serial_base == xtce::SerialController::Com2) {
            return serial_base;
        }
        return port;
    }

    static uint32_t addressMask(BusStatus operation) {
        return operation == BusStatus::IoRead || operation == BusStatus::IoWrite ? 0xffff : 0xffffff;
    }

    // Either populated ROM socket selects a native word cycle. An empty
    // socket returns open bus on its half of the word.
    [[nodiscard]] bool isNativeMemory(uint32_t address) const {
        return memory_.isRam(address) || memory_.isNativeRom(address) || memory_.isNativeRom(address ^ 1u);
    }

    // U87 asserts -DATA CONV when both CPU lanes are active on an
    // 8-bit device. The converter restarts cycle_ for the second byte.
    bool needsDataConversion(uint32_t address, BusStatus operation) const {
        if (operation == BusStatus::IoRead || operation == BusStatus::IoWrite) {
            // Only the ATA data register connects both ISA byte lanes.
            return address != IdeController::kDataPort;
        }
        if (operation == BusStatus::MemoryRead || operation == BusStatus::MemoryWrite ||
            operation == BusStatus::InstructionFetch) {
            return address < 0x100000 && !isNativeMemory(address);
        }
        return false;
    }

    void startByteAccess(uint32_t address, BusStatus operation) {
        address_ = address;
        bus_status_ = operation;
        cycle_ = 0;
    }

    bool dataConversionReady() const {
        return conversion_phase_ == ConversionPhase::Idle || conversion_phase_ == ConversionPhase::Complete;
    }

    void tickDataConverter() {
        switch (conversion_phase_) {
            case ConversionPhase::Data:
                {
                    // T1 and T2 precede the data phase. I/O can also add Tw through
                    // nonDMAReady(); memory on ISA uses the same byte sequencing.
                    const bool writing = bus_status_ == BusStatus::IoWrite || bus_status_ == BusStatus::MemoryWrite;
                    if (cycle_ < 2 || !nonDMAReady() || (writing && !conversion_write_valid_)) {
                        return;
                    }
                    if (writing) {
                        write(uint8_t(conversion_write_data_ >> (8 * conversion_lane_)));
                    }
                    else {
                        conversion_read_data_ |= uint16_t(read()) << (8 * conversion_lane_);
                    }
                    conversion_phase_ = conversion_lane_ == 0 ? ConversionPhase::Recovery : ConversionPhase::Complete;
                    break;
                }
            case ConversionPhase::Recovery:
                // Finish the low byte's T4 before starting the high byte's T1.
                conversion_phase_ = ConversionPhase::NextByte;
                break;
            case ConversionPhase::NextByte:
                conversion_lane_ = 1;
                startByteAccess((conversion_address_ + 1) & addressMask(bus_status_), bus_status_);
                conversion_phase_ = ConversionPhase::Data;
                break;
            default:
                break;
        }
    }


    [[nodiscard]] bool dmaReady() const {
        if (dma_state_ == s1 || dma_state_ == s2 || dma_state_ == s3 || dma_state_ == sWait || dma_state_ == s4 ||
            dma_state_ == sDelayedT1 || dma_state_ == sDelayedT2 /*|| _dmaState == sDelayedT3*/) {
            return false;
        }
        return true;
    }

    // IBM 5170 Technical Reference, Type 2 planar, sheets 6 and 11.
    // U87 (IBM 1501824) uses the Q1 and Q4 taps of U93 to assert -END CYC.
    // Recovered CUPL with RES_0WS high (inactive), where # is OR and ! is NOT
    //   !END_CYC = Q4 # (Q1 & FSYS_16 & RAS)
    //                 # (Q1 & !IO_CS_16 & (!IOR # AIOW))
    // https://github.com/rodneyknaap/atx-286at-v1-mainboard/blob/main/U87_revision_7.PLD#L51-L57
    //
    // cycle_ counts elapsed clocks before the completion clock. Q1 gives
    // one Tw (2 elapsed, 3 total). Q4 follows three clocks later, giving
    // four Tw (5 elapsed, 6 total).
    //
    // IOCHRDY and zero-wait overrides are not modelled yet
    [[nodiscard]] bool nonDMAReady() const {
        switch (bus_status_) {
            case BusStatus::IoRead:
            case BusStatus::IoWrite:
                // Only the IDE data port pulls IO_CS_16 low in this model.
                // Port 61h and its aliases fall through to Q4 like other 8-bit ports.
                return cycle_ >= (address_ == IdeController::kDataPort ? 2 : 5);
            case BusStatus::InstructionFetch:
            case BusStatus::MemoryRead:
            case BusStatus::MemoryWrite:
                // Native RAM and ROM use Q1. ISA memory adds no wait here.
                // tickDataConverter() handles split ISA words separately.
                return cycle_ >= 2 || !isNativeMemory(address_);
            default:
                return true;
        }
    }

    [[nodiscard]] bool dack0() const {
        return dmac_.getActiveChannel() == 0 &&
            (dma_state_ == s1 || dma_state_ == s2 || dma_state_ == s3 || dma_state_ == sWait);
    }

    // AT system control port B (61h). Only bits 0-3 are writable.
    static constexpr uint8_t kTimer2Gate = 0x01;
    static constexpr uint8_t kSpeakerEnable = 0x02;
    static constexpr uint8_t kDisableParityCheck = 0x04;
    static constexpr uint8_t kDisableChannelCheck = 0x08;
    static constexpr uint8_t kRefreshDetect = 0x10;
    static constexpr uint8_t kTimer2Output = 0x20;

    [[nodiscard]] uint8_t readSystemControlPortB() const {
        // Bits 6 and 7 stay clear while ISA channel check and RAM parity errors are inactive.
        return system_control_b_ | (refresh_toggle_ ? kRefreshDetect : 0) | (pit_.getOutput(2) ? kTimer2Output : 0);
    }

    void writeSystemControlPortB(uint8_t data) {
        const bool speakerEnableChanged = (data ^ system_control_b_) & kSpeakerEnable;
        system_control_b_ = data & (kTimer2Gate | kSpeakerEnable | kDisableParityCheck | kDisableChannelCheck);
        pit_.setGate(2, system_control_b_ & kTimer2Gate);
        updateSpeaker(speakerEnableChanged);
    }

    void updateSpeaker(bool enableChanged = false) {
        const bool output = pit_.getOutput(2);
        if (output != last_counter2_output_ || enableChanged) {
            last_counter2_output_ = output;
            if (speaker_callback_) {
                speaker_callback_(pit_.getTicks(), output, system_control_b_ & kSpeakerEnable);
            }
        }
    }

    // Primary HRQ drives secondary DREQ0 (system channel 4).
    void updateDmaCascade() {
        secondary_dmac_.setDMARequestLine(0, dmac_.getHoldRequestLine());
    }

    // In cascade mode DACK4 grants the primary controller the bus.
    bool acknowledgeDma() {
        if (!secondary_dmac_.acknowledgeHold()) {
            return false;
        }
        if (secondary_dmac_.getActiveChannel() == 0 && secondary_dmac_.isCascade() && !dmac_.acknowledgeHold()) {
            secondary_dmac_.dmaCompleted();
            return false;
        }
        return true;
    }

    void serviceDmaTransfer() {
        const uint32_t address = getDMAAddress();
        const int channel = secondary_dmac_.getActiveChannel();
        if (channel < 0) {
            return;
        }
        if (secondary_dmac_.isCascade()) {
            if (channel != 0 || dmac_.getActiveChannel() < 0 || dmac_.isCascade()) {
                return;
            }
            const bool floppy = dmac_.getActiveChannel() == 2;
            if (floppy && dmac_.isReading()) {
                fdc_.dmaDeviceWrite(readMemoryByte(address));
            } else if (floppy && dmac_.isWriting()) {
                writeMemoryByte(address, fdc_.dmaDeviceRead());
            }
            dmac_.service();
            if (floppy && dmac_.isAtTerminalCount()) {
                fdc_.dmaDeviceEOP();
            }
            return;
        }

        if (channel == 0) {
            // Firmware can program channel 4, but only cascade mode grants the primary controller.
            secondary_dmac_.service();
            return;
        }

        auto* device = word_dma_devices_[channel - 1];
        if (secondary_dmac_.isReading() && device) {
            const uint16_t low = readMemoryByte(address);
            const uint16_t word = low | (static_cast<uint16_t>(readMemoryByte(address + 1)) << 8);
            device->writeDmaWord(word);
        } else if (secondary_dmac_.isWriting()) {
            const uint16_t word = device ? device->readDmaWord() : 0xffff;
            writeMemoryByte(address, static_cast<uint8_t>(word));
            writeMemoryByte(address + 1, static_cast<uint8_t>(word >> 8));
        }

        secondary_dmac_.service();
        if (device && secondary_dmac_.isAtTerminalCount()) {
            device->dmaTerminalCount();
        }
    }

    enum DMAState
    {
        sIdle,
        sDREQ,
        sHRQ,
        sHoldWait,
        sPreAEN,
        sAEN,
        s0,
        s1,
        s2,
        s3,
        sWait,
        s4,
        sDelayedT1,
        sDelayedT2,
        sDelayedT3,
    };

    AtClock clock_;
    Memory memory_;
    DataBus data_bus_;
    std::optional<uint8_t> post_code_;
    uint32_t address_;
    uint32_t cpu_address_mask_ = 0xffffff; // Sample the A20 gate at the start of each CPU transfer.
    BusStatus bus_status_;
    int cycle_;
    ConversionPhase conversion_phase_ = ConversionPhase::Idle;
    uint32_t conversion_address_ = 0;
    unsigned conversion_lane_ = 0;
    uint16_t conversion_read_data_ = 0;
    uint16_t conversion_write_data_ = 0;
    bool conversion_write_valid_ = false;
    DMAC dmac_;
    DMAC secondary_dmac_;
    std::array<WordDmaDevice*, 3> word_dma_devices_{};
    PIC pic_;
    PIC secondary_pic_;
    RTC rtc_;
    unsigned rtc_clock_ = 0;
    unsigned serial_clock_ = 0;
    PIT pit_;
    Vga vga_;
    IdeController ide_;
    xtce::SerialController serial_;
    FDC fdc_;
    Keyboard kb_;
    uint8_t system_control_b_ = kDisableParityCheck | kDisableChannelCheck;
    unsigned pit_phase_ = 0;
    bool last_counter0_output_;
    bool last_counter1_output_;
    bool refresh_pending_ = false;
    bool servicing_refresh_ = false;
    bool refresh_toggle_ = false;
    uint8_t refresh_row_ = 0;
    bool last_irq6_{false};
    bool last_counter2_output_ = false;
    uint16_t dma_address_;
    int dma_cycles_;
    int dma_type_;
    // Offsets from port 80h in the AT's 74LS612. The CPU can read and write all 16 slots.
    static constexpr std::array<unsigned, 4> kByteChannelPages{7, 3, 1, 2}; // Channels 0-3
    static constexpr std::array<unsigned, 3> kWordChannelPages{11, 9, 10};   // Channels 5-7
    static constexpr unsigned kRefreshPage = 15;
    std::array<uint8_t, 16> dma_pages_{};
    bool nmi_masked_ = true;
    bool passive_or_halt_;
    DMAState dma_state_;
    bool lock_;
    bool previous_passive_or_halt_;
    bool last_non_dma_ready_;
    PcSpeakerCallback speaker_callback_{nullptr};
};
