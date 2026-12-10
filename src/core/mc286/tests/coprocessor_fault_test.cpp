// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
// PTGEN availability checks issue from instruction bytes on the clocked host bus.
#include "HardwareFixture.h"
#include <iostream>
#include <tuple>

using namespace marty::mc286;

struct StatusHost : TestHost {
    uint16_t read(uint32_t address, unsigned bytes, bool fetch, bool io, uint64_t tick) {
        const auto value = TestHost::read(address, bytes, fetch, io, tick);

        if (!io || address != 0xF8) { return value; }

        accesses.back().value = 0x537F;
        return 0x537F;
    }
};

static uint16_t word(const TestHost& host, unsigned address) {
    return uint16_t(host.memory[address] | (unsigned(host.memory[address + 1]) << 8));
}

static unsigned testStatusPrivilege() {
    unsigned count = 0;

    for (unsigned cpl = 0; cpl < 4; ++cpl) {
        auto s = GeneratedCpu::resetState();
        s.regs[23] = 0xFFF3; s.regs[13] = 0x100; s.regs[4] = 0x8000;
        s.privilegeLevel = uint8_t(cpl);
        s.regs[9] = uint16_t(8 | cpl); s.regs[10] = uint16_t(16 | cpl); s.regs[11] = uint16_t(24 | cpl);

        s.segmentCaches[1] = {0x10000, 0xFFFF, uint8_t(0x9B | cpl << 5)};
        s.segmentCaches[2] = {0x20000, 0xFFFF, uint8_t(0x93 | cpl << 5)};
        s.segmentCaches[3] = {0x30000, 0xFFFF, uint8_t(0x93 | cpl << 5)};

        for (unsigned iopl = 0; iopl < 4; ++iopl) {
            s.regs[14] = uint16_t(2 | iopl << 12);

            for (unsigned op : {0xDFu, 0xD9u, 0xDDu}) {
                StatusHost host;

                GeneratedCpu cpu;
                const bool accumulator = op == 0xDF;
                host.load(0x10100, {uint8_t(op), uint8_t(accumulator ? 0xE0 : 0x3E), 0, 0x20, 0x90});
                host.load(0x32000, {0xBA, 0xDC});

                cpu.reset(s);
                cpu.setBreakpoint(uint16_t(8 | cpl), accumulator ? 0x102 : 0x104);

                assert(cpu.runFor(host, 500) == GeneratedCpu::RunResult::BreakpointHit);

                if (accumulator) { assert(cpu.state().regs[0] == 0x537F); }
                else { assert(word(host, 0x32000) == 0x537F); }

                unsigned requests = 0;

                for (const auto& transfer : host.accesses) {
                    if (transfer.io) {
                        assert(transfer.address == 0xF8 && transfer.bytes == 2 && transfer.write == (requests == 0));

                        ++requests;
                    }
                }

                assert(requests == 2); ++count;
            }
        }
    }

    return count;
}

static unsigned testRegisterCommands() {
    const std::vector<uint16_t> packets = {0xE3DB, 0xE2DB, 0xE4DB, 0xD0D9, 0xE8D9,
        0xC9D9, 0xC1D8, 0xC2DD, 0xD9DD, 0xD9DE, 0xE0DF};
    unsigned count = 0;

    for (unsigned cpl : {0u, 3u}) {
        for (bool prefix : {false, true}) {
            for (const auto packet : packets) {
                StatusHost host;

                GeneratedCpu cpu;
                auto s = GeneratedCpu::resetState();
                s.regs[23] = 0xFFF3; s.regs[13] = 0x123; s.regs[9] = uint16_t(8 | cpl);
                s.privilegeLevel = uint8_t(cpl);

                s.segmentCaches[1] = {0x10000, 0xFFFF, uint8_t(0x9B | cpl << 5)};
                host.memory[0x10123] = 0x3E;
                host.load(0x10123 + prefix, {uint8_t(packet), uint8_t(packet >> 8), 0x90});
                host.waits = 2;

                cpu.reset(s); cpu.setBreakpoint(uint16_t(8 | cpl), uint16_t(0x125 + prefix));

                assert(cpu.runFor(host, 500) == GeneratedCpu::RunResult::BreakpointHit);

                std::vector<std::pair<uint32_t, uint16_t>> writes;
                unsigned replies = 0;

                for (const auto& a : host.accesses) {
                    if (!a.io) { continue; }

                    assert(a.bytes == 2);

                    if (a.write) { writes.emplace_back(a.address, a.value); }
                    else { assert(a.address == 0xF8 && a.value == 0x537F); ++replies; }
                }

                std::vector<std::pair<uint32_t, uint16_t>> expected = {{0xF8, packet}};

                if (uint8_t(packet) != 0xDB && packet != 0xE0DF) {
                    expected.emplace_back(0xFC, 0x123);
                    expected.emplace_back(0xFC, uint16_t(8 | cpl));
                }

                assert(writes == expected && replies == unsigned(packet == 0xE0DF));

                ++count;
            }
        }
    }

    return count;
}

