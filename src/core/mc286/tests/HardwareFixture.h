// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once
#include "TestHost.h"
#include <istream>
#include <stdexcept>
#include <string>

// Load a 102-byte LOADALL state image and addressed RAM blocks from an input stream.
inline marty::mc286::State loadHardwareFixture(std::istream& input, const std::string& image, TestHost& host) {
    using namespace marty::mc286;

    if (image.size()!=204) { throw std::runtime_error("invalid LOADALL length"); }

    auto byte=[&](unsigned offset) { return unsigned(std::stoul(image.substr(2*offset,2),nullptr,16)); };
    auto word=[&](unsigned offset) { return uint16_t(byte(offset) | byte(offset+1)<<8); };
    auto cache=[&](unsigned bank) {
        const unsigned offset=54+6*bank;
        return SegmentCache{word(offset) | byte(offset+2)<<16, word(offset+4), uint8_t(byte(offset+3))};
    };

    auto s=GeneratedCpu::resetState();

    for (unsigned r=0; r<8; ++r) { s.regs[r]=word(2*(26-r)); }

    for (unsigned r=0; r<4; ++r) { s.regs[8+r]=word(2*(18-r)); s.segmentCaches[r]=cache(r); }

    s.regs[12]=word(28); s.regs[13]=word(26); s.regs[14]=word(24); s.regs[15]=word(22); s.regs[23]=word(6);
    s.globalTable=cache(4); s.localTable=cache(5); s.interruptTable=cache(6); s.taskState=cache(7);
    s.privilegeLevel=uint8_t((*s.segmentCaches[2].access >> 5) & 3);
    unsigned regions;

    if (!(input>>regions)) { throw std::runtime_error("missing RAM block count"); }

    for (unsigned i=0; i<regions; ++i) {
        unsigned address;
        std::string data;

        if (!(input>>address>>data) || data.size()%2 || address+data.size()/2>host.memory.size()) {
            throw std::runtime_error("invalid RAM block");
        }

        for (size_t p=0; p<data.size(); p+=2) { host.memory[address+p/2]=uint8_t(std::stoul(data.substr(p,2),nullptr,16)); }
    }

    return s;
}
