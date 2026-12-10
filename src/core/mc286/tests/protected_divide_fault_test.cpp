// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
// Verify signed and unsigned divide faults preserve operands and push #DE frames.
#include "ExecutionUnit.h"
#include <iostream>

using namespace marty::mc286;

static void check(bool v,const std::string& s) { if (!v) { throw std::runtime_error(s); } }

static void put(Memory& m,unsigned a,unsigned v) { m.bytes[a]=uint8_t(v); m.bytes[a+1]=uint8_t(v>>8); }

static unsigned get(const Memory& m,unsigned a) { return m.bytes.at(a)|(unsigned(m.bytes.at(a+1))<<8); }

static void descriptor(Memory& m,unsigned a,unsigned base,unsigned access) {
    put(m,a,0xFFFF); put(m,a+2,base); put(m,a+4,(access<<8)|(base>>16)); put(m,a+6,0);
}

int main() {
    unsigned cases=0;

    Model model; model.trace=false; model.explicitSegmentCaches=true;

    for (unsigned cpl=0;cpl<4;++cpl) {
        for (bool inward:{false,true}) {
            if (inward && !cpl) { continue; }

            for (unsigned width:{8u,16u}) {
                for (bool sign:{false,true}) {
                    for (bool zero:{false,true}) {
                        for (bool mem:{false,true}) {
                            State s;

                            for (unsigned r=0;r<16;++r) { s.regs[r]=uint16_t(0x2345+r*0x111); }

                            const unsigned divisor=zero?0:sign?0xFFFF:1;
                            s.regs[0]=uint16_t(zero?0xA55A:width==8?(sign?0x8000:0x100):0);
                            s.regs[1]=uint16_t(divisor); s.regs[2]=uint16_t(zero?0x1234:sign?0x8000:1);
                            s.regs[4]=0x4000; s.regs[9]=uint16_t(8|cpl); s.regs[10]=uint16_t(16|cpl);
                            s.regs[13]=0x100; s.regs[14]=0x202; s.regs[23]=0xFFF1;
                            s.privilegeLevel=uint8_t(cpl); s.asynchronousEventPending=false; s.faultHold=false;

                            for (auto& cache:s.segmentCaches) { cache={0x40000,0xFFFF,0xF3}; }

                            s.segmentCaches[1]={0xF0000,0xFFFF,uint8_t(0x9B|(cpl<<5))};
                            s.segmentCaches[2]={0x30000,0xFFFF,uint8_t(0x93|(cpl<<5))};
                            s.globalTable={0x12000,0xFF,0}; s.interruptTable={0x18000,0x7FF,0}; s.taskState={0x24000,0x2B,0x83};
                            const unsigned level=inward?0:cpl;

                            Memory m; descriptor(m,0x12030,0xE0000,0x9B|(level<<5)); descriptor(m,0x12038,0x60000,0x93);
                            put(m,0x18000,0x1234); put(m,0x18002,0x30); put(m,0x18004,0x8600); put(m,0x18006,0);
                            put(m,0x24002,0x6000); put(m,0x24004,0x38); put(m,0x40200,divisor);
                            m.byteReadBusWords[0x40200]=uint16_t(divisor);
                            std::vector<uint8_t> bytes={uint8_t(width==8?0xF6:0xF7),uint8_t((mem?6:0xC1)|((sign?7:6)<<3))};

                            if (mem) { bytes.push_back(0); bytes.push_back(2); }

                            ExecutionUnit cpu(m,model); cpu.start(s,decode(bytes,s)); const auto result=cpu.run();
                            const auto label="cpl="+std::to_string(cpl)+" inward="+std::to_string(inward)+" width="+std::to_string(width)+
                                " sign="+std::to_string(sign)+" zero="+std::to_string(zero)+" mem="+std::to_string(mem);
                            check(result.stop==Stop::Completed,label+": "+result.reason);

                            const auto& a=cpu.state(); const unsigned sp=inward?0x5FF6:0x3FFA, base=inward?0x60000:0x30000;

                            check(a.regs[13]==0x1234 && a.regs[9]==(0x30|level) && a.regs[4]==sp && a.privilegeLevel==level,label+" handler target/stack");
                            check(get(m,base+sp)==0x100 && get(m,base+sp+2)==*s.regs[9],label+" fault IP/CS");
                            check((get(m,base+sp+4)&~0x8D5)==(*s.regs[14]&~0x8D5),label+" defined saved FLAGS lanes");

                            if (inward) { check(get(m,base+sp+6)==0x4000 && get(m,base+sp+8)==*s.regs[10],label+" old stack"); }

                            for (unsigned r=0;r<8;++r) { if (r!=4) { check(a.regs[r]==s.regs[r],label+" operand register "+std::to_string(r)); } }

                            check(!m.pending() && !a.divideContext,label+" unfinished divider/bus ownership"); ++cases;
                        }
                    }
                }
            }
        }
    }

    std::cout<<"{\"protected_divide_error_frames\":"<<cases<<"}\n";
}
