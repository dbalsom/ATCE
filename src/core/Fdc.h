// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <format>
#include <utility>
#include "Log.h"
#include <unordered_map>
#include <vector>

#include "Dmac.h"
#include "FloppyConfig.h"
#include "Pic.h"

// -------------------------------- I/O ports ---------------------------------
static constexpr uint16_t PORT_DOR = 2; // Digital Output Register (write)
static constexpr uint16_t PORT_MSR = 4; // Main Status Register (read)
static constexpr uint16_t PORT_DATA = 5; // Data Register (r/w)
static constexpr uint16_t PORT_DIR = 7; // Digital Input Register (read)
static constexpr uint16_t PORT_CCR = 7; // Data rate select (write)
static constexpr uint8_t DIR_DISK_CHANGE = 0x80;
static constexpr uint8_t CCR_RATE_MASK = 0x03;

enum class DisketteRate : uint8_t { Kbps500, Kbps300, Kbps250, Reserved };

// ------------------------------ MSR bitfields -------------------------------
static constexpr uint8_t MSR_DRIVE0_BUSY = 0x01;
static constexpr uint8_t MSR_DRIVE1_BUSY = 0x02;
static constexpr uint8_t MSR_DRIVE2_BUSY = 0x04;
static constexpr uint8_t MSR_DRIVE3_BUSY = 0x08;
static constexpr uint8_t MSR_FDC_BUSY = 0x10;
static constexpr uint8_t MSR_NON_DMA = 0x20; // 1=non-DMA; we keep 0 (DMA only)
static constexpr uint8_t MSR_DIO = 0x40; // 1=to CPU (result phase)
static constexpr uint8_t MSR_RQM = 0x80; // 1=data reg ready

// ------------------------------- DOR bits -----------------------------------
static constexpr uint8_t DOR_DRIVE_SEL_MASK = 0x03; // 0..3
static constexpr uint8_t DOR_DMA_ENABLE = 0x08; // typical PC meaning
static constexpr uint8_t DOR_RESET_NOT = 0x04; // bit 4 (1=out of reset)
static constexpr uint8_t DOR_MOTOR0 = 0x10; // per-drive motor enables
static constexpr uint8_t DOR_MOTOR1 = 0x20;
static constexpr uint8_t DOR_MOTOR2 = 0x40;
static constexpr uint8_t DOR_MOTOR3 = 0x80;

// ---------------------------- Result registers ------------------------------
static constexpr uint8_t ST0_IC_SHIFT = 6; // interrupt code
static constexpr uint8_t ST0_HEAD_ADDRESS = 0x04;
static constexpr uint8_t ST0_SEEK_END = 0x20;

static constexpr uint8_t ST1_MISSING_ADDRESS_MARK = 0x01;
static constexpr uint8_t ST1_NO_DATA = 0x04;
static constexpr uint8_t ST1_NOT_WRITABLE = 0x02;
static constexpr uint8_t ST1_DATA_ERROR = 0x20;
static constexpr uint8_t ST2_BAD_CYL = 0x02;
static constexpr uint8_t ST2_WRONG_CYLINDER = 0x10;
static constexpr uint8_t ST3_TRACK0 = 0x10;
static constexpr uint8_t ST3_HEAD = 0x04;
static constexpr uint8_t ST3_READY = 0x20;
static constexpr uint8_t ST3_WRITE_PROTECTED = 0x40;

// ------------------------------ Opcodes (base) ------------------------------
static constexpr uint8_t OPC_SPECIFY = 0x03;
static constexpr uint8_t OPC_SENSE_INT = 0x08;
static constexpr uint8_t OPC_SEEK = 0x0F;
static constexpr uint8_t OPC_CALIBRATE = 0x07;
static constexpr uint8_t OPC_CHECK_STATUS = 0x04;
static constexpr uint8_t OPC_READ_DATA = 0x06;
static constexpr uint8_t OPC_WRITE_DATA = 0x05;
static constexpr uint8_t OPC_FORMAT_TRACK = 0x0D;
static constexpr uint8_t OPC_READ_ID = 0x0A;

static inline uint32_t sectorSizeFromN(const uint8_t n) { return (n > 6) ? 512u : (128u << n); }

struct DiskFormat
{
    uint8_t cylinders{};
    uint8_t heads{};
    uint8_t sectors{};
};

