// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
// Verify ARPL register and memory paths, including read-only segments without writes.
#include "ExecutionUnit.h"
#include <iostream>

using namespace marty::mc286;

static void check(bool v,const std::string& s) { if (!v) { throw std::runtime_error(s); } }

static State initial(unsigned flags) {
    State s;

    for (unsigned r=0;r<16;++r) { s.regs[r]=uint16_t(0x1234+r*0x111); }

    s.regs[13]=0x100; s.regs[14]=uint16_t(flags); s.regs[23]=0xFFF1;
    s.privilegeLevel=3; s.asynchronousEventPending=false; s.faultHold=false;

    for (auto& c:s.segmentCaches) { c={0x40000,0xFFFF,0xF3}; }

    s.segmentCaches[1]={0xF0000,0xFFFF,0xFB};
    return s;
}

int main() {
    unsigned registers=0,memory=0,readOnly=0;

    Model model; model.trace=false; model.explicitSegmentCaches=true;

    for (unsigned src=0;src<8;++src) {
        for (unsigned dst=0;dst<8;++dst) {
            for (unsigned sr=0;sr<4;++sr) {
                for (unsigned dr=0;dr<4;++dr) {
                    for (unsigned flags:{0xA97u,0xAD7u}) {
                        auto s=initial(flags); s.regs[src]=uint16_t(0xFFFC|sr); s.regs[dst]=uint16_t(0x1234|dr);
                        const unsigned source=*s.regs[src]&3, dest=*s.regs[dst], adjusted=(dest&3)<source;

                        auto expected=s.regs; expected[dst]=uint16_t(adjusted?(dest&0xFFFC)|source:dest);
                        expected[13]=0x102; expected[14]=uint16_t((flags&~0x40)|(adjusted?0x40:0));

                        Memory m; m.bytes[0]=m.bytes[1]=0; m.read(0,16,0); m.pop(); m.accesses.clear();

                        ExecutionUnit cpu(m,model); cpu.start(s,decode({0x63,uint8_t(0xC0|(src<<3)|dst)},s));
                        const auto r=cpu.run(); check(r.stop==Stop::Completed,r.reason);

                        for (unsigned reg=0;reg<16;++reg) { check(cpu.state().regs[reg]==expected[reg],"register ARPL result/flags/clobber"); }

                        check(m.requests.empty() && !m.pending(),"register ARPL made a memory request"); ++registers;
                    }
                }
            }
        }
    }

    for (unsigned src=0;src<8;++src) {
        for (unsigned sr=0;sr<4;++sr) {
            for (unsigned dr=0;dr<4;++dr) {
                for (unsigned flags:{0xA97u,0xAD7u}) {
                    for (bool ro:{false,true}) {
                        if (ro && dr<sr) { continue; }

                        auto s=initial(flags); s.regs[src]=uint16_t(0xAFFC|sr); s.segmentCaches[3].access=uint8_t(ro?0xF1:0xF3);
                        const bool adjusted=dr<sr; const unsigned dest=0xFFF0|dr, target=0x40200;

                        Memory m; m.bytes[target]=uint8_t(dest); m.bytes[target+1]=uint8_t(dest>>8);

                        ExecutionUnit cpu(m,model); cpu.start(s,decode({0x63,uint8_t((src<<3)|6),0,2},s));
                        const auto r=cpu.run(); check(r.stop==Stop::Completed,r.reason);
                        const auto& a=cpu.state();

                        check(a.regs[13]==0x104 && a.regs[14]==((flags&~0x40)|(adjusted?0x40:0)),"memory ARPL flags/IP");

                        for (unsigned reg=0;reg<13;++reg) { check(a.regs[reg]==s.regs[reg],"memory ARPL register clobber"); }

                        check((m.bytes.at(target)|(unsigned(m.bytes.at(target+1))<<8))==(adjusted?(dest&0xFFFC)|sr:dest),"memory ARPL result");
                        check(m.requests.size()==(adjusted?2u:1u) && !m.requests[0].write && !m.pending(),"ARPL conditional memory write");

                        if (adjusted) { check(m.requests[1].write,"ARPL missing write"); }

                        if (ro) { ++readOnly; } else { ++memory; }
                    }
                }
            }
        }
    }

    std::cout<<"{\"register_arpl\":"<<registers<<",\"memory_arpl\":"<<memory<<",\"read_only_no_adjust\":"<<readOnly<<"}\n";
}
