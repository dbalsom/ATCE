// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "PostCardWindow.h"
#include "AwardPostCodes.h"
#include "Ibm5170PostCodes.h"
#include "../core/Bus.h"
#include <imgui/imgui.h>
#include <algorithm>
#include <array>
#include <format>
#include <span>

namespace {

struct PostCodeTable {
    uint32_t bios_crc32;
    const char* title;
    std::span<const char* const> checkpoints;
};

constexpr PostCodeTable postCodeTables[] = {
    {0x92ab64ac, "IBM 5170 - 10 Jan 1984", ibm5170::checkpoints1984},
    {0x3154c2a2, "IBM 5170 - 10 Jun 1985", ibm5170::checkpoints1985},
    {0x1823b533, "IBM 5170 - 15 Nov 1985 (variation 1)", ibm5170::checkpoints1985},
    {0x674426be, "IBM 5170 - 15 Nov 1985 (variation 2)", ibm5170::checkpoints1985},
    {0xad9915e2, "Award 3.03GS", award::checkpoints303gs},
};

const PostCodeTable* findPostCodeTable(const std::optional<uint32_t> bios_crc32) {
    for (const auto& table : postCodeTables) {
        if (bios_crc32 == table.bios_crc32) {
            return &table;
        }
    }
    return nullptr;
}

// Each digit uses the 12-by-20 grid and beveled bars from the public-domain SVG:
// https://commons.wikimedia.org/wiki/File:7-segment.svg
void drawSevenSegmentDigit(ImDrawList& draw, ImVec2 origin, float scale, uint8_t mask) {
    struct Segment {
        ImVec2 center;
        bool vertical;
    };
    static constexpr Segment segments[] = {
        {{6, 2}, false}, {{10, 6}, true}, {{10, 14}, true}, {{6, 18}, false},
        {{2, 14}, true}, {{2, 6}, true}, {{6, 10}, false},
    };
    // Leave a narrow gap at each joint so adjacent lit bars remain distinct.
    static constexpr ImVec2 bar[] = {{-3.8f, 0}, {-2.9f, -0.9f}, {2.9f, -0.9f},
                                     {3.8f, 0}, {2.9f, 0.9f}, {-2.9f, 0.9f}};
    for (size_t segment = 0; segment < std::size(segments); ++segment) {
        const auto& [center, vertical] = segments[segment];
        std::array<ImVec2, std::size(bar)> points;
        for (size_t i = 0; i < points.size(); ++i) {
            const auto& p = bar[i];
            const float x = center.x + (vertical ? -p.y : p.x);
            const float y = center.y + (vertical ? p.x : p.y);
            points[i] = {origin.x + x * scale, origin.y + y * scale};
        }

        const bool lit = (mask & (1u << segment)) != 0;
        if (lit) {
            draw.AddPolyline(points.data(), points.size(), ImGui::GetColorU32(IM_COL32(255, 48, 12, 38)),
                             scale * 0.75f, ImDrawFlags_Closed);
        }
        const auto color = lit ? IM_COL32(255, 76, 48, 255) : IM_COL32(52, 28, 28, 255);
        draw.AddConvexPolyFilled(points.data(), points.size(), ImGui::GetColorU32(color));
    }
}

void drawPostDisplay(const std::optional<uint8_t> code) {
    // Bits 0-5 run clockwise from the top bar. Bit 6 lights the middle bar.
    static constexpr uint8_t hexDigits[] = {
        0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, // 0-7
        0x7f, 0x6f, 0x77, 0x7c, 0x39, 0x5e, 0x79, 0x71, // 8, 9, A, b, C, d, E, F
    };
    constexpr uint8_t dash = 0x40;
    constexpr float digitPitch = 14.0f;
    constexpr float pairWidth = digitPitch + 12.0f;
    const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
    const float scale = std::min(ImGui::GetFontSize() * 0.3f, width / (pairWidth + 8.0f));
    const ImVec2 topLeft = ImGui::GetCursorScreenPos();
    const ImVec2 size(width, 28.0f * scale);
    ImGui::Dummy(size);
    if (!ImGui::IsItemVisible()) {
        return;
    }

    auto& draw = *ImGui::GetWindowDrawList();
    const ImVec2 bottomRight(topLeft.x + size.x, topLeft.y + size.y);
    draw.AddRectFilled(topLeft, bottomRight, ImGui::GetColorU32(IM_COL32(19, 15, 17, 255)), scale);
    draw.AddRect(topLeft, bottomRight, ImGui::GetColorU32(IM_COL32(72, 63, 65, 255)), scale);

    ImVec2 origin(topLeft.x + (width - pairWidth * scale) * 0.5f, topLeft.y + 4.0f * scale);
    drawSevenSegmentDigit(draw, origin, scale, code ? hexDigits[*code >> 4] : dash);
    origin.x += digitPitch * scale;
    drawSevenSegmentDigit(draw, origin, scale, code ? hexDigits[*code & 0x0f] : dash);
}

void drawPostCode(const std::optional<uint8_t> code, const std::span<const char* const> checkpoints) {
    drawPostDisplay(code);
    if (!code) {
        ImGui::TextDisabled("Awaiting write");
        return;
    }

    auto caption = std::format("{:02X}", *code);
    if (!checkpoints.empty()) {
        const char* description = *code < checkpoints.size() ? checkpoints[*code] : nullptr;
        caption += ": ";
        caption += description ? description : "Unknown checkpoint";
    }

    if (ImGui::SmallButton("Copy")) {
        ImGui::SetClipboardText(caption.c_str());
    }
    ImGui::SameLine();
    ImGui::TextWrapped("%s", caption.c_str());
}
} // namespace

void showPostCardWindow(const Bus& bus, bool& open) {
    ImGui::SetNextWindowSize(ImVec2(420, 0), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("POST Card", &open)) {
        const auto* table = findPostCodeTable(bus.memory().biosCrc32());
        if (table) {
            ImGui::TextDisabled("%s", table->title);
        }

        ImGui::TextUnformatted("Port 80h");
        drawPostCode(bus.postCode(), table ? table->checkpoints : std::span<const char* const>{});
    }
    ImGui::End();
}
