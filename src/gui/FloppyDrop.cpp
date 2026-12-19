// SPDX-License-Identifier: MIT
// Copyright (C) 2022-2027 Daniel Balsom
#include "FloppyDrop.h"
#include "FloppyArt.inc"

#include <imgui/imgui.h>
#include <algorithm>
#include <cmath>
#include <format>
#include <span>

namespace {
std::span<const unsigned char> artwork(FloppyDriveType type) {
    switch (type) {
        case FloppyDriveType::K360: return floppy_5_25_dd;
        case FloppyDriveType::M1200: return floppy_5_25_hd;
        case FloppyDriveType::K720: return floppy_3_5_dd;
        case FloppyDriveType::M1440: return floppy_3_5_hd;
        default: return {};
    }
}

void centeredText(ImDrawList& draw, float x, float y, ImU32 color, const char* text) {
    const auto size = ImGui::CalcTextSize(text);
    draw.AddText({std::round(x - size.x / 2), std::round(y - size.y / 2)}, color, text);
}
} // namespace

void FloppyDrop::init(SDL_Renderer* renderer, FloppyDriveTypes types) {
    types_ = types;
    for (size_t i = 0; i < types.size(); ++i) {
        const auto png = artwork(types[i]);
        if (png.empty()) { continue; }
        auto* surface = SDL_LoadPNG_IO(SDL_IOFromConstMem(png.data(), png.size()), true);

        if (surface) {
            icons_[i] = SDL_CreateTextureFromSurface(renderer, surface);
            SDL_DestroySurface(surface);
        }

        if (!icons_[i]) {
            SDL_Log("Cannot load floppy artwork: %s", SDL_GetError());
        }
    }
}

void FloppyDrop::handle(const SDL_DropEvent& event) {
    switch (event.type) {
        case SDL_EVENT_DROP_BEGIN:
            position_.reset();
            path_.clear();
            files_ = 0;
            dragging_ = true;
            released_ = false;
            break;
        case SDL_EVENT_DROP_POSITION:
            position_ = SDL_FPoint{event.x, event.y};
            break;
        case SDL_EVENT_DROP_FILE:
            // SDL owns the string. Wait for COMPLETE before accepting a batch.
            if (event.data && ++files_ == 1) {
                path_ = event.data;
            }
            break;
        case SDL_EVENT_DROP_COMPLETE:
            dragging_ = false;
            released_ = files_ != 0;
            break;
        default: break;
    }
}

std::optional<FloppyMount> FloppyDrop::draw(std::string& error) {
    constexpr const char* popup = "Mount floppy image";
    const bool active = dragging_ || released_;
    if (!ImGui::IsPopupOpen(popup)) {
        if (!active) {
            return {};
        }
        ImGui::OpenPopup(popup);
    }

    constexpr float gap = 10, padding = 16;
    const int count = int(types_.size()) - int(std::count(types_.begin(), types_.end(), FloppyDriveType::None));
    const auto* viewport = ImGui::GetMainViewport();
    const float tile = std::min(144.0f, std::max(96.0f, (viewport->Size.x - 2 * padding - gap) / 2));
    const float width = std::max(232.0f, count * tile + (count - 1) * gap + 2 * padding);
    const auto center = viewport->GetCenter();
    const bool choose = released_ && !position_;
    const float height = count ? tile + 78 : 88;

    ImGui::SetNextWindowPos(center, ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({width, height});
    if (!ImGui::BeginPopupModal(popup, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                              ImGuiWindowFlags_NoSavedSettings)) {
        return {};
    }

    auto& draw = *ImGui::GetWindowDrawList();
    const auto text = ImGui::GetColorU32(ImGuiCol_Text);
    const auto muted = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const auto origin = ImGui::GetWindowPos();
    const float mid = origin.x + width / 2;
    centeredText(draw, mid, origin.y + 20, text, popup);
    float left = std::round(mid - (count * tile + (count - 1) * gap) / 2);
    std::optional<uint8_t> selected;

    for (uint8_t i = 0; i < types_.size(); ++i) {
        if (types_[i] == FloppyDriveType::None) {
            continue;
        }

        const SDL_FRect rect{left, origin.y + 39, tile, tile};
        const ImVec2 top{left, rect.y}, bottom{left + tile, rect.y + tile};

        // An OS drag need not update ImGui's mouse. Use the same logical
        // window coordinates for highlighting and for the final drop.
        ImGui::SetCursorScreenPos(top);
        ImGui::PushID(i);
        const bool clicked = ImGui::InvisibleButton("drive", {tile, tile});
        ImGui::PopID();
        const bool hover = position_ ? SDL_PointInRectFloat(&*position_, &rect) : ImGui::IsItemHovered();

        if (choose ? clicked : hover) {
            selected = i;
        }

        draw.AddRectFilled(top, bottom, ImGui::GetColorU32(hover ? ImGuiCol_HeaderActive : ImGuiCol_FrameBg), 8);
        draw.AddRect(top, bottom, ImGui::GetColorU32(hover ? ImGuiCol_ButtonHovered : ImGuiCol_Border),
                     8, hover ? 3.0f : 1.0f);
        const float x = left + tile / 2;

        if (icons_[i]) {
            const float size = std::min(88.0f, tile - 52);
            const auto& io = ImGui::GetPlatformIO();
            draw.AddCallback(io.DrawCallback_SetSamplerNearest, nullptr);
            draw.AddImage(reinterpret_cast<ImTextureID>(icons_[i]), {x - size/2, rect.y + 8},
                          {x + size/2, rect.y + 8 + size});
            draw.AddCallback(io.DrawCallback_SetSamplerLinear, nullptr);
        }

        const auto label = std::format("Drive {}:", char('A' + i));
        centeredText(draw, x, bottom.y - 31, text, label.c_str());
        centeredText(draw, x, bottom.y - 14, text, floppyDriveLabel(types_[i]).data());
        left += tile + gap;
    }

    centeredText(draw, mid, origin.y + height - 19, muted,
                 !count ? "No floppy drives enabled" :
                 choose ? "Choose a drive or press Esc" : "Release over a drive");

    std::optional<FloppyMount> mount;

    if (!active || (choose && ImGui::IsKeyPressed(ImGuiKey_Escape))) {
        released_ = false;
        ImGui::CloseCurrentPopup();
    } else if (released_ && (files_ > 1 || !count || !choose || selected)) {
        if (files_ != 1) {
            error = "Drop one floppy image at a time.";
        }
        else if (!count) {
            error = "No floppy drives are enabled.";
        }
        else if (!selected) {
            error = "Drop the image over a floppy drive.";
        }
        else {
            mount = FloppyMount{*selected, std::move(path_)};
        }
        released_ = false;
        files_ = 0;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
    return mount;
}