// Start at the captured instruction boundary. The host owns the 287 reply and
// ERROR input. The 286 must check availability, enter the selected ROM fault
// path and publish a port reply only to a permitted destination.
static void testFaultOrdering(bool pe, uint16_t msw, bool error, uint8_t ar, uint16_t limit,
                              uint16_t offset, std::initializer_list<uint8_t> opcode,
                              uint16_t packet, unsigned vector, bool statusMemory, bool generalMemory = false) {
    StatusHost host;

    GeneratedCpu cpu;
    auto s = GeneratedCpu::resetState();
    const uint16_t cs = pe ? 8 : 0x1000;
    s.regs[0] = 0x579B; s.regs[4] = 0x8000; s.regs[8] = pe ? 32 : 0x4000;
    s.regs[9] = cs; s.regs[10] = pe ? 16 : 0x2000; s.regs[13] = 0x124;
    s.regs[14] = 2; s.regs[23] = msw;

    s.segmentCaches[0] = {0x40000, limit, ar};
    s.segmentCaches[1] = {0x10000, 0xFFFF, 0x9B}; s.segmentCaches[2] = {0x20000, 0xFFFF, 0x93};
    s.globalTable = {0x60000, 0x27, 0}; s.interruptTable = {pe ? 0x70000u : 0u, 0x7FF, 0};
    host.load(0x60008, {0xFF, 0xFF, 0, 0, 1, 0x9B, 0, 0});

    for (unsigned v : {7u, 13u, 16u}) {
        const uint8_t low = uint8_t(4*v);
        host.load(4*v, {low, 2, 0, 0x10});
        host.load(0x70000 + 8*v, {low, 2, 8, 0, 0, 0x86, 0, 0});
        host.memory[0x10200+low] = 0xF4;
    }

    unsigned end = 0x10124;
    host.memory[end++] = 0x26;

    for (uint8_t b : opcode) { host.memory[end++] = b; }

    if (statusMemory || generalMemory) {
        host.memory[end++] = uint8_t(offset); host.memory[end++] = uint8_t(offset >> 8);
    }

    host.memory[end] = 0xF4;
    const unsigned address = 0x40000+offset;
    host.load(address-1, {0x31, 0xBA, 0xDC, 0x20});
    host.waits = offset & 1 ? 2 : 0;

    cpu.reset(s); cpu.setCoprocessorInputs(false, error);

    if (generalMemory) {
        bool cachedLimit = false, common = false;

        for (unsigned t = 0; t < 1200 && !cpu.halted() && cpu.microaddress() != 0x297; ++t) {
            cachedLimit |= cpu.microaddress() == 0x289;
            common |= cpu.microaddress() == 0x28A;

            try { cpu.clockFast(host); }
            catch (const Unsupported& e) {
                std::cerr << std::hex << "memory ESC " << packet << " MSW " << msw << " AR "
                          << unsigned(ar) << " limit " << limit << " vec " << vector
                          << " u" << cpu.microaddress() << " " << e.what() << '\n';
                throw;
            }
        }

        assert(common == (vector != 7) && cachedLimit == (vector != 7 && (ar & 0x1C) != 0x14));

        if (!vector) {
            assert(cpu.microaddress() == 0x297 && cpu.state().addressOffset == 0xF8);
            assert(cpu.state().coprocessorUpperLimit == ((ar & 0x1C) == 0x14 ? 0xFFFF : limit));
            assert(cpu.state().coprocessorOperandRead == (packet == 0x06D9 || packet == 0x26D9));
            assert(std::none_of(host.accesses.begin(), host.accesses.end(), [](const auto& a) { return a.io; }));
            assert(cpu.runFor(host, 1200) == GeneratedCpu::RunResult::Halt);
        }

        assert(cpu.halted());
    } else {
        assert(cpu.runFor(host, 1200) == GeneratedCpu::RunResult::Halt);
    }

    assert(cpu.instructionPointer() == (vector ? 0x201+4*vector : end+1-0x10000));

    const bool gp = pe && vector == 13;

    assert(cpu.state().regs[4] == (vector ? (gp ? 0x7FF8 : 0x7FFA) : 0x8000));

    if (vector) {
        assert(word(host, 0x27FFA) == 0x124 && word(host, 0x27FFC) == cs && word(host, 0x27FFE) == 2);

        if (gp) { assert(word(host, 0x27FF8) == (packet == 0x36D9 || packet == 0x36DD)); }
    }

    using PhysicalTransfer = std::tuple<unsigned, unsigned, bool, unsigned>;
    std::vector<PhysicalTransfer> expected, actual;
    const bool status = statusMemory || packet == 0xE0DF;

    if (status || (!vector && packet)) { expected.emplace_back(0xF8, 2, true, packet); }

    if (status && vector != 7) { expected.emplace_back(0xF8, 2, false, 0x537F); }

    if (packet == 0xE8D9 && !vector) {
        expected.emplace_back(0xFC, 2, true, 0x124); expected.emplace_back(0xFC, 2, true, cs);
    }

    if (generalMemory && !vector && (packet == 0x06D9 || packet == 0x1ED9)) {
        for (unsigned pointer : {0x124u, unsigned(cs), unsigned(offset), pe ? 32u : 0x4000u}) {
            expected.emplace_back(0xFC, 2, true, pointer);
        }
    }

    if (!vector && statusMemory) {
        if (address & 1) {
            expected.emplace_back(address, 1, true, 0x7F); expected.emplace_back(address+1, 1, true, 0x53);
        } else { expected.emplace_back(address, 2, true, 0x537F); }
    }

    for (const auto& a : host.accesses) {
        if (a.io || (!a.fetch && a.address >= address-1 && a.address < address+3)) {
            actual.emplace_back(a.address, a.bytes, a.write, a.bytes == 1 ? a.value & 0xFF : a.value);
        }
    }

    if (actual != expected) {
        std::cerr << "packet " << std::hex << packet << " MSW " << msw << " access " << unsigned(ar)
                  << " limit " << limit << " offset " << offset << " vector " << vector << " bus";

        for (auto [a, size, write, data] : actual) {
            std::cerr << " (" << a << ',' << size << ',' << write << ',' << data << ')';
        }

        throw std::runtime_error("unexpected coprocessor or operand transaction");
    }

    assert(cpu.state().regs[0] == (packet == 0xE0DF && !vector ? 0x537F : 0x579B));
    assert(word(host, address) == (statusMemory && !vector ? 0x537F : 0xDCBA));
    assert(host.memory[address-1] == 0x31 && host.memory[address+2] == 0x20);
}

