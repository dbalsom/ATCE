// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
// Verify protected-mode software INT, privilege faults, and inward gate transitions.
#include "ExecutionUnit.h"
#include <iostream>

using namespace marty::mc286;

static void check(bool value,const std::string& message) {
    if (!value) { throw std::runtime_error(message); }
}

static void put(Memory& m,unsigned a,unsigned v) {
    m.bytes[a]=uint8_t(v); m.bytes[a+1]=uint8_t(v>>8);
}

static unsigned get(const Memory& m,unsigned a) {
    return unsigned(m.bytes.at(a))|(unsigned(m.bytes.at(a+1))<<8);
}

static void descriptor(Memory& m,unsigned selector,unsigned base,unsigned ar) {
    const unsigned a=0x12000+(selector&0xFFF8);
    put(m,a,0xFFFF); put(m,a+2,base); put(m,a+4,(ar<<8)|(base>>16)); put(m,a+6,0);
}

static State seed(unsigned level) {
    State s;

    for (unsigned r=0;r<16;++r) { s.regs[r]=uint16_t(0x1111+r); }

    s.regs[4]=0x4000; s.regs[9]=uint16_t(0x08|level); s.regs[10]=uint16_t(0x10|level);
    s.regs[13]=0x100; s.regs[14]=0x4202; s.regs[15]=0x28; s.regs[23]=0xFFF1;
    s.privilegeLevel=uint8_t(level); s.asynchronousEventPending=false;
    s.faultHold=false; s.stackRecoveryEligible=false;
    s.globalTable={0x12000,0x1FF,0}; s.taskState={0x24000,0x2B,0x83};
    s.interruptTable={0x18000,0x7FF,0};

    s.segmentCaches[0]={0x40000,0xFFFF,0xF3};
    s.segmentCaches[1]={0xF0000,0xFFFF,uint8_t(0x9B|(level<<5))};
    s.segmentCaches[2]={0x30000,0xFFFF,uint8_t(0x93|(level<<5))};
    s.segmentCaches[3]={0x40000,0xFFFF,0xF3};
    return s;
}

int main() {
    unsigned interrupts=0,faults=0,codeFaults=0,inward=0;
    enum Cause { SoftwareInt, ClearIf, Halt, Input, Output, CodeLimit, SetIf };
    const std::vector<std::vector<uint8_t>> codes={
        {0xCD,0x40}, {0xFA}, {0xF4}, {0xE4,0x64}, {0xE6,0x64},
        {0xE9,0xFD,0x00}, // Near JMP from 0100 to 0200, beyond the old CS limit.
        {0xFB}
    };

    Model model; model.trace=false; model.explicitSegmentCaches=true;

    for (unsigned oldLevel=0;oldLevel<4;++oldLevel) {
        for (unsigned newLevel=0;newLevel<=oldLevel;++newLevel) {
            for (bool conforming:{false,true}) {
                for (bool trap:{false,true}) {
                    for (unsigned cause=0;cause<codes.size();++cause) {
                        if (cause!=SoftwareInt && cause!=CodeLimit && oldLevel==0) { continue; }

                        auto s=seed(oldLevel); Memory m;

                        if (cause==CodeLimit) { s.segmentCaches[1].limit=0x120; }

                        if (cause==SetIf) { s.regs[14]=uint16_t(*s.regs[14]&~0x200); }

                        const unsigned codeBase=0xE0123, stackBase=0x56789, newSp=0x6000+newLevel*0x100;
                        const unsigned vector=cause?13:0x40;
                        const bool change=!conforming && newLevel<oldLevel;
                        const unsigned level=change?newLevel:oldLevel;
                        descriptor(m,0x30,codeBase,(conforming?0x9E:0x9A)|(newLevel<<5));
                        descriptor(m,0x38,stackBase,0x92|(newLevel<<5));
                        const unsigned gate=0x18000+vector*8;
                        put(m,gate,0x1234); put(m,gate+2,0x33);
                        put(m,gate+4,(cause?0x8600:0xE600)|(trap?0x100:0)); put(m,gate+6,0);
                        put(m,0x24002+newLevel*4,newSp); put(m,0x24004+newLevel*4,0x38|newLevel);

                        // Declare a completed preceding bus transfer; BC02
                        // must not turn the default unknown handshake into idle.
                        m.read(0x12030,16,0); m.pop(); m.accesses.clear();

                        ExecutionUnit cpu(m,model); cpu.start(s,decode(codes[cause],s));

                        const auto result=cpu.run();

                        check(result.stop==Stop::Completed,"cause="+std::to_string(cause)+" interrupt u"+hex(cpu.microaddress(),3)+": "+result.reason);

                        const auto& a=cpu.state();

                        check(a.regs[9]==(0x30|level) && a.regs[13]==0x1234 && a.privilegeLevel==level &&
                            a.fetchAddress==codeBase+0x1234,"interrupt CS/IP/CPL/fetch");
                        check(a.segmentCaches[1]==SegmentCache{codeBase,0xFFFF,uint8_t((conforming?0x9F:0x9B)|(newLevel<<5))},"interrupt code cache");

                        const unsigned frameBytes=6+(cause?2:0)+(change?4:0);
                        const unsigned sp=(change?newSp:0x4000)-frameBytes, base=change?stackBase:0x30000;

                        check(a.regs[4]==sp && a.regs[10]==(change?0x38|level:*s.regs[10]),"interrupt SS/SP");

                        const unsigned frame=base+sp+(cause?2:0);

                        if (cause) { check(get(m,base+sp)==0,"privilege fault error code"); }

                        check(get(m,frame)==(cause?0x100:0x102) && get(m,frame+2)==*s.regs[9] &&
                            get(m,frame+4)==*s.regs[14],"interrupt saved IP/CS/FLAGS");

                        if (change) {
                            check(a.segmentCaches[2]==SegmentCache{stackBase,0xFFFF,uint8_t(0x93|(newLevel<<5))},"interrupt stack cache");
                            check(get(m,frame+6)==0x4000 && get(m,frame+8)==*s.regs[10],"interrupt saved outer stack");

                            ++inward;
                        } else { check(a.segmentCaches[2]==s.segmentCaches[2],"same-level interrupt changed SS cache"); }

                        const auto expectedFlags=uint16_t(*s.regs[14]&~(0x4100|(trap?0:0x200)));

                        check(a.regs[14]==expectedFlags && a.regs[8]==s.regs[8] && a.regs[11]==s.regs[11] &&
                            a.segmentCaches[0]==s.segmentCaches[0] && a.segmentCaches[3]==s.segmentCaches[3] && !m.pending(),"interrupt FLAGS/data/response state");

                        for (unsigned r=0;r<8;++r) {
                            if (r!=4) { check(a.regs[r]==s.regs[r],"interrupt changed GPR"); }
                        }

                        for (const auto& access:m.accesses) { check(!access.io,"denied I/O emitted device transfer"); }

                        if (cause==CodeLimit) { ++codeFaults; }
                        else if (cause) { ++faults; } else { ++interrupts; }
                    }
                }
            }
        }
    }

    std::cout<<"{\"protected_software_interrupts\":"<<interrupts<<",\"privilege_faults\":"<<faults
        <<",\"code_limit_faults\":"<<codeFaults<<",\"inward_interrupts\":"<<inward<<"}\n";
}
