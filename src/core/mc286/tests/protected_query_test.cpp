// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
// Verify LAR/LSL/VERR/VERW descriptor queries through the protection PLA and ROM paths.
#include "ExecutionUnit.h"
#include "HardwareFixture.h"
#include <algorithm>
#include <array>
#include <iostream>
#include <map>
#include <tuple>

using namespace marty::mc286;

static void check(bool v,const std::string& s) { if (!v) { throw std::runtime_error(s); } }

static void put(Memory& m,unsigned a,unsigned v) { m.bytes[a]=uint8_t(v); m.bytes[a+1]=uint8_t(v>>8); }

struct DescriptorReplayHost : TestHost {
    struct DrivenRead { uint32_t address; unsigned waits; uint16_t value; };
    std::optional<DrivenRead> response;
    std::optional<unsigned> stringPort;
    std::vector<uint16_t> inputWords;
    unsigned nextInput = 0;
    unsigned serviced = 0;

    void startAccess(uint32_t address, unsigned bytes, bool fetch, bool io, bool write, bool ack) {
        TestHost::startAccess(address,bytes,fetch,io,write,ack);

        if (response && response->address == address && !fetch && !io && !write && !ack) {
            check(bytes == 2, "query bus response width");

            remaining = response->waits;
        }
    }

    uint16_t read(uint32_t address, unsigned bytes, bool fetch, bool io, uint64_t time) {
        const auto original = TestHost::read(address,bytes,fetch,io,time);

        if (stringPort && io) {
            check(address == *stringPort && bytes == 2 && nextInput < inputWords.size(), "string port read");

            accesses.back().value = inputWords[nextInput++];
            return accesses.back().value;
        }

        if (!response || response->address != address || fetch || io) { return original; }

        ++serviced;
        accesses.back().value = response->value;
        return response->value;
    }
};

struct ReplayCounts {
    unsigned cases = 0;
    std::array<std::array<unsigned, 2>, 3> queryDrain{};
    std::array<std::array<unsigned, 2>, 2> firstIdtPath{};
    std::array<std::array<unsigned, 2>, 3> taskSave{};
    std::map<std::tuple<unsigned,bool,int,bool,bool,bool>,unsigned> taskSequences;
    std::map<std::tuple<bool,unsigned,bool,bool,bool,bool>,unsigned> backlinkPaths;
    std::map<std::tuple<std::string,unsigned,bool,bool,bool>,unsigned> taskGatePaths;
    std::map<std::tuple<std::string,bool,unsigned,std::string,std::array<bool,6>>,unsigned> taskFaultPaths;
    std::map<std::tuple<unsigned,bool,bool,bool,int,int,bool>,unsigned> ringStackPaths;
    std::map<std::tuple<unsigned,bool,bool,bool,bool,bool>,unsigned> returnFramePaths;
    std::map<std::tuple<unsigned,bool,bool,bool,bool,bool>,unsigned> idtPaths;
    std::map<std::tuple<bool,unsigned,unsigned>,unsigned> ivtPaths;
    std::map<std::tuple<bool,unsigned,unsigned,bool,bool,bool>,unsigned> repeatPaths;
};

struct HardwareReplay {
    const bool taskReturn, taskEvent, taskOutgoing, taskCache, taskBacklink, taskGate, taskFault, parameterFrame, ringFrame, ringTss, returnCache, returnFrame, idtBound, ivtBound, pulseNmi, suppliedAckWords, pulseIntr, stringIo, repeatSequence, traceRepeat, queryReady, gate, supported;
    explicit HardwareReplay(const std::string& mode) :
        taskReturn(mode == "--hardware-task-return"), taskEvent(taskReturn || mode == "--hardware-task-event"),
        taskOutgoing(mode == "--hardware-task-outgoing"), taskCache(taskOutgoing || mode == "--hardware-task-cache"),
        taskBacklink(mode == "--hardware-task-cache" || mode == "--hardware-backlink"),
        taskGate(mode == "--hardware-task-gate"), taskFault(taskOutgoing || mode == "--hardware-task-fault"),
        parameterFrame(mode == "--hardware-gate-parameters"), ringFrame(parameterFrame || mode == "--hardware-ring-frame"),
        ringTss(ringFrame || mode == "--hardware-ring-tss"), returnCache(mode == "--hardware-return-cache"),
        returnFrame(returnCache || mode == "--hardware-return-frame"), idtBound(mode == "--hardware-idt-bound"),
        ivtBound(mode == "--hardware-ivt-bound"), pulseNmi(mode == "--hardware-nmi"),
        suppliedAckWords(taskEvent || taskGate || idtBound || ivtBound || (ringTss && !parameterFrame) || mode == "--hardware-intr-words"), pulseIntr(suppliedAckWords || mode == "--hardware-intr"),
        stringIo(mode == "--hardware-string-io"), repeatSequence(mode == "--hardware-repeat-sequence"),
        traceRepeat(stringIo || repeatSequence || mode == "--hardware-repeat"), queryReady(mode == "--hardware-query-ready"),
        gate(pulseNmi || pulseIntr || parameterFrame || returnFrame || traceRepeat || taskBacklink || taskFault || mode == "--hardware-gate"), supported(gate || queryReady || mode == "--hardware") {}
    ReplayCounts readFixtures() const;
};