static unsigned testMemoryDispatch() {
    unsigned count = 0;

    for (bool pe : {false, true}) {
        for (unsigned ar : {0x91u, 0x93u, 0x97u, 0x99u, 0x9Bu, 0x9Fu}) {
            for (unsigned limit : {0x1FFEu, 0x2080u}) {
                for (unsigned condition : {0u, 1u, 2u}) {
                    for (unsigned packet : {0x06D9u, 0x1ED9u, 0x26D9u, 0x36D9u, 0x36DDu}) {
                        const bool input = packet == 0x06D9 || packet == 0x26D9;
                        const bool save = packet == 0x36D9 || packet == 0x36DD;
                        const bool permitted = input ? (!(ar & 8) || (ar & 2)) : (!(ar & 8) && (ar & 2));
                        const bool fits = ar == 0x97 ? limit < 0x2001 : limit >= 0x2002;
                        const unsigned vector = condition == 2 ? 7 : condition == 1 && !save ? 16 : permitted && fits ? 0 : 13;
                        testFaultOrdering(pe, uint16_t(0xFFF2 | pe | (condition == 2 ? 4 : 0)), condition == 1,
                                          uint8_t(ar), uint16_t(limit), 0x2001, {uint8_t(packet), uint8_t(packet >> 8)},
                                          uint16_t(packet), vector, false, true);
                        ++count;
                    }
                }
            }
        }
    }

    return count;
}

