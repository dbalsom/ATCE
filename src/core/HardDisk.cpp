// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "HardDisk.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <numeric>

namespace {
constexpr int64_t kFooterSize = 512;
constexpr unsigned kChecksumOffset = 64;
constexpr unsigned kChecksumSize = 4;
constexpr uint32_t kFixedDisk = 2;
constexpr uint32_t kVhdVersion = 0x00010000;

bool seek(std::FILE* const f, const int64_t offset, const int origin = SEEK_SET) {
#ifdef _WIN32
    return _fseeki64(f, offset, origin) == 0;
#else
    return fseeko(f, static_cast<off_t>(offset), origin) == 0;
#endif
}

int64_t tell(std::FILE* const f) {
#ifdef _WIN32
    return _ftelli64(f);
#else
    return ftello(f);
#endif
}

std::FILE* openFile(const std::filesystem::path& p, const bool read_only) {
#ifdef _WIN32
    return _wfopen(p.c_str(), read_only ? L"rb" : L"r+b");
#else
    return std::fopen(p.c_str(), read_only ? "rb" : "r+b");
#endif
}

uint64_t bigEndian(const uint8_t* p, unsigned count) {
    uint64_t value = 0;
    while (count--) {
        value = (value << 8) | *p++;
    }
    return value;
}
} // namespace

std::unique_ptr<VhdImage> VhdImage::open(const std::filesystem::path& path, std::string& error) {
    error.clear();
    auto disk = std::unique_ptr<VhdImage>(new VhdImage);
    std::error_code ec;
    const auto status = std::filesystem::status(path, ec);
    if (ec || !std::filesystem::is_regular_file(status)) {
        error = ec ? ec.message() : "Not a regular file.";
        return {};
    }

    using P = std::filesystem::perms;
    disk->read_only_ = (status.permissions() & (P::owner_write | P::group_write | P::others_write)) == P::none;
    disk->file_ = openFile(path, disk->read_only_);
    if (!disk->file_ && !disk->read_only_ && (errno == EACCES || errno == EPERM)) {
        disk->read_only_ = true;
        disk->file_ = openFile(path, true);
    }
    if (!disk->file_) {
        error = std::strerror(errno);
        return {};
    }

    std::setvbuf(disk->file_, nullptr, _IONBF, 0);
    if (!seek(disk->file_, 0, SEEK_END)) {
        error = "Cannot seek in VHD.";
        return {};
    }
    const auto length = tell(disk->file_);
    if (length < kFooterSize + 512 || (length - kFooterSize) % 512 != 0 ||
        !seek(disk->file_, -kFooterSize, SEEK_END)) {
        error = "Invalid fixed VHD length.";
        return {};
    }

    std::array<uint8_t, kFooterSize> footer{};
    if (std::fread(footer.data(), 1, footer.size(), disk->file_) != footer.size()) {
        error = "Cannot read VHD footer.";
        return {};
    }
    const auto features = bigEndian(&footer[8], 4);
    const auto version = bigEndian(&footer[12], 4);
    if (std::memcmp(footer.data(), "conectix", 8) != 0 || !(features & 0x02) || version != kVhdVersion) {
        error = "Invalid VHD signature, features or version.";
        return {};
    }

    const auto data_offset = bigEndian(&footer[16], 8);
    const auto disk_type = bigEndian(&footer[60], 4);
    if (disk_type != kFixedDisk || data_offset != UINT64_MAX) {
        error = "Only fixed VHD images are supported.";
        return {};
    }

    const auto checksum = bigEndian(&footer[kChecksumOffset], kChecksumSize);
    std::fill_n(&footer[kChecksumOffset], kChecksumSize, 0);
    const auto sum = std::accumulate(footer.begin(), footer.end(), uint32_t{0});
    if (checksum != ~sum) {
        error = "Invalid VHD footer checksum.";
        return {};
    }

    const auto bytes = bigEndian(&footer[48], 8);
    if (bytes != static_cast<uint64_t>(length - kFooterSize) || bytes / 512 > (1u << 28)) {
        error = "VHD capacity does not match its payload or exceeds LBA28.";
        return {};
    }
    disk->sectors_ = static_cast<uint32_t>(bytes / 512);
    disk->geometry_ = {static_cast<uint16_t>(bigEndian(&footer[56], 2)), footer[58], footer[59]};
    const auto g = disk->geometry_;
    if (!g.cylinders || !g.heads || g.heads > 16 || !g.sectors ||
        static_cast<uint64_t>(g.cylinders) * g.heads * g.sectors > disk->sectors_) {
        error = "Invalid ATA geometry in VHD footer.";
        return {};
    }
    return disk;
}

VhdImage::~VhdImage() {
    if (file_) {
        std::fclose(file_);
    }
}

DiskError VhdImage::readSector(const uint32_t lba, const std::span<uint8_t, 512> data) {
    if (lba >= sectors_) {
        return DiskError::Address;
    }
    std::clearerr(file_);
    if (!seek(file_, static_cast<int64_t>(lba) * 512) || std::fread(data.data(), 1, 512, file_) != 512) {
        return DiskError::Io;
    }
    return DiskError::None;
}

DiskError VhdImage::writeSector(const uint32_t lba, const std::span<const uint8_t, 512> data) {
    if (read_only_) {
        return DiskError::ReadOnly;
    }
    if (lba >= sectors_) {
        return DiskError::Address;
    }
    std::clearerr(file_);
    if (!seek(file_, static_cast<int64_t>(lba) * 512) || std::fwrite(data.data(), 1, 512, file_) != 512 ||
        std::fflush(file_) != 0) {
        return DiskError::Io;
    }
    return DiskError::None;
}