// Common PC image sizes
static const std::unordered_map<size_t, DiskFormat>& kFormatTable() {
    static const std::unordered_map<size_t, DiskFormat> k = {
        {163'840, {40, 1, 8}}, {184'320, {40, 1, 9}},    {327'680, {40, 2, 8}},    {368'640, {40, 2, 9}},
        {737'280, {80, 2, 9}}, {1'228'800, {80, 2, 15}}, {1'474'560, {80, 2, 18}},
    };
    return k;
}

enum class InterruptCode : uint8_t
{
    Normal = 0,
    Abnormal = 1,
    Invalid = 2,
    Polling = 3
};

enum class Command : uint8_t
{
    None,
    ReadData,
    WriteData,
    FormatTrack,
    CheckDriveStatus,
    Specify,
    Calibrate,
    SenseInt,
    Seek,
    ReadId,
};

enum class OpKind : uint8_t
{
    None,
    Reset,
    ReadDMA,
    WriteDMA,
    FormatDMA,
    Seek
};

typedef uint8_t DriveIndex;

struct FloppyImage {
    std::filesystem::path source;
    std::vector<uint8_t> bytes;
    bool dirty = false;
};

struct Drive
{
    bool error_signal = false;
    uint8_t cylinder = 0;
    uint8_t head = 0;
    uint8_t sector = 1;
    uint8_t max_cylinders = 80;
    uint8_t max_heads = 2;
    uint8_t max_sectors = 9;
    bool ready = false;
    bool motor_on = false;
    bool positioning = false;
    bool have_disk = false;
    bool disk_changed = true;
    bool write_protected = false;
    FloppyImage image;
};

class FDC
{
    static constexpr uint64_t RESET_TICKS = 22; // About 75 ms at OSC / 49152.

public:
    // ------------------------------- Lifecycle ------------------------------
    explicit FDC(FloppyDriveTypes types = kDefaultFloppyDrives) : types_(types) { resetPowerOn(); }

    [[nodiscard]] FloppyDriveType driveType(DriveIndex drv) const {
        return drv < types_.size() ? types_[drv] : FloppyDriveType::None;
    }

    void attachDMAC(DMAC* d) { dmac_ = d; }

    void attachPIC(PIC* p) { pic_ = p; }

    // Insert a disk image (raw CHS-linear).
    bool loadDisk(DriveIndex drv, std::vector<uint8_t> bytes, bool writeProtected = false,
                  std::filesystem::path source = {}) {
        const auto format = kFormatTable().find(bytes.size());
        if (format == kFormatTable().end() || !acceptsMedia(driveType(drv), format->second)) { return false; }
        auto& d = drives_[drv];
        d.image = {std::move(source), std::move(bytes)};
        if (drv == sel_) {
            abortDataOp();
        }
        d.have_disk = true;
        d.disk_changed = true;
        d.write_protected = writeProtected;
        d.max_cylinders = format->second.cylinders;
        d.max_heads = format->second.heads;
        d.max_sectors = format->second.sectors;
        d.sector = 1;
        d.ready = true;

        xtce::log::info() << std::format("FDC: Loaded disk into drive {} ({} bytes, {}C/{}H/{}S, {}-protected)\n", drv,
                                 d.image.bytes.size(), d.max_cylinders, d.max_heads, d.max_sectors,
                                 writeProtected ? "write" : "read-write");
        return true;
    }

    bool ejectDisk(DriveIndex drv) {
        if (!hasDisk(drv)) {
            return false;
        }
        if (drv == sel_) {
            abortDataOp();
        }
        auto& d = drives_[drv];
        d.image = {};
        d.have_disk = false;
        d.disk_changed = true;
        d.ready = false;
        d.write_protected = false;
        xtce::log::info() << std::format("FDC: Ejected disk from drive {}\n", drv);
        return true;
    }

    [[nodiscard]] bool hasDisk(DriveIndex drv) const {
        return drv < drives_.size() && drives_[drv].have_disk;
    }

    [[nodiscard]] const FloppyImage& diskImage(DriveIndex drv) const {
        return drives_.at(drv).image;
    }

    void markSaved(DriveIndex drv) {
        drives_.at(drv).image.dirty = false;
    }

    [[nodiscard]] bool isWriteProtected(DriveIndex drv) const {
        return hasDisk(drv) && drives_[drv].write_protected;
    }

    bool setWriteProtected(DriveIndex drv, bool writeProtected) {
        if (!hasDisk(drv)) {
            return false;
        }
        drives_[drv].write_protected = writeProtected;
        if (writeProtected && drv == sel_
            && (op_.kind == OpKind::WriteDMA || op_.kind == OpKind::FormatDMA)) {
            abortDataOp(true);
        }
        return true;
    }

    // ------------------------------- Bus glue -------------------------------
    uint8_t readIO(const uint16_t port) {
        // xtce::log::trace() << "FDC: Read from port " << std::hex << port << std::dec << "\n";
        switch (port) {
            case PORT_DIR:
                return drives_[dor_ & DOR_DRIVE_SEL_MASK].disk_changed ? DIR_DISK_CHANGE : 0;
            case PORT_DOR:
                // DOR is write-only
                return 0xFF;
            case PORT_MSR:
                {
                    auto b = readStatusRegister();
                    // xtce::log::trace() << std::format("FDC: Read MSR: {:02X}", b) << std::endl;
                    return b;
                }
            case PORT_DATA:
                {
                    auto b = readDataRegister();
                    // xtce::log::trace() << std::format("FDC: Read DATA: {:02X}", b) << std::endl;
                    return b;
                }
            default:
                break;
        }
        return 0xFF;
    }

    void writeIO(const uint16_t port, const uint8_t val) {
        // xtce::log::trace() << std::format("FDC: Write to port: {:0X} value: {:02X}", port, val) << std::endl;
        switch (port) {
            case PORT_CCR:
                data_rate_ = static_cast<DisketteRate>(val & CCR_RATE_MASK);
                return;
            case PORT_DOR:
                xtce::log::trace() << std::format("FDC: Write DOR: {:02X}", val) << std::endl;
                return writeDOR(val);
            // The 765 samples A0 only on reads. Writes to 3F4h and 3F5h both reach the data register.
            // Confirmed on hardware 12/26/2026
            case PORT_MSR:
            case PORT_DATA:
                xtce::log::trace() << std::format("FDC: Write DATA: {:02X}", val) << std::endl;
                return writeDATA(val);
            default:
                break;
        }
    }

    // ------------------------------- DMA side -------------------------------
    // For DMA channel 2 cycles:
    //  * In Read Data op (device->mem), DMAC must call this to get next byte.
    uint8_t dmaDeviceRead() {
        if (!op_.dma_mode && bytes_left_ == 0) {
            return 0xFF;
        }
        if (op_.kind != OpKind::ReadDMA) {
            return 0xFF;
        }
        const auto& d = drives_[sel_];
        const uint32_t bps = sectorSizeFromN(op_.N);
        const size_t off = chsToOffset(d, op_.C, op_.H, op_.S, bps);
        if (off == SIZE_MAX) {
            return 0xFF;
        }

        const size_t addr = off + dma_byte_index_;
        // xtce::log::trace() << "offset: " << addr;
        const uint8_t v = (addr < d.image.bytes.size()) ? d.image.bytes[addr] : 0xFF;
        advanceByte();
        return v;
    }

    //  * In Write Data op (mem->device), DMAC must call this to supply next byte.
    void dmaDeviceWrite(uint8_t v) {
        if (op_.kind != OpKind::WriteDMA || bytes_left_ == 0) {
            return;
        }
        auto& d = drives_[sel_];
        uint32_t bps = sectorSizeFromN(op_.N);
        size_t off = chsToOffset(d, op_.C, op_.H, op_.S, bps);
        if (off != SIZE_MAX) {
            size_t addr = off + dma_byte_index_;
            if (addr < d.image.bytes.size()) {
                d.image.bytes[addr] = v;
                d.image.dirty = true;
            }
        }
        advanceByte();
    }

    //  * Signal End Of Process (Terminal Count) for channel 2.
    void dmaDeviceEOP() {
        // The host may program DMA for fewer sectors than remain on this track.
        if (op_.kind == OpKind::ReadDMA || op_.kind == OpKind::WriteDMA || op_.kind == OpKind::FormatDMA) {
            finalizeDataOp(true);
        }
    }

    // Has the controller asserted DRQ for DMA ch2?
    [[nodiscard]] bool isDrqAsserted() const { return drq_; }

    // ------------------------------ Interrupts ------------------------------
    [[nodiscard]] bool pollIrq() const { return irq_pending_; }

    void ackIrq() { setIRQ(false); }

    // ------------------------------- Ticking --------------------------------
    void tick() {

        if (op_.kind != OpKind::None) {
            // Tick ongoing operation.
            op_.ticks++;
        }

        // We can simulate certain operations taking time here. For now, we complete immediately.
        switch (op_.kind) {
            case OpKind::Reset:
                if (op_.ticks >= RESET_TICKS) {
                    completeReset();
                }
                break;
            case OpKind::Seek:
                completeSeek();
            default:
                break;
        }
    }

    // ------------------------------ Public reset ----------------------------
    void resetPowerOn() { resetInternal(true); }

    void reset() { resetInternal(false); }

private:
    struct Op
    {
        OpKind kind = OpKind::None;
        bool dma_mode = true;
        uint64_t ticks = 0;
        uint8_t C = 0, H = 0, S = 1, N = 2, EOT = 0;
    };

    // The controller still reports all four unit IDs after reset.
    FloppyDriveTypes types_;
    std::array<Drive, 4> drives_{};
    DMAC* dmac_{};
    PIC* pic_{};

    // Controller regs/state
    uint8_t dor_ = 0;
    DisketteRate data_rate_ = DisketteRate::Kbps500;
    bool busy_ = false;
    bool mrq_ = false;
    bool dio_result_ = false; // result phase
    uint8_t sel_ = 0; // selected drive

    // Command parsing
    Command cur_cmd_ = Command::None;
    uint32_t expected_bytes_{0};
    std::deque<uint8_t> cmd_in_{};

    // Result FIFO (read via DATA)
    std::deque<uint8_t> fifo_out_{};

    // Ongoing op
    Op op_{};
    size_t bytes_left_{0};
    size_t bytes_transferred_{0};
    size_t dma_byte_index_{0};
    uint32_t dma_start_address_{0};
    uint16_t dma_word_count_{0};
    bool drq_{false};

    // Sense / IRQ
    uint8_t st0_{0};
    uint8_t st1_{0};
    uint8_t st2_{0};
    std::deque<std::array<uint8_t, 2>> seek_results_;
    size_t next_reset_drive_ = 0;
    bool irq_pending_{false};
    bool resetting_{false};

    // ------------------------------ Utilities -------------------------------
    void resetInternal(bool powerOn) {
        dor_ = 0;
        busy_ = false;
        mrq_ = false;
        dio_result_ = false;
        sel_ = 0;
        cur_cmd_ = Command::None;
        expected_bytes_ = 0;
        cmd_in_.clear();
        fifo_out_.clear();
        op_ = Op{};
        bytes_left_ = 0;
        bytes_transferred_ = 0;
        dma_byte_index_ = 0;
        drq_ = false;
        irq_pending_ = false;
        if (pic_) {
            pic_->setIRQLine(6, false);
        }
        st0_ = st1_ = st2_ = 0;
        seek_results_.clear();
        next_reset_drive_ = 0;

        if (powerOn) {
            for (auto& d : drives_) {
                d = Drive{};
            }
        }
    }

    static bool acceptsMedia(FloppyDriveType type, DiskFormat media) {
        switch (type) {
            case FloppyDriveType::K360: return media.cylinders == 40;
            case FloppyDriveType::M1200: return media.cylinders == 40 || media.sectors == 15;
            case FloppyDriveType::K720: return media.cylinders == 80 && media.sectors == 9;
            case FloppyDriveType::M1440: return media.cylinders == 80 && (media.sectors == 9 || media.sectors == 18);
            default: return false;
        }
    }

    static size_t chsToOffset(const Drive& d, const uint8_t C, const uint8_t H, const uint8_t S, const uint32_t bps) {
        if (C >= d.max_cylinders || H >= d.max_heads || S < 1 || S > d.max_sectors) {
            return SIZE_MAX;
        }
        const size_t track = static_cast<size_t>(C) * d.max_heads + H;
        const size_t lba = track * d.max_sectors + (S - 1);
        const size_t off = lba * static_cast<size_t>(bps);

        if (off + bps > d.image.bytes.size()) {
            return SIZE_MAX;
        }
        return off;
    }

    // --------------------------- Port implementations -----------------------
    [[nodiscard]] uint8_t readStatusRegister() const {
        uint8_t msr = 0;

        if (busy_ || op_.kind != OpKind::None) {
            msr |= MSR_FDC_BUSY; // no per-drive busy map
        }
        // NON-DMA=0 because we only support DMA
        if (mrq_) {
            msr |= MSR_RQM;
        }
        if (dio_result_) {
            msr |= MSR_DIO;
        }
        return msr;
    }

    uint8_t readDataRegister() {
        if (!mrq_ || !dio_result_ || fifo_out_.empty()) {
            return 0xFF;
        }
        const uint8_t v = fifo_out_.front();
        if (irq_pending_) {
            setIRQ(false);
        }
        fifo_out_.pop_front();
        if (fifo_out_.empty()) {
            // mrq_ = false;
            dio_result_ = false;
            busy_ = false;
            cur_cmd_ = Command::None;
        }
        xtce::log::trace() << std::format("FDC: Data register read -> {:02X}, {} bytes left", v, fifo_out_.size()) << std::endl;
        return v;
    }

    void writeDOR(uint8_t v) {
        dor_ = v;
        if ((v & DOR_RESET_NOT) == 0) {
            // Reset when bit 2 is 0
            xtce::log::debug() << "FDC: Reset triggered via DOR. Beginning reset operation." << std::endl;

            op_ = Op{OpKind::Reset, 0};
            resetting_ = true;

            setIRQ(false);

            // Ignore all other bits
            return;
        }

        // DOR selects the change line. An in-flight seek or DMA belongs to
        // the unit in the command, even if the guest changes the DOR.
        // Motor bits -> ready flag
        for (int i = 0; i < 4; ++i) {
            const bool on = (v & (DOR_MOTOR0 << i)) != 0;
            drives_[i].motor_on = on;
            if (on && drives_[i].have_disk) {
                drives_[i].ready = true;
            }
        }
    }

    void writeDATA(const uint8_t v) {
        // Command vs parameter bytes
        cmd_in_.push_back(v);
        if (cmd_in_.size() == 1) {
            decodeOpcode(v);
        }
        if (expected_bytes_ && cmd_in_.size() == expected_bytes_) {
            dispatchCommand();
        }
    }

    void decodeOpcode(const uint8_t op) {
        switch (op & 0x1F) {
            case OPC_SPECIFY:
                xtce::log::debug() << "FDC: Command SPECIFY\n";
                cur_cmd_ = Command::Specify;
                expected_bytes_ = 3;
                break;
            case OPC_SENSE_INT:
                xtce::log::debug() << "FDC: Command SENSE INTERRUPT\n";
                cur_cmd_ = Command::SenseInt;
                expected_bytes_ = 1;
                break;
            case OPC_CHECK_STATUS:
                xtce::log::debug() << "FDC: Command CHECK DRIVE STATUS\n";
                cur_cmd_ = Command::CheckDriveStatus;
                expected_bytes_ = 2;
                break;
            case OPC_CALIBRATE:
                xtce::log::debug() << "FDC: Command CALIBRATE\n";
                cur_cmd_ = Command::Calibrate;
                expected_bytes_ = 2;
                break;
            case OPC_SEEK:
                xtce::log::debug() << "FDC: Command SEEK\n";
                cur_cmd_ = Command::Seek;
                expected_bytes_ = 3;
                break;
            case OPC_READ_DATA:
                xtce::log::debug() << "FDC: Command READ DATA\n";
                cur_cmd_ = Command::ReadData;
                expected_bytes_ = 9;
                break;
            case OPC_WRITE_DATA:
                xtce::log::debug() << "FDC: Command WRITE DATA\n";
                cur_cmd_ = Command::WriteData;
                expected_bytes_ = 9;
                break;
            case OPC_FORMAT_TRACK:
                cur_cmd_ = Command::FormatTrack;
                expected_bytes_ = 6;
                break;
            case OPC_READ_ID:
                xtce::log::debug() << "FDC: Command READ ID\n";
                cur_cmd_ = Command::ReadId;
                expected_bytes_ = 2;
                break;
            default:
                cur_cmd_ = Command::None;
                expected_bytes_ = 1;
                break;
        }
    }

    void finishPositioning(uint8_t drv, uint8_t cylinder, uint8_t head) {
        auto& drive = drives_[drv];
        if (driveType(drv) == FloppyDriveType::None) {
            constexpr uint8_t abnormalSeek = 0x40 | ST0_SEEK_END | 0x10;
            seek_results_.push_back({uint8_t(abnormalSeek | drv), drive.cylinder});
            setIRQ(true);
            return;
        }
        if (drive.have_disk && drive.cylinder != cylinder) {
            drive.disk_changed = false;
        }
        drive.cylinder = cylinder;
        const auto status = static_cast<uint8_t>(ST0_SEEK_END | (head ? ST0_HEAD_ADDRESS : 0) | drv);
        seek_results_.push_back({status, cylinder});
        setIRQ(true);
    }

    void pushResult(const std::vector<uint8_t>& v) {
        for (auto b : v) {
            fifo_out_.push_back(b);
        }
        dio_result_ = true;
        mrq_ = true;
        busy_ = true;
    }

    void dispatchCommand() {
        busy_ = true;
        mrq_ = false;
        dio_result_ = false;
        // I'm not sure if this is proper logic, but if there was an unacknowledged IRQ, not much we can do about it
        // now.
        setIRQ(false);
        if (cur_cmd_ != Command::SenseInt) {
            next_reset_drive_ = drives_.size();
        }
        switch (cur_cmd_) {
            case Command::Specify:
                handleSpecify();
                break;
            case Command::SenseInt:
                handleSenseInt();
                break;
            case Command::CheckDriveStatus:
                handleCheckDriveStatus();
                break;
            case Command::Calibrate:
                handleCalibrate();
                break;
            case Command::Seek:
                handleSeek();
                break;
            case Command::ReadData:
                handleReadData();
                break;
            case Command::WriteData:
                handleWriteData();
                break;
            case Command::FormatTrack:
                handleFormatTrack();
                break;
            case Command::ReadId:
                handleReadId();
                break;
            default:
                pushResult({static_cast<uint8_t>(InterruptCode::Invalid) << ST0_IC_SHIFT});
                break;
        }
        cmd_in_.clear();
        expected_bytes_ = 0;
    }

    // ------------------------------ Handlers --------------------------------
    void handleSpecify() {
        busy_ = false;
        mrq_ = true;
    }

    void setIRQ(const bool state) {
        irq_pending_ = state;
        if (pic_) {
            pic_->setIRQLine(6, state);
        }
    }

    void handleSenseInt() {
        if (!seek_results_.empty()) {
            const auto [status, cylinder] = seek_results_.front();
            seek_results_.pop_front();
            pushResult({status, cylinder});
        }
        else if (next_reset_drive_ < drives_.size()) {
            const auto drive = static_cast<uint8_t>(next_reset_drive_++);
            const auto status = static_cast<uint8_t>((static_cast<uint8_t>(InterruptCode::Polling) << ST0_IC_SHIFT) | drive);
            pushResult({status, drives_[drive].cylinder});
        }
        else {
            pushResult({static_cast<uint8_t>(InterruptCode::Invalid) << ST0_IC_SHIFT});
        }
    }

    void handleCheckDriveStatus() {
        const uint8_t dh = cmd_in_[1];
        const uint8_t drv = (dh & 3);
        sel_ = drv;
        uint8_t st3 = (drv & 3) | ((dh & 4) ? ST3_HEAD : 0);
        if (driveType(drv) != FloppyDriveType::None && drives_[drv].cylinder == 0) {
            st3 |= ST3_TRACK0;
        }
        if (drives_[drv].ready) {
            st3 |= ST3_READY;
        }
        if (drives_[drv].write_protected) {
            st3 |= ST3_WRITE_PROTECTED;
        }
        pushResult({st3});
    }

    void handleCalibrate() {
        const uint8_t drv = (cmd_in_[1] & 3);
        sel_ = drv;
        finishPositioning(drv, 0, 0);
        xtce::log::debug() << "FDC: Calibrate drive " << static_cast<int>(drv) << " to cylinder 0, raising IRQ\n";
        busy_ = false;
        mrq_ = true;
    }

    void handleSeek() {
        const uint8_t dh = cmd_in_[1];
        const uint8_t C = cmd_in_[2];
        const uint8_t drv = (dh & 3);
        const uint8_t H = (dh >> 2) & 1;
        sel_ = drv;
        drives_[drv].head = H;
        op_ = {OpKind::Seek, true, 0, C, H, 1, 2, 0};
        busy_ = true;
    }

    void completeSeek() {
        auto& d = drives_[sel_];
        finishPositioning(sel_, op_.C, op_.H);
        xtce::log::debug() << "FDC: Seek complete on drive " << static_cast<int>(sel_) << " to cylinder "
                  << static_cast<int>(d.cylinder) << ", raising IRQ\n";
        op_ = Op{};
        busy_ = false;
        mrq_ = true;
    }

    void completeReset() {
        const auto output = dor_;
        reset();
        dor_ = output;
        sel_ = output & DOR_DRIVE_SEL_MASK;
        xtce::log::debug() << "FDC: Reset complete. Raising IRQ" << std::endl;
        setIRQ(true);
        op_ = Op{};
        busy_ = false;
        mrq_ = true;
    }

    void handleReadData() {
        const uint8_t DH = cmd_in_[1];
        const uint8_t C = cmd_in_[2];
        const uint8_t H = cmd_in_[3];
        const uint8_t S = cmd_in_[4];
        const uint8_t N = cmd_in_[5];
        const uint8_t EOT = cmd_in_[6];
        const uint8_t drv = DH & 3;
        const uint8_t headReq = (DH >> 2) & 1;

        xtce::log::debug() << std::format("FDC: Read Data cmd for drive {}, C={}, H={}, S={}, N={}, EOT={}\n",
                                 static_cast<int>(drv), static_cast<int>(C), static_cast<int>(H), static_cast<int>(S),
                                 static_cast<int>(N), static_cast<int>(EOT));

        sel_ = drv;
        const auto& d = drives_[drv];
        if (!d.have_disk || !d.ready || !d.motor_on) {
            endError(C, H, S, N, false);
            return;
        }
        if (!findDataTrack(d, headReq, C, H, S, N)) {
            return;
        }
        const uint32_t bps = sectorSizeFromN(N);
        if (chsToOffset(d, C, H, S, bps) == SIZE_MAX) {
            endError(C, H, S, N, false);
            return;
        }
        startDma(OpKind::ReadDMA, C, H, S, N, EOT, bps);
    }

    void handleWriteData() {
        const uint8_t DH = cmd_in_[1];
        const uint8_t C = cmd_in_[2];
        const uint8_t H = cmd_in_[3];
        const uint8_t S = cmd_in_[4];
        const uint8_t N = cmd_in_[5];
        const uint8_t EOT = cmd_in_[6];
        const uint8_t drv = DH & 3;
        const uint8_t headReq = (DH >> 2) & 1;
        sel_ = drv;

        xtce::log::debug() << std::format("FDC: Write Data cmd for drive {}, C={}, H={}, S={}, N={}, EOT={}\n",
                                 static_cast<int>(drv), static_cast<int>(C), static_cast<int>(H), static_cast<int>(S),
                                 static_cast<int>(N), static_cast<int>(EOT));

        const auto& d = drives_[drv];
        if (!d.have_disk || !d.ready || !d.motor_on) {
            endError(C, H, S, N, true);
            return;
        }
        if (d.write_protected) {
            xtce::log::warn() << "FDC: Write Data error: disk is write-protected\n";
            endError(C, H, S, N, true, true);
            return;
        }
        if (!findDataTrack(d, headReq, C, H, S, N)) {
            return;
        }
        const uint32_t bps = sectorSizeFromN(N);
        if (chsToOffset(d, C, H, S, bps) == SIZE_MAX) {
            endError(C, H, S, N, true);
            return;
        }
        startDma(OpKind::WriteDMA, C, H, S, N, EOT, bps);
    }

    void handleFormatTrack() {
        const uint8_t DH = cmd_in_[1];
        const uint8_t N = cmd_in_[2];
        const uint8_t SC = cmd_in_[3];
        (void)SC;
        const uint8_t drv = (DH & 3);
        const uint8_t H = (DH >> 2) & 1;
        sel_ = drv;
        const auto& d = drives_[drv];
        if (!d.have_disk || !d.ready || !d.motor_on || d.write_protected) {
            endError(d.cylinder, H, 1, N, true);
            return;
        }
        if (!canReadAddressMark(d, H)) {
            missingAddressMark(d.cylinder, H, 1, N);
            return;
        }
        // treat format as DMA write of one track worth of data
        const uint32_t bps = sectorSizeFromN(N);
        startDma(OpKind::FormatDMA, mediaCylinder(d), H, 1, N, d.max_sectors, bps);
    }

    // Only the 1.2 MB drive double-steps and spins 40-track media at 360 RPM.
    bool doubleStep(const Drive& drive) const {
        return driveType(sel_) == FloppyDriveType::M1200 && drive.max_cylinders == 40;
    }

    uint8_t mediaCylinder(const Drive& drive) const {
        return doubleStep(drive) ? drive.cylinder / 2 : drive.cylinder;
    }

    bool canReadAddressMark(const Drive& drive, uint8_t head) const {
        if (head >= drive.max_heads || mediaCylinder(drive) >= drive.max_cylinders) {
            return false;
        }
        if (doubleStep(drive)) {
            return data_rate_ == DisketteRate::Kbps300 && (drive.cylinder % 2) == 0;
        }
        const auto rate = drive.max_sectors <= 9 ? DisketteRate::Kbps250 : DisketteRate::Kbps500;
        return data_rate_ == rate;
    }

    void missingAddressMark(uint8_t cylinder, uint8_t head, uint8_t sector, uint8_t size) {
        const auto status = static_cast<uint8_t>((static_cast<uint8_t>(InterruptCode::Abnormal) << ST0_IC_SHIFT) |
                                                 (head ? ST0_HEAD_ADDRESS : 0) | sel_);
        pushResult({status, ST1_MISSING_ADDRESS_MARK, 0, cylinder, head, sector, size});
        setIRQ(true);
    }

    bool findDataTrack(const Drive& drive, uint8_t selectedHead, uint8_t cylinder,
                         uint8_t head, uint8_t sector, uint8_t size) {
        if (!canReadAddressMark(drive, selectedHead)) {
            missingAddressMark(cylinder, selectedHead, sector, size);
            return false;
        }
        const uint8_t track = mediaCylinder(drive);
        if (cylinder == track && head == selectedHead) {
            return true;
        }
        const auto status = static_cast<uint8_t>((static_cast<uint8_t>(InterruptCode::Abnormal) << ST0_IC_SHIFT) |
                                                 (selectedHead ? ST0_HEAD_ADDRESS : 0) | sel_);
        const uint8_t cylinderError = cylinder == track ? 0 : ST2_WRONG_CYLINDER;
        pushResult({status, ST1_NO_DATA, cylinderError, track, selectedHead, sector, size});
        setIRQ(true);
        return false;
    }

    void handleReadId() {
        const uint8_t DH = cmd_in_[1];
        const uint8_t drv = (DH & 3);
        uint8_t H = (DH >> 2) & 1;
        sel_ = drv;
        const auto& d = drives_[drv];
        if (!d.have_disk || !d.ready || !d.motor_on || !canReadAddressMark(d, H)) {
            missingAddressMark(0, H, 1, 2);
            return;
        }
        uint8_t C = mediaCylinder(d);
        uint8_t S = d.sector;
        uint8_t N = 2;
        st0_ = (static_cast<uint8_t>(InterruptCode::Normal) << ST0_IC_SHIFT) | (drv & 3) |
            ((H & 1) ? ST0_HEAD_ADDRESS : 0);
        pushResult({st0_, 0, 0, C, H, S, N});
        setIRQ(true);
    }

    void endError(uint8_t C, uint8_t H, uint8_t S, uint8_t N, const bool write, const bool write_protect = false) {
        st0_ = (static_cast<uint8_t>(InterruptCode::Abnormal) << ST0_IC_SHIFT) | (sel_ & 3) |
            ((H & 1) ? ST0_HEAD_ADDRESS : 0);

        if (write_protect) {
            st1_ = ST1_NOT_WRITABLE | ST1_NO_DATA;
        }
        else {
            st1_ = write ? ST1_DATA_ERROR : ST1_NO_DATA;
        }
        st2_ = write ? 0 : ST2_BAD_CYL;
        pushResult({st0_, st1_, st2_, C, H, S, N});

        setIRQ(true);
        mrq_ = true;
    }

    // ------------------------------ DMA helpers ------------------------------
    void abortDataOp(bool write_protect = false) {
        if (op_.kind != OpKind::ReadDMA && op_.kind != OpKind::WriteDMA && op_.kind != OpKind::FormatDMA) {
            return;
        }
        const auto interrupted = op_;
        setDrq(false);
        op_ = Op{};
        bytes_left_ = 0;
        endError(interrupted.C, interrupted.H, interrupted.S, interrupted.N,
                 interrupted.kind != OpKind::ReadDMA, write_protect);
    }

    void startDma(const OpKind kind, const uint8_t C, const uint8_t H, const uint8_t S, const uint8_t N,
                  const uint8_t EOT, const uint32_t bps) {
        op_ = {kind, true, 0, C, H, S, N, EOT};
        dma_byte_index_ = 0;

        dma_start_address_ = dmac_->getAddress(2);
        dma_word_count_ = dmac_->getWordCount(2) + 1; // +1 because count is words-1

        xtce::log::debug() << std::format("FDC: Starting DMA operation: address {:08X}, word count: {}\n", dma_start_address_,
                                 dma_word_count_);

        bytes_left_ = static_cast<size_t>(bps) * static_cast<size_t>((EOT >= S) ? (EOT - S + 1) : 1);
        bytes_transferred_ = 0;
        busy_ = true;
        setDrq(true);
    }

    void advanceByte() {
        ++dma_byte_index_;
        if (bytes_left_ > 0) {
            --bytes_left_;
            ++bytes_transferred_;
        }

        if (bytes_left_ == 0) {
            // In DMA mode, only TC signals completion, we ignore EOT
            // finalizeDataOp();
        }
        else {
            setDrq(true);
        }
    }

    void finalizeDataOp(bool eop) {
        setDrq(false);
        auto& d = drives_[sel_];
        // Advance CHS to next sector
        const uint8_t C = op_.C;
        const uint8_t H = op_.H;
        uint8_t S = op_.S;
        const uint8_t N = op_.N;
        const uint8_t lastR = (op_.EOT >= S) ? op_.EOT : S;

        // Advance one sector; if over EOT, we already finished
        if (S < lastR) {
            ++S;
        }
        else {
            // keep R as last sector
        }
        // Queue result bytes: ST0,ST1,ST2,C,H,LastR,N (success)
        st0_ = (static_cast<uint8_t>(InterruptCode::Normal) << ST0_IC_SHIFT) | (sel_ & 3) |
            ((H & 1) ? ST0_HEAD_ADDRESS : 0);
        st1_ = 0;
        st2_ = 0;
        fifo_out_.push_back(st0_);
        fifo_out_.push_back(st1_);
        fifo_out_.push_back(st2_);
        fifo_out_.push_back(C);
        fifo_out_.push_back(H);
        fifo_out_.push_back(lastR);
        fifo_out_.push_back(N);
        dio_result_ = true;
        mrq_ = true;
        busy_ = true;
        op_ = Op{};
        d.sector = std::min<uint8_t>(lastR, d.max_sectors);
        // Signal completion via IRQ6
        xtce::log::debug() << std::format("FDC: DMA operation complete. EOP: {} Transferred {} bytes. Raising IRQ\n", eop,
                                 bytes_transferred_);

        if (irq_pending_) {
            xtce::log::error() << "FDC: ERROR: IRQ already pending when raising IRQ\n";
        }
        setIRQ(true);
    }

    void setDrq(const bool state) {
        drq_ = state;
        if (dmac_) {
            // xtce::log::trace() << "FDC: Setting DREQ2 to " << (state ? "ON" : "OFF") << std::endl;
            dmac_->setDMARequestLine(2, state); /* DREQ2 */
        }
    }
};