struct OperandHost : TestHost {
    bool commanded = false;
    unsigned replies = 0;
    static uint16_t reply(unsigned i) { return uint16_t(0x8361+13*i); }

    uint16_t read(uint32_t a, unsigned n, bool fetch, bool io, uint64_t tick) {
        auto value=TestHost::read(a,n,fetch,io,tick);

        if (io && a==0xFA) { value=reply(replies++); accesses.back().value=value; }

        return value;
    }

    void write(uint32_t a, uint16_t data, unsigned n, bool io, uint64_t tick) {
        TestHost::write(a,data,n,io,tick);

        if (io && a==0xF8) { commanded=true; }
    }
};

static void testOperandService(bool pe, uint16_t packet, unsigned words, unsigned room, bool down, bool late, bool oddBase) {
    OperandHost host;

    GeneratedCpu cpu;
    auto s=GeneratedCpu::resetState();
    const bool read=packet==0x26D9 || packet==0x06D9;
    const unsigned offset=down ? 0x10000-room : 0x2000+(room & 1);
    const unsigned base=0x40000+unsigned(oddBase);
    const unsigned address=base+offset;
    const uint16_t limit=uint16_t(down ? 0x1000 : offset+room-1);
    s.regs[4]=0x8000; s.regs[8]=pe ? 32 : 0x4000; s.regs[9]=pe ? 8 : 0x1000;
    s.regs[10]=pe ? 16 : 0x2000; s.regs[13]=0x124; s.regs[23]=0xFFF2+unsigned(pe);

    s.segmentCaches[0]={base,limit,uint8_t(down ? 0x97 : 0x93)};
    s.segmentCaches[1]={0x10000,0xFFFF,0x9B}; s.segmentCaches[2]={0x20000,0xFFFF,0x93};
    s.globalTable={0x60000,0x27,0}; s.interruptTable={pe ? 0x70000u : 0u,0x7FF,0};
    host.load(0x60008,{0xFF,0xFF,0,0,1,0x9B,0,0});
    host.load(4*9,{0,4,0,0x10}); host.load(0x70000+8*9,{0,4,8,0,0,0x86,0,0});
    host.memory[0x10400]=0xF4;
    host.load(0x10124,{0x26,uint8_t(packet),uint8_t(packet>>8),uint8_t(offset),uint8_t(offset>>8)});
    std::fill_n(host.memory.begin()+0x10129,24,0x90); host.memory[0x10141]=0xF4;
    auto initialByte=[](unsigned i) { return uint8_t(0x20+3*i); };

    for (unsigned i=0; i<2*words+2; ++i) { host.memory[address+i]=initialByte(i); }

    host.waits=late ? 2 : 0;

    cpu.reset(s);
    unsigned admitted=0;
    bool previous=false;

    for (unsigned tick=0; tick<2300; ++tick) {
        const bool ack=cpu.coprocessorDataAcknowledge();

        if (ack && !previous) { ++admitted; }

        previous=ack;
        cpu.setCoprocessorDataRequest(host.commanded && admitted<words && (!late || tick>=800));
        cpu.clockFast(host);
    }

    const bool overrun=2*words>room;

    assert(host.commanded && cpu.halted() && cpu.instructionPointer()==(overrun ? 0x401 : 0x142));
    assert(cpu.state().regs[4]==(overrun ? 0x7FFA : 0x8000));

    if (overrun) {
        const auto saved=word(host,0x27FFA);

        assert(saved>=0x129 && saved<=0x142 && (!late || saved==0x142));
        assert(word(host,0x27FFC)==s.regs[9] && word(host,0x27FFE)==2);
    }

    const unsigned permitted=std::min(2*words,room);
    const unsigned count=(address & 1) ? permitted : permitted & ~1u;
    std::vector<uint16_t> data;
    unsigned next=0;

    for (const auto& a:host.accesses) {
        if (a.io && a.address==0xFA) {
            assert(a.bytes==2 && a.write==read);

            data.push_back(a.value);
        } else if (!a.io && !a.fetch && a.address>=0x40000 && a.address<0x60000) {
            assert(a.address==address+next && a.write!=read);
            assert(a.bytes==((address & 1) ? 1u : std::min(2u,count-next)));

            for (unsigned i=0; i<a.bytes; ++i,++next) {
                const auto expected=read ? initialByte(next) : uint8_t(OperandHost::reply(next/2)>>(8*(next & 1)));

                assert(uint8_t(a.value>>(8*i))==expected);
            }
        }
    }

    assert(next==count && admitted==(count+1)/2);
    assert(data.size()==(read ? count/2 : (count+1)/2));

    for (unsigned i=0; i<data.size(); ++i) {
        const auto expected=read ? uint16_t(initialByte(2*i) | (unsigned(initialByte(2*i+1))<<8)) : OperandHost::reply(i);

        assert(data[i]==expected);
    }

    assert(host.memory[address+count]==initialByte(count));
}