// Read guest code, LOADALL state, and expected physical transfers for descriptor-table accesses from stdin.
ReplayCounts HardwareReplay::readFixtures() const {
    ReplayCounts counts;
    unsigned index = 0;
    std::string image;

    while (std::cin >> index >> image) {
        const auto label = std::string(gate ? "hardware gate " : "hardware query ") + std::to_string(index);

        DescriptorReplayHost host;
        const auto s=loadHardwareFixture(std::cin,image,host);
        unsigned resultAddress, ax, bx, marker, count;

        check(bool(std::cin >> resultAddress >> ax >> bx >> marker >> count), label + " expectations");

        using PhysicalTransfer = std::tuple<unsigned, unsigned, unsigned, bool>;
        std::vector<PhysicalTransfer> expected, observed;

        for (unsigned i = 0; i < count; ++i) {
            unsigned address, bytes, data;

            check(bool(std::cin >> address >> bytes >> data), label + " expected physical transfer");

            unsigned write = 0;

            if (gate) { check(bool(std::cin >> write) && write <= 1, label + " bus direction"); }

            expected.emplace_back(address, bytes, data, bool(write));
        }

        std::vector<std::pair<unsigned, std::string>> readbacks;

        if (gate) {
            unsigned blocks;

            check(bool(std::cin >> blocks), label + " readback blocks");

            for (unsigned i = 0; i < blocks; ++i) {
                unsigned address; std::string data;

                check(bool(std::cin >> address >> data) && data.size()%2 == 0 &&
                      address + data.size()/2 <= host.memory.size(), label + " readback region");
                readbacks.emplace_back(address, std::move(data));
            }
        }

        unsigned cacheBase=0, cacheLimit=0, visibleTr=0, msw=0;

        if (taskCache) {
            check(bool(std::cin >> cacheBase >> cacheLimit >> visibleTr >> msw),label + " physical task-cache readout");
        }

        std::array<SegmentCache,2> returnedCaches{};

        if (returnCache) {
            for (auto& cache : returnedCaches) {
                unsigned base,limit,access;

                check(bool(std::cin >> base >> limit >> access) && base<=0xffffff && limit<=0xffff && access<=0xff,
                      label + " physical segment-cache readout");
                cache = {base,uint16_t(limit),uint8_t(access)};
            }
        }

        std::string physicalSaveOrder;

        if (taskFault) { check(bool(std::cin >> physicalSaveOrder),label + " physical outgoing-save order"); }

        unsigned pulseIp = 0, hold = 0, acknowledgements = 0, triggerAddress = 0;

        if (pulseNmi || pulseIntr) { check(bool(std::cin >> pulseIp) && pulseIp < 0x10000, label + " pin trigger IP"); }

        if (pulseIntr) {
            check(bool(std::cin >> hold >> host.interruptVector >> acknowledgements >> triggerAddress) && hold <= 1 &&
                  host.interruptVector < 256 && acknowledgements <= 2,label + " INTR stimulus");

            if (suppliedAckWords) {
                unsigned first, second;

                check(bool(std::cin >> first >> second) && first <= 0xffff && second <= 0xffff &&
                      (!acknowledgements || (second & 0xff) == host.interruptVector), label + " INTA device words");
                host.firstAcknowledgeWord = static_cast<uint16_t>(first);
                host.interruptVector = static_cast<uint16_t>(second);
            }
        }

        unsigned expectedResponses = 0;

        if (queryReady) {
            unsigned address, waits, word;

            check(bool(std::cin >> address >> waits >> word >> expectedResponses) && address < (1u << 24) &&
                  waits <= 64 && word <= 0xffff && expectedResponses <= 1, label + " query bus stimulus");
            host.response = DescriptorReplayHost::DrivenRead{address,waits,static_cast<uint16_t>(word)};
        }

        using StringIoPhysicalTransfer = std::tuple<unsigned,unsigned,unsigned,unsigned>;
        std::vector<StringIoPhysicalTransfer> expectedString, observedString;

        if (stringIo) {
            unsigned port, words, physicalTransferCount;

            check(bool(std::cin >> port >> words) && port < 0x10000 && words <= 64,label + " string port setup");

            host.stringPort = port;

            for (unsigned i = 0; i < words; ++i) {
                unsigned word;

                check(bool(std::cin >> word) && word <= 0xffff,label + " string input word");

                host.inputWords.push_back(static_cast<uint16_t>(word));
            }

            check(bool(std::cin >> physicalTransferCount) && physicalTransferCount <= 64,label + " string I/O physical transfer count");

            for (unsigned i = 0; i < physicalTransferCount; ++i) {
                unsigned address, kind, bytes, data;

                check(bool(std::cin >> address >> kind >> bytes >> data),label + " string I/O physical transfer");

                expectedString.emplace_back(address,kind,bytes,data);
            }
        }

        auto resultWord = [&](unsigned n) {
            const auto address = resultAddress + 2*n;
            return unsigned(host.memory.at(address) | unsigned(host.memory.at(address+1)) << 8);
        };

        GeneratedCpu cpu(traceRepeat || taskBacklink || taskGate || taskFault || ringTss || returnFrame || idtBound || ivtBound); cpu.reset(s);
        bool visitedQueryDrain = false;
        const bool traceIdt = suppliedAckWords && !idtBound && (s.regs[0x17].value_or(0) & 1) &&
            (!(taskGate || ringTss) || pulseIp || host.memory.at(0x1010b)==0xcd);
        bool visitedPrivilegedCheck = false, visitedHardwareEntry = false, firstGateRead = false;
        struct TaskPath {
            bool watching = false, save45b = false, save56c = false, load474 = false;
            bool ipNext = false, ipCurrent = false;
            int branch46a = -1;
        };

        std::array<TaskPath,2> taskPaths{};
        std::optional<uint32_t> secondTss;
        std::string saveOrder;
        bool watchingSaveBranch = false;
        unsigned watchingSelectorFault = 0;
        int selectorFaultTarget = -1, stackFaultTarget = -1;
        auto currentSetupWords = [&]() {
            const auto& visits = cpu.executionUnit().coverage();
            return std::array<bool,6>{visits[0x45b]!=0,visits[0x56c]!=0,visits[0x574]!=0,visits[0x474]!=0,
                                      visits[0x488]!=0,visits[0x48b]!=0};
        };

        std::optional<std::array<bool,6>> beforeFaultIdt;

        try {
            bool injected = false;

            for (unsigned i = 0; i < 1500 && resultWord(2) != marker; ++i) {
                if (ringTss && cpu.executionUnit().executing()) {
                    const auto pc = cpu.microaddress();

                    if (pc == 0x5d2 || pc == 0x5d8) { watchingSelectorFault = pc; }

                    if (watchingSelectorFault && (pc == 0x5ed || pc == 0x5d4 || pc == 0x5da)) {
                        (watchingSelectorFault == 0x5d2 ? selectorFaultTarget : stackFaultTarget) = pc;
                        watchingSelectorFault = 0;
                    }
                }

                if (taskFault && cpu.executionUnit().executing()) {
                    const auto pc = cpu.microaddress();

                    if (pc == 0x46a) { watchingSaveBranch = true; }

                    if (watchingSaveBranch && (pc == 0x45a || pc == 0x46c)) {
                        saveOrder += pc == 0x45a ? 'S' : 'K';
                        watchingSaveBranch = false;
                    }
                }

                if (taskEvent) {
                    const auto& unit = cpu.executionUnit();
                    const auto installed = unit.state().taskState.base;

                    if (cpu.instructionBoundary() && installed && installed!=s.taskState.base) { secondTss = installed; }

                    if (unit.executing()) {
                        const bool returning = taskReturn && unit.activeInstruction().synthesized.offset == 0x323;
                        auto& path = taskPaths[returning];
                        const auto pc = cpu.microaddress();

                        if (pc == 0x46a) { path.watching = true; }

                        if (path.watching && (pc == 0x45a || pc == 0x46c)) {
                            path.branch46a = pc;
                            path.watching = false;
                        }

                        path.save45b |= pc == 0x45b;
                        path.save56c |= pc == 0x56c;
                        path.load474 |= pc == 0x474;
                        path.ipNext |= pc == 0x462;
                        path.ipCurrent |= pc == 0x464;
                    }
                }

                if (queryReady && cpu.executionUnit().executing() && cpu.microaddress() == 0x3e0) {
                    visitedQueryDrain = true;
                }

                if (traceIdt && !firstGateRead && cpu.executionUnit().executing()) {
                    visitedPrivilegedCheck |= cpu.microaddress() == 0x53a;
                    visitedHardwareEntry |= cpu.microaddress() == 0x545;
                }

                if (pulseIp) {
                    const auto& unit = cpu.executionUnit();
                    const bool atTarget = (unit.executing() && unit.activeInstruction().synthesized.offset == pulseIp) ||
                                          (cpu.instructionBoundary() && cpu.instructionPointer() == pulseIp);
                    const bool atRead = !host.accesses.empty() && !host.accesses.back().write &&
                                        !host.accesses.back().fetch && host.accesses.back().address == triggerAddress;
                    const bool pulse = !injected && (triggerAddress ? atRead : atTarget);

                    if (pulseNmi) { cpu.setNmiLine(pulse); }

                    if (pulseIntr) { host.intr = pulse || (hold && injected && host.acknowledgements < 2); }

                    injected |= pulse;
                }

                cpu.clockFast(host);

                if (taskFault && !beforeFaultIdt && !host.accesses.empty()) {
                    const auto& a = host.accesses.back();

                    if (!a.write && !a.fetch && !a.io && a.address - *s.interruptTable.base < 0x800) {
                        beforeFaultIdt = currentSetupWords();
                    }
                }

                if (traceIdt && !firstGateRead && !host.accesses.empty()) {
                    const auto& access = host.accesses.back();
                    const auto offset = access.address - *s.interruptTable.base;
                    firstGateRead = !access.fetch && !access.io && !access.write && offset < 0x800 && offset%8 == 2;
                }
            }

            check(!pulseIp || injected, label + " pin trigger was reached");

            if (pulseIntr) { check(host.acknowledgements == acknowledgements,label + " acknowledge count"); }

            if (queryReady) { check(host.serviced == expectedResponses,label + " selected query read count"); }
        } catch (const Unsupported& e) {
            throw std::runtime_error(label + " at u" + hex(cpu.microaddress(), 3) + ": " + e.what());
        }

        check(resultWord(0) == ax && resultWord(1) == bx && resultWord(2) == marker, label + " AX/BX/marker");

        for (const auto& [address, data] : readbacks) {
            for (size_t p = 0; p < data.size(); p += 2) {
                check(host.memory[address+p/2] == std::stoul(data.substr(p, 2), nullptr, 16),
                      label + " RAM at " + hex(address+p/2, 6));
            }
        }

        auto inRange = [](unsigned address, unsigned base, unsigned bytes) {
            return address >= base && address-base < bytes;
        };

        auto taskBase = [&](unsigned slot) {
            const auto address = *s.globalTable.base + slot + 2;
            return unsigned(host.memory.at(address)) | (unsigned(host.memory.at(address+1))<<8) |
                   (unsigned(host.memory.at(address+2))<<16);
        };

        if (taskCache) {
            const auto& state = cpu.executionUnit().state();

            check(state.taskState.baseKnown() && state.taskState.base == cacheBase && state.taskState.limit == cacheLimit &&
                  state.regs[15] == visibleTr && state.regs[23] == msw, label + " TR selector/cache and MSW");
        }

        for (const auto& a : host.accesses) {
            if (stringIo && !a.fetch && (a.io || inRange(a.address,0x430e0,96) || inRange(a.address,0x320e0,96))) {
                const unsigned kind = (a.io ? 9u : 5u) + a.write;
                observedString.emplace_back(a.address,kind,a.bytes,a.value & (a.bytes == 1 ? 0xff : 0xffff));
            }

            if (a.fetch || a.io) { continue; }

            const unsigned span = gate ? 0x800 : 0x10000;
            const bool observedFrame = (ringFrame || returnFrame || idtBound || ivtBound) && std::any_of(readbacks.begin(),readbacks.end(),[&](const auto& block) {
                return block.first != resultAddress && inRange(a.address,block.first,unsigned(block.second.size()/2));
            });

            if (observedFrame || ((taskBacklink || taskGate || taskFault) && (inRange(a.address,taskBase(0x28),64) || inRange(a.address,taskBase(0x38),64))) ||
                (taskFault && inRange(a.address,taskBase(0x40),64)) ||
                (taskOutgoing && (inRange(a.address,taskBase(0x18),64) || inRange(a.address,taskBase(0x48),64))) ||
                (secondTss && inRange(a.address,*secondTss,44)) ||
                inRange(a.address, *s.globalTable.base, span) || inRange(a.address, *s.localTable.base, span) ||
                (gate && (inRange(a.address, *s.interruptTable.base, span) ||
                          (s.taskState.access.value_or(0) & 0x80 && inRange(a.address, *s.taskState.base, 44))))) {
                observed.emplace_back(a.address, a.bytes, a.value & (a.bytes==1 ? 0xff : 0xffff), a.write);
            }
        }

        if (observed != expected) {
            const auto first = std::mismatch(observed.begin(),observed.end(),expected.begin(),expected.end());
            auto describe = [](const auto& at, const auto& end) {
                if (at==end) { return std::string("end"); }

                const auto [address,bytes,data,write] = *at;
                return std::string(write ? "WR " : "RD ")+hex(address,6)+"/"+std::to_string(bytes)+"="+hex(data,4);
            };

            throw std::runtime_error(label+" transfer "+std::to_string(first.first-observed.begin())+
                " observed "+describe(first.first,observed.end())+" expected "+describe(first.second,expected.end()));
        }

        if (ivtBound) {
            const unsigned vector = acknowledgements ? host.interruptVector&0xff : host.memory.at(0x10107);
            const unsigned start = *s.interruptTable.base + 4*vector;
            const auto words = std::count_if(expected.begin(),expected.end(),[&](const auto& physicalTransfer) {
                const auto a = std::get<0>(physicalTransfer);
                return (a==start || a==start+2) && !std::get<3>(physicalTransfer);
            });
            const auto& visits = cpu.executionUnit().coverage();

            check(!visits[0x5c4] && (visits[0x25b]!=0)==(words<2) && (words<2)==(marker==0xfa0d),
                  label + " real-mode fault dispatch and primary vector reads");
            ++counts.ivtPaths[{acknowledgements!=0,marker,unsigned(words)}];
        }

        if (idtBound) {
            const unsigned vector = acknowledgements ? host.interruptVector&0xff : host.memory.at(0x10107);
            const auto address = *s.interruptTable.base + 8*vector + 4;
            const bool readGate = std::any_of(expected.begin(),expected.end(),[&](const auto& physicalTransfer) {
                return std::get<0>(physicalTransfer)==address && !std::get<3>(physicalTransfer);
            });
            const auto& visits = cpu.executionUnit().coverage();

            check(visits[0x543] && (visits[0x5c4]!=0)==!readGate && (visits[0x5cc]!=0)==(marker==0xfa0d) &&
                  (visits[0x5f6]!=0)==(marker==0xfa0b),label + " IDT reads, fault command and handler");
            ++counts.idtPaths[{marker,acknowledgements!=0,readGate,visits[0x5c4]!=0,visits[0x5cc]!=0,visits[0x5f6]!=0}];
        }

        if (returnFrame) {
            const unsigned opcode = host.memory.at(returnCache ? 0x10111 : 0x10106);
            const unsigned outerSs = (returnCache ? 0x38000 : 0x28000) + (opcode == 0xcf ? 8 : opcode == 0xca ? 10 : 6);
            const bool readOuterSs = std::any_of(expected.begin(),expected.end(),[&](const auto& physicalTransfer) {
                return std::get<0>(physicalTransfer) == outerSs && !std::get<3>(physicalTransfer);
            });
            const auto& visits = cpu.executionUnit().coverage();

            check((visits[0x597]!=0)==readOuterSs,label + " PTSAV3 versus physical outer SS read");

            ++counts.returnFramePaths[{marker,readOuterSs,visits[0x59a]!=0,visits[0x59d]!=0,visits[0x5a0]!=0,visits[0x5a4]!=0}];

            if (returnCache) {
                const auto& caches = cpu.executionUnit().state().segmentCaches;

                check(caches[3]==returnedCaches[0] && caches[0]==returnedCaches[1],label + " live DS/ES caches versus STOREALL");
            }
        }

        if (ringTss) {
            check(!watchingSelectorFault,label + " unresolved selector-fault branch");

            const auto& visits = cpu.executionUnit().coverage();
            ++counts.ringStackPaths[{marker,visits[0x4fc]!=0,visits[0x4fd]!=0,visits[0x4ff]!=0,selectorFaultTarget,stackFaultTarget,visits[0x5d7]!=0}];
        }

        if (stringIo) { check(observedString == expectedString,label + " physical transfers for port and memory operands in order"); }

        if (taskBacklink) {
            const auto& coverage = cpu.executionUnit().coverage();
            const bool iret = host.memory.at(0x10106)==0xcf;
            ++counts.backlinkPaths[{iret,marker,coverage[0x574]!=0,coverage[0x575]!=0,coverage[0x45b]!=0,coverage[0x56c]!=0}];
        }

        if (taskGate) {
            const auto& coverage = cpu.executionUnit().coverage();
            const unsigned opcode = host.memory.at(0x1010b);
            const char* op = pulseIp ? "intr" : opcode==0xcd ? "int" : opcode==0xea ? "gate_jmp" :
                             host.memory.at(0x1010e)==0x40 ? "gate_call" : "direct_call";
            ++counts.taskGatePaths[{op,marker,coverage[0x4c7]!=0,coverage[0x471]!=0,coverage[0x473]!=0}];
        }

        if (taskFault) {
            check(!watchingSaveBranch && (saveOrder.empty() ? "-" : saveOrder) == physicalSaveOrder,
                  label + " 46A continuation versus physical outgoing task writes");
            const unsigned opcode = host.memory.at(0x10106);
            const bool direct = (host.memory.at(*s.interruptTable.base+8*13+5) & 15)==5;
            ++counts.taskFaultPaths[{opcode==0xcf ? "iret" : opcode==0x9a ? "call" : "jmp", direct,marker,saveOrder,
                                     beforeFaultIdt.value_or(currentSetupWords())}];
        }

        if (taskEvent && (marker == 0x7a5c || taskReturn)) {
            const auto oldTss = *s.taskState.base;
            const bool step = taskReturn ? bool(resultWord(10) & 0x100) : bool(host.memory.at(oldTss+17) & 1);

            check(taskPaths[0].ipNext != taskPaths[0].ipCurrent,label + " one task IP write");

            ++counts.taskSave[pulseIp ? 2 : step ? 1 : 0][taskPaths[0].ipCurrent];

            if (taskReturn) {
                check(secondTss.has_value(),label + " intermediate task");

                const bool nested = host.memory.at(*secondTss) == 0x18;

                for (unsigned phase=0; phase<2; ++phase) {
                    const auto& path = taskPaths[phase];

                    check(!path.watching,label + " unresolved task branch in trace");

                    ++counts.taskSequences[{phase,nested,path.branch46a,path.save45b,path.save56c,path.load474}];
                }
            }
        }

        if (traceRepeat) {
            const auto& coverage = cpu.executionUnit().coverage();

            // In the two-instruction sweep only the predecessor is SCAS.
            const bool priorScas = repeatSequence && coverage[0x183] != 0;
            unsigned setup = 0;

            for (const auto address : {0x154,0x168,0x183,0x196,0x1a7,0x31a,0x32a}) {
                if (!coverage[address] || (priorScas && address == 0x183)) { continue; }

                check(!setup,label + " multiple distinct REP setup words");

                setup = unsigned(address);
            }

            ++counts.repeatPaths[{priorScas,setup,marker,coverage[0x5bb]!=0,coverage[0x5bd]!=0,coverage[0x5bf]!=0}];
        }

        ++counts.cases;

        if (firstGateRead) {
            check(visitedPrivilegedCheck != visitedHardwareEntry,label + " first IDT lookup branch");

            ++counts.firstIdtPath[acknowledgements != 0][visitedHardwareEntry];
        }

        if (visitedQueryDrain) {
            check(count < counts.queryDrain.size(), label + " query descriptor read count");

            ++counts.queryDrain[count][(resultWord(1) >> 6) & 1];
        }
    }

    return counts;
}

