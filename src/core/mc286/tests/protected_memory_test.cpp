// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
// Verify byte/word memory permissions and expand-up/expand-down segment limits.
#include "ExecutionUnit.h"
#include <iostream>

using namespace marty::mc286;

static void check(bool v,const std::string& s) { if (!v) { throw std::runtime_error(s); } }

static void put(Memory& m,unsigned a,unsigned v) { m.bytes[a]=uint8_t(v); m.bytes[a+1]=uint8_t(v>>8); }

static unsigned get(const Memory& m,unsigned a) { return m.bytes.at(a)|(unsigned(m.bytes.at(a+1))<<8); }

static void descriptor(Memory& m,unsigned a,unsigned base,unsigned ar) {
    put(m,a,0xFFFF); put(m,a+2,base); put(m,a+4,(ar<<8)|(base>>16)); put(m,a+6,0);
}

int main() {
    unsigned allowed=0,gp=0,ss=0;

    Model model; model.trace=false; model.explicitSegmentCaches=true;

    for (unsigned segment:{0u,2u,3u}) {
        for (unsigned access:{0u,0xF1u,0xF3u,0xF5u,0xF7u,0xF9u,0xFBu}) {
            if (segment==2 && access!=0xF3 && access!=0xF7) { continue; }

            for (unsigned limit:{0u,1u,0xFFu,0x7FFFu,0xFFFEu,0xFFFFu}) {
                for (unsigned offset:{0u,1u,2u,0xFEu,0xFFu,0x100u,0x7FFEu,0x7FFFu,0x8000u,0xFFFDu,0xFFFEu,0xFFFFu}) {
                    for (unsigned width:{8u,16u}) {
                        for (bool write:{false,true}) {
                            const bool code=access&8, down=!code && (access&4);
                            const bool permission=(access&0x90)==0x90 && (write ? !code && (access&2) : !code || (access&2));
                            const bool fits=offset+width/8<=0x10000 && (down?offset>limit:offset+width/8-1<=limit);
                            const bool fault=!permission || !fits;

                            State s;

                            for (unsigned r=0;r<16;++r) { s.regs[r]=uint16_t(0x1234+r*0x111); }

                            s.regs[4]=0x4000; s.regs[8]=s.regs[11]=0x23; s.regs[9]=0x0B; s.regs[10]=0x13;
                            s.regs[13]=0x100; s.regs[14]=0x202; s.regs[23]=0xFFF1; s.privilegeLevel=3;
                            s.asynchronousEventPending=false; s.faultHold=false; s.stackRecoveryEligible=false;

                            for (auto& c:s.segmentCaches) { c={0x40000,0xFFFF,0xF3}; }

                            s.segmentCaches[1]={0xF0000,0xFFFF,0xFB};
                            s.segmentCaches[segment].limit=uint16_t(limit); s.segmentCaches[segment].access=uint8_t(access);
                            s.globalTable={0x12000,0x1FF,0}; s.interruptTable={0x18000,0x7FF,0}; s.taskState={0x24000,0x2B,0x83};

                            Memory m; descriptor(m,0x12030,0xE0000,0x9B); descriptor(m,0x12038,0x60000,0x93);
                            const unsigned vector=segment==2?12:13, gate=0x18000+vector*8;
                            put(m,gate,0x1234); put(m,gate+2,0x30); put(m,gate+4,0x8600); put(m,gate+6,0);
                            put(m,0x24002,0x6000); put(m,0x24004,0x38);
                            const unsigned target=0x40000+offset; put(m,target,0xA65B);
                            m.read(0x12030,16,0); m.pop(); m.accesses.clear();
                            const std::vector<uint8_t> bytes={uint8_t(segment==0?0x26:segment==2?0x36:0x3E),
                                uint8_t((write?0xA2:0xA0)+(width==16)),uint8_t(offset),uint8_t(offset>>8)};

                            ExecutionUnit cpu(m,model); cpu.start(s,decode(bytes,s)); const auto r=cpu.run();
                            const auto label="segment="+std::to_string(segment)+" ar="+hex(access,2)+" limit="+hex(limit,4)+
                                " offset="+hex(offset,4)+" width="+std::to_string(width)+" write="+std::to_string(write);
                            check(r.stop==Stop::Completed,label+" u"+hex(cpu.microaddress(),3)+": "+r.reason);

                            const auto& a=cpu.state();

                            if (fault) {
                                check(a.regs[13]==0x1234 && a.regs[9]==0x30 && a.privilegeLevel==0 &&
                                    a.regs[4]==0x5FF4 && a.regs[10]==0x38,label+" exception target/stack");
                                check(get(m,0x65FF4)==0 && get(m,0x65FF6)==0x100 && get(m,0x65FF8)==0x0B &&
                                    get(m,0x65FFA)==0x202 && get(m,0x65FFC)==0x4000 && get(m,0x65FFE)==0x13,label+" exception frame");
                                check(get(m,target)==0xA65B,label+" rejected access changed target");

                                for (unsigned reg=0;reg<8;++reg) {
                                    if (reg!=4) { check(a.regs[reg]==s.regs[reg],label+" rejected access changed GPR"); }
                                }

                                for (const auto& request:m.requests) { check(request.address!=target,label+" rejected transfer issued"); }

                                if (segment==2) { ++ss; } else { ++gp; }
                            } else {
                                check(a.regs[13]==0x104 && a.regs[9]==s.regs[9] && a.privilegeLevel==3 &&
                                    a.segmentCaches==s.segmentCaches && a.regs[14]==s.regs[14],label+" ordinary state");
                                const unsigned mask=width==8?0xFF:0xFFFF;

                                check(a.regs[0]==(write?*s.regs[0]:(*s.regs[0]&~mask)|(0xA65B&mask)),label+" read result");
                                check(get(m,target)==(write?(0xA65B&~mask)|(*s.regs[0]&mask):0xA65B),label+" write result");

                                ++allowed;
                            }

                            check(!m.pending(),label+" response not drained");
                        }
                    }
                }
            }
        }
    }

    std::cout<<"{\"allowed_protected_accesses\":"<<allowed<<",\"GP_zero_access_faults\":"<<gp<<",\"SS_zero_access_faults\":"<<ss<<"}\n";
}