static unsigned testOperandServices() {
    unsigned count=0;

    for (bool pe:{false,true}) {
        for (auto [packet,words]:std::vector<std::pair<uint16_t,unsigned>>{
                {0x06D9,2},{0x1ED9,2},{0x26D9,7},{0x36D9,7},{0x36DD,47}}) {
            for (unsigned room:{2u,2*words-1,2*words,2*words+1}) {
                for (bool down:{false,true}) {
                    for (bool late:{false,true}) {
                        for (bool oddBase:{false,true}) {
                            testOperandService(pe,packet,words,room,down,late,oddBase);
                            ++count;
                        }
                    }
                }
            }
        }
    }

    return count;
}

static unsigned testStatusStoreLimits() {
    unsigned count = 0;

    for (unsigned op : {0xD9u, 0xDDu}) {
        for (bool em : {false, true}) {
            for (unsigned offset : {0x2000u, 0x2001u}) {
                for (unsigned ar : {0x91u, 0x93u, 0x97u}) {
                    for (int delta = -2; delta <= 1; ++delta) {
                        const auto limit = uint16_t(int(offset)+delta);
                        const bool allowed = (ar == 0x97 && offset > limit) || (ar == 0x93 && offset+1 <= limit);
                        testFaultOrdering(true, em ? 0xFFF7 : 0xFFF3, false, uint8_t(ar), limit, uint16_t(offset),
                                          {uint8_t(op), 0x3E}, uint16_t(0x3E00 | op), em ? 7 : allowed ? 0 : 13, true);
                        ++count;
                    }
                }
            }
        }
    }

    return count;
}

static unsigned testNumericErrors() {
    unsigned count = 0;

    for (bool pe : {false, true}) {
        for (bool error : {false, true}) {
            for (unsigned mask : {0u, 4u, 8u}) {
                const auto msw = uint16_t(0xFFF2 | unsigned(pe) | mask);
                auto test = [&](std::initializer_list<uint8_t> op, uint16_t packet, bool waits, bool mem = false) {
                    const bool nm = packet ? bool(mask) : mask == 8;
                    testFaultOrdering(pe, msw, error, 0x93, 0xFFFF, 0x2000, op, packet,
                                      nm ? 7 : waits && error ? 16 : 0, mem);
                    ++count;
                };

                test({0x9B}, 0, true);
                test({0xD9, 0xE8}, 0xE8D9, true);
                test({0xDF, 0xE0}, 0xE0DF, false);
                test({0xD9, 0x3E}, 0x3ED9, false, true);
                test({0xDB, 0xE2}, 0xE2DB, false);
            }
        }
    }

    return count;
}

struct ReplayNpxHost : TestHost {
    unsigned resultAddress=0, targetStart=0;
    bool phase=false, command=false;
    std::deque<uint16_t> status, data;

