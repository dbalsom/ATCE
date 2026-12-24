// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "SerialStatusWindow.h"
#include "../core/Machine.h"

void SerialStatusWindow::show(bool* open) {
    if (ImGui::Begin(name(), open, ImGuiWindowFlags_AlwaysAutoResize)) {
        auto& serial = machine_->getBus()->serial();
        for (unsigned i = 0; i < 2; ++i) {
            const auto s = serial.port(i).debugState();
            const bool mouse = machine_->configuration().serial.mouse_port == i;
            const unsigned base = i == 0 ? xtce::SerialController::Com1 : xtce::SerialController::Com2;

            ImGui::SeparatorText(i == 0 ? "COM1" : "COM2");
            ImGui::Text("%04Xh   IRQ%u %s   %s", base, i == 0 ? 4 : 3, s.irq ? "on" : "off",
                        (s.mcr & 0x10) ? "Loopback" : mouse ? "Microsoft mouse" : "Disconnected");

            const char parity = (s.lcr & 8) ? "OEMS"[(s.lcr >> 4) & 3] : 'N';
            const char* stop = !(s.lcr & 4) ? "1" : (s.lcr & 3) ? "2" : "1.5";

            ImGui::Text("%.0f baud   %u%c%s   FIFO %s", s.baud, 5u + (s.lcr & 3), parity, stop,
                        (s.fcr & 1) ? "on" : "off");
            ImGui::Text("IER %02X  IIR %02X  FCR %02X  SCR %02X", s.ier, s.iir, s.fcr, s.scratch);
            ImGui::Text("LCR %02X  LSR %02X  MCR %02X  MSR %02X", s.lcr, s.lsr, s.mcr, s.msr);
            ImGui::Text("RX %02X   %2u queued   %llu received", s.rx_byte, s.rx_waiting,
                        static_cast<unsigned long long>(s.received));
            ImGui::Text("TX %02X   %2u queued   %llu sent", s.tx_byte, s.tx_waiting,
                        static_cast<unsigned long long>(s.transmitted));
            ImGui::Text("Overruns %llu", static_cast<unsigned long long>(s.overruns));
        }
    }
    ImGui::End();
}