int main(int argc, char** argv) {
    const HardwareReplay mode(argc == 2 ? argv[1] : "");

    if (mode.supported) {
        const auto counts = mode.readFixtures();
        const auto key = mode.pulseIntr ? "matched_intr_captures" : mode.pulseNmi ? "matched_nmi_captures" :
                         mode.gate ? "matched_gate_captures" : "matched_query_captures";

        std::cout << "{\"" << key << "\":" << counts.cases;

        if (mode.queryReady) {
            std::cout << ",\"mc3e0_by_descriptor_reads\":{";

            for (unsigned reads = 0; reads < counts.queryDrain.size(); ++reads) {
                if (reads) { std::cout << ','; }

                const auto& branch = counts.queryDrain[reads];

                std::cout << '\"' << reads << "\":{\"zf_clear\":" << branch[0] << ",\"zf_set\":" << branch[1] << '}';
            }

            std::cout << '}';
        }

        if (mode.traceRepeat) {
            std::cout << ",\"repeat_paths\":[";
            bool separator = false;

            for (const auto& [path,count] : counts.repeatPaths) {
                const auto [prior,setup,marker,tested,entered,copied] = path;

                if (separator) { std::cout << ','; }

                separator = true;

                std::cout << "{\"setup\":";

                if (setup) { std::cout << '"' << hex(setup,3) << '"'; }
                else { std::cout << "null"; }

                if (mode.repeatSequence) { std::cout << ",\"previous_scas_setup\":" << (prior ? "true" : "false"); }

                std::cout << ",\"endpoint\":\"" << hex(marker,4) << "\",\"visited_5bb\":" << (tested ? "true" : "false")
                          << ",\"visited_5bd\":" << (entered ? "true" : "false") << ",\"visited_5bf\":" << (copied ? "true" : "false")
                          << ",\"captures\":" << count << '}';
            }

            std::cout << ']';
        }

        if (mode.returnFrame) {
            std::cout << ",\"return_frame_paths\":[";
            bool separator = false;

            for (const auto& [key,number] : counts.returnFramePaths) {
                const auto [marker,outer,privilege,segments,ds,es] = key;

                if (separator) { std::cout << ','; }

                separator = true;

                std::cout << "{\"endpoint\":\"" << hex(marker,4) << "\",\"597\":" << (outer ? "true" : "false")
                          << ",\"59a\":" << (privilege ? "true" : "false") << ",\"59d\":" << (segments ? "true" : "false")
                          << ",\"5a0\":" << (ds ? "true" : "false") << ",\"5a4\":" << (es ? "true" : "false")
                          << ",\"captures\":" << number << '}';
            }

            std::cout << ']';
        }

        if (mode.ringTss) {
            std::cout << ",\"ring_stack_paths\":[";
            bool separator = false;

            for (const auto& [key,number] : counts.ringStackPaths) {
                const auto [marker,prepared,first,second,target,stackTarget,zeroed] = key;

                if (separator) { std::cout << ','; }

                separator = true;

                std::cout << "{\"endpoint\":\"" << hex(marker,4) << "\",\"4fc\":" << (prepared ? "true" : "false")
                          << ",\"4fd\":" << (first ? "true" : "false") << ",\"4ff\":" << (second ? "true" : "false")
                          << ",\"after_5d2\":";

                if (target < 0) { std::cout << "null"; } else { std::cout << '"' << hex(unsigned(target),3) << '"'; }

                if (mode.ringFrame) {
                    std::cout << ",\"5d7\":" << (zeroed ? "true" : "false");

                    std::cout << ",\"after_5d8\":";

                    if (stackTarget < 0) { std::cout << "null"; } else { std::cout << '"' << hex(unsigned(stackTarget),3) << '"'; }
                }

                std::cout << ",\"captures\":" << number << '}';
            }

            std::cout << ']';
        }

        if (mode.taskFault) {
            std::cout << ",\"task_fault_paths\":[";
            bool separator = false;

            for (const auto& [key,number] : counts.taskFaultPaths) {
                const auto& [op,direct,marker,route,setup] = key;

                if (separator) { std::cout << ','; }

                separator = true;

                std::cout << "{\"op\":\"" << op << "\",\"delivery\":\"" << (direct ? "task_gate" : "handler_call")
                          << "\",\"endpoint\":\"" << hex(marker,4) << "\",\"after_46a\":[";

                for (size_t i=0;i<route.size();++i) {
                    if (i) { std::cout << ','; }

                    std::cout << (route[i]=='S' ? "\"45A\"" : "\"46C\"");
                }

                std::cout << "],\"first_45b\":" << (setup[0] ? "true" : "false") << ",\"first_56c\":" << (setup[1] ? "true" : "false")
                          << ",\"first_574\":" << (setup[2] ? "true" : "false") << ",\"first_474\":" << (setup[3] ? "true" : "false")
                          << ",\"first_488\":" << (setup[4] ? "true" : "false") << ",\"first_48b\":" << (setup[5] ? "true" : "false")
                          << ",\"captures\":" << number << '}';
            }

            std::cout << ']';
        }

        if (mode.taskGate) {
            std::cout << ",\"task_gate_paths\":[";
            bool separator = false;

            for (const auto& [key,number] : counts.taskGatePaths) {
                const auto& [op,marker,selected,backlink,load] = key;

                if (separator) { std::cout << ','; }

                separator = true;

                std::cout << "{\"op\":\"" << op << "\",\"endpoint\":\"" << hex(marker,4)
                          << "\",\"4c7\":" << (selected ? "true" : "false") << ",\"471\":" << (backlink ? "true" : "false")
                          << ",\"473\":" << (load ? "true" : "false") << ",\"captures\":" << number << '}';
            }

            std::cout << ']';
        }

        if (mode.taskBacklink) {
            std::cout << ",\"backlink_paths\":[";
            bool separator = false;

            for (const auto& [key,number] : counts.backlinkPaths) {
                const auto [iret,marker,prepare,test,save45b,save56c] = key;

                if (separator) { std::cout << ','; }

                separator = true;

                std::cout << "{\"op\":\"" << (iret ? "iret" : "jmp") << "\",\"endpoint\":\"" << hex(marker,4)
                          << "\",\"574\":" << (prepare ? "true" : "false") << ",\"575\":" << (test ? "true" : "false")
                          << ",\"45b\":" << (save45b ? "true" : "false") << ",\"56c\":" << (save56c ? "true" : "false")
                          << ",\"captures\":" << number << '}';
            }

            std::cout << ']';
        }

        if (mode.taskEvent) {
            std::cout << ",\"old_task_ip_write\":{";
            const std::array<const char*,3> names{mode.taskReturn ? "instruction" : "software","single_step","intr"};

            for (unsigned i=0; i<names.size(); ++i) {
                if (i) { std::cout << ','; }

                std::cout << '"' << names[i] << "\":{\"462\":" << counts.taskSave[i][0] << ",\"464\":" << counts.taskSave[i][1] << '}';
            }

            std::cout << '}';
        }

        if (mode.taskReturn) {
            std::cout << ",\"task_sequences\":[";
            bool separator = false;

            for (const auto& [key,number] : counts.taskSequences) {
                const auto [phase,nested,branch,save45b,save56c,load474] = key;

                if (separator) { std::cout << ','; }

                separator = true;

                std::cout << "{\"phase\":\"" << (phase ? "return" : "entry") << "\",\"nested\":" << (nested ? "true" : "false")
                          << ",\"after_46a\":";

                if (branch < 0) { std::cout << "null"; } else { std::cout << '"' << hex(unsigned(branch),3) << '"'; }

                std::cout << ",\"45b\":" << (save45b ? "true" : "false") << ",\"56c\":" << (save56c ? "true" : "false")
                          << ",\"474\":" << (load474 ? "true" : "false") << ",\"captures\":" << number << '}';
            }

            std::cout << ']';
        }

        if (mode.idtBound) {
            std::cout << ",\"idt_limit_paths\":[";
            bool separator = false;

            for (const auto& [key,number] : counts.idtPaths) {
                const auto [marker,ack,read,command,gp,np] = key;

                if (separator) { std::cout << ','; }

                separator = true;

                std::cout << "{\"endpoint\":\"" << hex(marker,4) << "\",\"acknowledged\":" << (ack ? "true" : "false")
                          << ",\"selected_gate_read\":" << (read ? "true" : "false") << ",\"5c4\":" << (command ? "true" : "false")
                          << ",\"5cc\":" << (gp ? "true" : "false") << ",\"5f6\":" << (np ? "true" : "false")
                          << ",\"captures\":" << number << '}';
            }

            std::cout << ']';
        }

        if (mode.ivtBound) {
            std::cout << ",\"real_vector_paths\":[";
            bool separator = false;

            for (const auto& [key,number] : counts.ivtPaths) {
                const auto [ack,marker,words] = key;

                if (separator) { std::cout << ','; }

                separator = true;

                std::cout << "{\"acknowledged\":" << (ack ? "true" : "false") << ",\"endpoint\":\"" << hex(marker,4)
                          << "\",\"selected_words_read\":" << words << ",\"captures\":" << number << '}';
            }

            std::cout << ']';
        }

        if (mode.suppliedAckWords && !mode.idtBound && !mode.ivtBound) {
            std::cout << ",\"first_protected_idt_path\":{";

            for (unsigned ack = 0; ack < 2; ++ack) {
                if (ack) { std::cout << ','; }

                const auto& paths = counts.firstIdtPath[ack];

                std::cout << (ack ? "\"with_inta\":{" : "\"without_inta\":{")
                          << "\"53a\":" << paths[0] << ",\"545\":" << paths[1] << '}';
            }

            std::cout << '}';
        }

        std::cout << "}\n";
        return counts.cases ? 0 : 1;
    }

    unsigned descriptorCases=0,rejectedSelectors=0;

    Model model; model.trace=false; model.explicitSegmentCaches=true;

    for (unsigned context=0;context<4;++context) {
        for (unsigned cpl=0;cpl<4;++cpl) {
            for (unsigned rpl=0;rpl<4;++rpl) {
                for (unsigned access=0;access<256;++access) {
                    for (bool mem:{false,true}) {
                        // Include GDT/LDT, both P values, every type/DPL, and
                        // alternating initial ZF. Limits cover all bit lanes.
                        const unsigned table=(access&1)?0x14000:0x12000;
                        const unsigned selector=0x28|((access&1)?4:0)|rpl;
                        const unsigned limit=access*257;

                        State s;

                        for (unsigned reg=0;reg<16;++reg) { s.regs[reg]=uint16_t(0xA55A+reg*7); }

                        s.regs[2]=uint16_t(selector); s.regs[13]=0x100; s.regs[14]=uint16_t(0xA97|((access&1)<<6));
                        s.regs[23]=0xFFF1; s.privilegeLevel=uint8_t(cpl); s.faultHold=false; s.asynchronousEventPending=false;
                        s.globalTable={0x12000,0xFF,0}; s.localTable={0x14000,0xFF,0x82};

                        for (auto& cache:s.segmentCaches) { cache={0x40000,0xFFFF,0xF3}; }

                        s.segmentCaches[1]={0xF0000,0xFFFF,0xFB};

                        Memory m; put(m,0x40200,selector); put(m,table+0x28,limit); put(m,table+0x2A,0x5678);
                        put(m,table+0x2C,(access<<8)|0x12); put(m,table+0x2E,0xBEEF); const auto before=m.bytes;
                        const unsigned type=access&15; const bool segment=access&16;
                        const bool visible=std::max(cpl,rpl)<=((access>>5)&3) || (segment && (type&12)==12);
                        bool valid=false;

                        if (context==0) { valid=segment || (type>=1 && type<=5); }
                        else if (context==1) { valid=segment && (!(type&8) || (type&2)); }
                        else if (context==2) { valid=segment || (type>=1 && type<=3); }
                        else { valid=segment && !(type&8) && (type&2); }

                        valid=valid && visible;
                        const unsigned opcode=context==0?2:context==2?3:0;
                        const unsigned extension=context==1?4:context==3?5:0;
                        std::vector<uint8_t> bytes={0x0F,uint8_t(opcode),uint8_t((mem?6:0xC2)|(extension<<3))};

                        if (mem) { bytes.push_back(0); bytes.push_back(2); }

                        ExecutionUnit cpu(m,model); cpu.start(s,decode(bytes,s)); const auto result=cpu.run();
                        const auto label="query="+std::to_string(context)+" cpl="+std::to_string(cpl)+" sel="+hex(selector,4)+" ar="+hex(access,2)+" mem="+std::to_string(mem);

                        check(result.stop==Stop::Completed,label+": "+result.reason);

                        auto expected=s.regs; expected[13]=uint16_t(0x100+bytes.size());
                        expected[14]=uint16_t((*s.regs[14]&~0x40)|(valid?0x40:0));

                        if (valid && (context==0 || context==2)) { expected[0]=uint16_t(context==0?access<<8:limit); }

                        for (unsigned reg=0;reg<16;++reg) { check(cpu.state().regs[reg]==expected[reg],label+" register "+std::to_string(reg)); }

                        check(m.bytes==before && !m.pending(),label+" descriptor mutation or undrained reply");
                        check(cpu.state().segmentCaches==s.segmentCaches && cpu.state().privilegeLevel==s.privilegeLevel,label+" architectural cache/CPL change");

                        ++descriptorCases;
                    }
                }
            }
        }
    }

    for (unsigned opcode:{0u,2u,3u}) {
        for (unsigned extension=opcode?0:4;extension<=(opcode?0:5);++extension) {
            for (unsigned selector:{0u,1u,2u,3u,0x28u,0x2Bu,0x2Cu,0x2Fu,0xFFF8u,0xFFFCu}) {
                for (bool mem:{false,true}) {
                    State s;

                    for (unsigned reg=0;reg<16;++reg) { s.regs[reg]=0x1234; }

                    s.regs[2]=uint16_t(selector); s.regs[13]=0x100; s.regs[14]=0xAD7; s.regs[23]=0xFFF1;
                    s.privilegeLevel=0; s.faultHold=false; s.asynchronousEventPending=false;
                    s.globalTable={0x12000,0x27,0}; s.localTable={0x14000,0x27,0x82};

                    for (auto& cache:s.segmentCaches) { cache={0x40000,0xFFFF,0xF3}; }

                    Memory m; put(m,0x40200,selector); put(m,0x12004,0xF312); const auto before=m.bytes;
                    std::vector<uint8_t> bytes={0x0F,uint8_t(opcode),uint8_t((mem?6:0xC2)|(extension<<3))};

                    if (mem) { bytes.push_back(0); bytes.push_back(2); }

                    ExecutionUnit cpu(m,model); cpu.start(s,decode(bytes,s)); const auto result=cpu.run();

                    check(result.stop==Stop::Completed,result.reason);
                    check(cpu.state().regs[0]==s.regs[0] && cpu.state().regs[2]==s.regs[2] && cpu.state().regs[14]==0xA97,"invalid query changed result/flags");

                    const bool firstRead = selector < 4;

                    check(m.bytes==before && !m.pending() && m.requests.size()==unsigned(mem)+unsigned(firstRead),
                          "rejected query bus request count");

                    if (firstRead) {
                        check(m.requests.back().address==0x12004 && !m.requests.back().write,
                              "null GDT query did not issue exactly the access-word read");
                    }

                    ++rejectedSelectors;
                }
            }
        }
    }

    std::cout<<"{\"descriptor_query_cases\":"<<descriptorCases<<",\"null_and_table_limit_queries\":"<<rejectedSelectors<<"}\n";
}