    uint16_t read(uint32_t a, unsigned n, bool fetch, bool io, uint64_t tick) {
        auto value=TestHost::read(a,n,fetch,io,tick);

        if (phase && io && (a==0xFA || a==0xF8)) {
            auto& replies=a==0xFA ? data : status;

            if (replies.empty()) { throw std::runtime_error("extra request for a 287 reply"); }

            value=replies.front(); replies.pop_front(); accesses.back().value=value;
        }

        return value;
    }

    void write(uint32_t a, uint16_t v, unsigned n, bool io, uint64_t tick) {
        TestHost::write(a,v,n,io,tick);

        if (!io && a==resultAddress+8 && v==0xB00B) { phase=true; targetStart=unsigned(accesses.size()); }

        if (phase && io && a==0xF8) { command=true; }
    }
};

static void replayOperands() {
    unsigned cases=0, asynchronous=0, sameIp=0, index;
    std::string image;

    while (std::cin>>index>>image) {
        ReplayNpxHost host;
        auto s=loadHardwareFixture(std::cin,image,host);
        unsigned ax,bx,marker,words,regions;

        if (!(std::cin>>host.resultAddress>>ax>>bx>>marker>>words>>regions)) { throw std::runtime_error("operand replay header"); }

        std::vector<std::pair<unsigned,std::string>> readbacks;

        for (unsigned i=0; i<regions; ++i) {
            unsigned address; std::string data;

            if (!(std::cin>>address>>data) || data.size()%2 || address+data.size()/2>host.memory.size()) {
                throw std::runtime_error("invalid operand readback");
            }

            readbacks.emplace_back(address,std::move(data));
        }

        using PhysicalTransfer=std::tuple<unsigned,unsigned,bool,bool,unsigned>;
        std::vector<PhysicalTransfer> expected,actual;
        unsigned count;

        if (!(std::cin>>count)) { throw std::runtime_error("missing operand bus count"); }

        for (unsigned i=0; i<count; ++i) {
            unsigned address,bytes,io,write,value;

            if (!(std::cin>>address>>bytes>>io>>write>>value)) { throw std::runtime_error("incomplete physical transfer for operand"); }

            expected.emplace_back(address,bytes,bool(io),bool(write),value);

            if (io && !write) { (address==0xFA ? host.data : host.status).push_back(uint16_t(value)); }
        }

        GeneratedCpu cpu;

        cpu.reset(s);
        unsigned admitted=0;
        bool previous=false;

        try {
            for (unsigned tick=0; tick<4200; ++tick) {
                const bool ack=cpu.coprocessorDataAcknowledge();

                if (ack && !previous) { ++admitted; }

                previous=ack;
                cpu.setCoprocessorDataRequest(host.command && admitted<words);
                cpu.clockFast(host);
            }
        } catch (const std::exception& e) {
            throw std::runtime_error("operand "+std::to_string(index)+" u"+hex(cpu.microaddress(),3)+" "+e.what());
        }

        const auto capturedAx=word(host,host.resultAddress);

        if (!host.phase || word(host,host.resultAddress+4)!=marker || word(host,host.resultAddress+2)!=bx ||
            (marker!=0xF009 && capturedAx!=ax)) {
            throw std::runtime_error("operand "+std::to_string(index)+" endpoint "+hex(word(host,host.resultAddress+4),4)
                                     +" AX "+hex(capturedAx,4)+" BX "+hex(word(host,host.resultAddress+2),4)
                                     +" ES base "+hex(cpu.state().segmentCaches[0].base.value_or(0),6)
                                     +" ES limit "+hex(cpu.state().segmentCaches[0].limit.value_or(0),4)
                                     +" NPX limit "+hex(cpu.state().coprocessorUpperLimit.value_or(0),4)
                                     +" command/LOCK "+std::to_string(host.command)+"/"+std::to_string(host.lock)
                                     +" requested "+std::to_string(words)+" acknowledged "+std::to_string(admitted)
                                     +" replies left "+std::to_string(host.data.size()));
        }

        if (marker==0xF009) {
            ++asynchronous;
            sameIp+=capturedAx==ax;

            if (word(host,0x27FFA)!=capturedAx || word(host,0x27FFC)!=s.regs[9] || word(host,0x27FFE)!=2) {
                throw std::runtime_error("operand overrun frame");
            }
        }

        for (const auto& [base,data]:readbacks) {
            for (size_t i=0; i<data.size(); i+=2) {
                if (host.memory[base+i/2]!=std::stoul(data.substr(i,2),nullptr,16)) {
                    throw std::runtime_error("operand "+std::to_string(index)+" readback at "+hex(base+unsigned(i/2),6));
                }
            }
        }

        for (size_t i=host.targetStart; i<host.accesses.size(); ++i) {
            const auto& a=host.accesses[i];
            const bool operand=std::any_of(readbacks.begin(),readbacks.end(),[&](const auto& block) {
                return a.address>=block.first && a.address-block.first<block.second.size()/2;
            });

            if (a.io || (operand && !a.fetch)) {
                actual.emplace_back(a.address,a.bytes,a.io,a.write,a.value & (a.bytes==1 ? 0xFF : 0xFFFF));
            }
        }

        if (actual!=expected || !host.status.empty() || !host.data.empty()) {
            throw std::runtime_error("operand "+std::to_string(index)+" physical transfer mismatch for data or port access");
        }

        ++cases;
    }

    std::cout<<"{\"matched_operand_captures\":"<<cases<<",\"asynchronous_overruns\":"<<asynchronous
             <<",\"same_overrun_ip\":"<<sameIp<<"}\n";
}

