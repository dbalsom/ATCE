// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
// Verify rejected selectors and gates enter the expected fault handlers.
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

int main() {
    unsigned cases=0;

    Model model; model.trace=false; model.explicitSegmentCaches=true;

    for (unsigned old=0;old<4;++old) {
        for (bool inward:{false,true}) {
            if (inward && !old) { continue; }

            const unsigned level=inward?0:old;

            for (unsigned cause=0;cause<15;++cause) {
                if (!old && (cause==0 || cause==5 || cause==8)) { continue; }

                State s;

                for (unsigned r=0;r<16;++r) { s.regs[r]=uint16_t(0x1111+r); }

                s.regs[4]=0x4000; s.regs[9]=uint16_t(0x08|old); s.regs[10]=uint16_t(0x10|old);
                s.regs[13]=0x100; s.regs[14]=0x0202; s.regs[15]=0x28; s.regs[23]=0xFFF1;
                s.privilegeLevel=uint8_t(old); s.asynchronousEventPending=false;
                s.faultHold=false; s.stackRecoveryEligible=false;
                s.globalTable={0x12000,0x1FF,0}; s.taskState={0x24000,0x2B,0x83};
                s.localTable={0x14000,0xFF,0x82};
                s.interruptTable={0x18000,0x7FF,0};

                s.segmentCaches[0]={0x40000,0xFFFF,0xF3};
                s.segmentCaches[1]={0xF0000,0xFFFF,uint8_t(0x9B|(old<<5))};
                s.segmentCaches[2]={0x30000,0xFFFF,uint8_t(0x93|(old<<5))};
                s.segmentCaches[3]={0x40000,0xFFFF,0xF3};

                Memory m;

                for (unsigned n=0;n<0x200;++n) { m.bytes[0x12000+n]=0; }

                const unsigned codeBase=0xE0123, stackBase=0x56789, newSp=0x6000;
                const unsigned vector=cause==3 || cause==7 ? 11 : cause==4 ? 12 : 13;
                const unsigned error=cause>=11 ? 0x40 : cause>=9 ? (cause==9?0xFFF8:0xFFFC) :
                    cause>=5 && cause<=7 ? 0x222 : cause==3 || cause==4 || cause==8 ? 0x40 : 0;
                descriptor(m,0x30,codeBase,0x9A|(level<<5));
                descriptor(m,0x38,stackBase,0x92|(level<<5));
                descriptor(m,0x40,0x50000,0x12|(old<<5)); // Nonpresent writable data.
                const unsigned gate=0x18000+vector*8;
                put(m,gate,0x1234); put(m,gate+2,0x30); put(m,gate+4,0x8600); put(m,gate+6,0);
                put(m,0x24002,newSp); put(m,0x24004,0x38);
                put(m,0x18220,0x9876); put(m,0x18222,0x30);
                put(m,0x18224,cause==5?0x8600:cause==6?0xE000:0x6600); put(m,0x18226,0);
                std::vector<uint8_t> code;

                if (cause==0) { code={0x0F,0x01,0xF0}; }

                if (cause==1) { s.regs[0]=3; code={0x8E,0xD0}; }

                if (cause==2) { code={0xEA,0x34,0x12,3,0}; }

                if (cause==3 || cause==4) { s.regs[0]=uint16_t(0x40|old); code={0x8E,uint8_t(cause==3?0xD8:0xD0)}; }

                if (cause>=5 && cause<=7) { code={0xCD,0x44}; }

                if (cause==8) {
                    code={0xCF}; put(m,0x34000,0x1234); put(m,0x34002,0x40); put(m,0x34004,0x202);
                }

                if (cause==9 || cause==10) { s.regs[0]=uint16_t(error|old); code={0x8E,0xD8}; }

                if (cause==11 || cause==12) {
                    descriptor(m,0x40,0x50000,0x93|(old<<5)); // Present data is not a code target.
                    code={uint8_t(cause==11?0xEA:0x9A),0x34,0x12,uint8_t(0x40|old),0};
                }

                if (cause==13 || cause==14) {
                    descriptor(m,0x40,0x50000,(cause==13?0x99:0x91)|(old<<5));
                    s.regs[0]=uint16_t(0x40|old); code={0x8E,uint8_t(cause==13?0xD8:0xD0)};
                }

                m.read(0x12030,16,0); m.pop(); m.accesses.clear();

                ExecutionUnit cpu(m,model); cpu.start(s,decode(code,s));

                const auto result=cpu.run();
                const auto label="cause="+std::to_string(cause)+" old="+std::to_string(old)+" inward="+std::to_string(inward);

                check(result.stop==Stop::Completed,label+" u"+hex(cpu.microaddress(),3)+": "+result.reason);

                const auto& a=cpu.state();

                check(a.regs[9]==(0x30|level) && a.regs[13]==0x1234 && a.privilegeLevel==level &&
                    a.fetchAddress==codeBase+0x1234,label+" fault target");
                const unsigned sp=(inward?newSp:0x4000)-(inward?12:8), base=inward?stackBase:0x30000;

                check(a.regs[4]==sp && a.regs[10]==(inward?0x38:*s.regs[10]),label+" SS/SP");
                check(get(m,base+sp)==error && get(m,base+sp+2)==0x100 && get(m,base+sp+4)==*s.regs[9] &&
                    get(m,base+sp+6)==*s.regs[14],label+" fault frame");

                if (inward) { check(get(m,base+sp+8)==0x4000 && get(m,base+sp+10)==*s.regs[10],label+" old stack"); }

                for (unsigned r=0;r<8;++r) {
                    if (r!=4) { check(a.regs[r]==s.regs[r],label+" GPR changed"); }
                }

                check(a.regs[8]==s.regs[8] && a.regs[11]==s.regs[11] && a.segmentCaches[0]==s.segmentCaches[0] &&
                    a.segmentCaches[3]==s.segmentCaches[3] && a.regs[23]==s.regs[23] && a.regs[14]==2 && !m.pending(),label+" other state flags="+hex(a.regs[14].value_or(0xFFFF),4)+" ds="+hex(a.regs[11].value_or(0xFFFF),4)+" pending="+std::to_string(m.pending()));
                ++cases;
            }
        }
    }

    std::cout<<"{\"protected_selector_gate_faults\":"<<cases<<"}\n";
}