int main(int argc, char** argv) {
    if (argc==2 && std::string(argv[1])=="--hardware-operands") { replayOperands(); return 0; }

    const std::vector<std::vector<uint8_t>> probes = {
        {0xD9, 0x26, 0, 0x20}, {0xD9, 0x36, 0, 0x20}, {0xD9, 0x1E, 0, 0x20},
        {0xD9, 0x06, 0, 0x20}, {0xDB, 0xE2}, {0xD9, 0xE8}, {0xDF, 0xE0},
        {0xD9, 0x3E, 0, 0x20}, {0xDD, 0x3E, 0, 0x20}, {0x9B}, {0x90}
    };

    StatusHost host;

    GeneratedCpu cpu;
    unsigned cases = 0;

    for (unsigned bits = 0; bits < 16; ++bits) {
        const bool pe = bits & 1;
        auto s = GeneratedCpu::resetState();
        s.regs[23] = uint16_t(0xFFF0 | bits);
        s.regs[9] = pe ? 8 : 0x1000; s.regs[10] = pe ? 16 : 0x2000;
        s.regs[11] = pe ? 24 : 0x3000; s.regs[4] = 0x8000;
        s.regs[13] = 0x11D; s.regs[14] = 0x202;

        s.segmentCaches[1] = {0x10000, 0xFFFF, 0x9B};
        s.segmentCaches[2] = {0x20000, 0xFFFF, 0x93};
        s.segmentCaches[3] = {0x30000, 0xFFFF, 0x93};
        s.globalTable = {0x60000, 0x27, 0};
        s.interruptTable = {pe ? 0x70000u : 0u, 0x7FF, 0};
        host.load(7 * 4, {0, 2, 0, 0x10});
        host.load(0x70000 + 7 * 8, {0, 2, 8, 0, 0, 0x86, 0, 0});
        host.load(0x60008, {0xFF, 0xFF, 0, 0, 1, 0x9B, 0, 0});
        host.load(0x10200, {0xF4});

        for (const auto& op : probes) {
            const bool esc = op[0] >= 0xD8;
            const bool fault = esc ? bool(bits & 0x0C) : op[0] == 0x9B && (bits & 0x0A) == 0x0A;
            const bool status = esc && (op[0] == 0xDF || op[1] == 0x3E);

            if (esc && !fault && !status) { continue; }

            std::copy(op.begin(), op.end(), host.memory.begin() + 0x1011D);
            host.memory[0x1011D + op.size()] = 0xF4;

            for (bool busy : {false, true}) {
                if (busy && !status) { continue; }

                host.accesses.clear();
                host.load(0x32000, {0xBA, 0xDC});
                host.waits = bits & 2;

                cpu.reset(s);
                cpu.setCoprocessorInputs(busy, false);

                if (busy && !fault) {
                    cpu.runFor(host, 160);

                    assert(!cpu.halted());

                    cpu.setCoprocessorInputs(false, false);
                }

                if (cpu.runFor(host, 1000) != GeneratedCpu::RunResult::Halt) {
                    throw std::runtime_error("coprocessor probe did not reach HLT");
                }

                assert(cpu.instructionPointer() == (fault ? 0x201 : 0x11E + op.size()));
                assert(cpu.state().regs[4] == (fault ? 0x7FFA : 0x8000));

                if (fault) {
                    assert(word(host, 0x27FFA) == 0x11D && word(host, 0x27FFC) == *s.regs[9]);
                    assert(word(host, 0x27FFE) == 0x202);
                }

                unsigned commands = 0, replies = 0;

                for (const auto& a : host.accesses) {
                    if (a.io) {
                        assert(a.address == 0xF8 && a.bytes == 2);

                        if (a.write) {
                            assert(esc && a.value == uint16_t(op[0] | (op[1] << 8)));

                            ++commands;
                        } else { ++replies; }
                    }

                    if (a.address >= 0x32000 && a.address < 0x32010) {
                        assert(status && !fault && op.size() == 4 && a.write && a.value == 0x537F);
                    }
                }

                assert(commands == unsigned(status && (!fault || !busy)));
                assert(replies == unsigned(status && !fault));
                assert(word(host, 0x32000) == (status && !fault && op.size() == 4 ? 0x537F : 0xDCBA));
                assert(cpu.state().regs[0] == (status && !fault && op[0] == 0xDF ? 0x537F : *s.regs[0]));

                ++cases;
            }
        }
    }

    // IRET retries a busy WAIT for NMI and enabled INTR. Masked INTR keeps polling.
    for (unsigned mode = 0; mode < 3; ++mode) {
        const bool nmi = mode == 0, enabledIntr = mode == 1;
        auto s = GeneratedCpu::resetState();
        s.regs[9] = 0x1000; s.regs[10] = 0x2000; s.regs[4] = 0x8000; s.regs[13] = 0x100;
        s.regs[14] = enabledIntr ? 0x202 : 2;

        s.segmentCaches[1] = {0x10000, 0xFFFF, 0x9B}; s.segmentCaches[2] = {0x20000, 0xFFFF, 0x93};
        host.load(0x10100, {0x9B, 0xF4}); host.load(0x400, {0, 0});
        host.load((nmi ? 2 : host.interruptVector) * 4, {0, 2, 0, 0x10});
        host.load(0x10200, {0xC7, 0x06, 0x00, 0x04, 0xCD, 0xAB, 0xCF});

        cpu.reset(s); cpu.setCoprocessorInputs(true, false);

        for (unsigned i = 0; i < 100 && cpu.microaddress() != 0x2BC; ++i) { cpu.clockFast(host); }

        assert(cpu.microaddress() == 0x2BC);

        host.acknowledgements = 0; host.intr = !nmi; cpu.setNmiLine(nmi);

        cpu.runFor(host, 4); host.intr = false; cpu.setNmiLine(false); cpu.runFor(host, 500);

        assert(word(host, 0x400) == (nmi || enabledIntr ? 0xABCD : 0));
        assert(host.acknowledgements == (enabledIntr ? 2u : 0u));

        if (nmi || enabledIntr) { assert(word(host, 0x27FFA) == 0x100); }

        assert(!cpu.halted() && cpu.instructionPointer() == 0x100);

        cpu.setCoprocessorInputs(false, false); cpu.runFor(host, 200);

        assert(cpu.halted() && cpu.instructionPointer() == 0x102);
    }

    const auto privilegeCases = testStatusPrivilege();

    std::cout << "{\"coprocessor_availability_cases\":" << cases << ",\"wait_interrupt_cases\":3,"
              << "\"coprocessor_privilege_cases\":" << privilegeCases
              << ",\"register_command_cases\":" << testRegisterCommands()
              << ",\"status_store_limit_cases\":" << testStatusStoreLimits()
              << ",\"numeric_error_cases\":" << testNumericErrors()
              << ",\"memory_dispatch_cases\":" << testMemoryDispatch()
              << ",\"operand_service_cases\":" << testOperandServices() << "}\n";
}
