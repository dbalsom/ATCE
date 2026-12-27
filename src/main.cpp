// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <io.h>
#include <windows.h>
#endif

#include <SDL3/SDL.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_main.h>
#include <SDL3_mixer/SDL_mixer.h>

#include "Blip_Buffer.h"

#include <imgui/backends/imgui_impl_sdl3.h>
#include <imgui/backends/imgui_impl_sdlrenderer3.h>
#include <imgui/imgui.h>

#include "CLI11.hpp"
#include "AboutLogo.inc"
#include "benchmark.h"
#include "atce.h"

#include "gui/CpuStatusWindow.h"
#include "gui/CycleLogWindow.h"
#include "gui/DebuggerManager.h"
#include "gui/DebuggerWindow.h"
#include "gui/DisassemblyWindow.h"
#include "gui/DisplayDebugWindow.h"
#include "gui/FloppyDrop.h"
#include "gui/DmacStatusWindow.h"
#include "gui/MemoryViewerWindow.h"
#include "gui/PicStatusWindow.h"
#include "gui/PostCardWindow.h"
#include "gui/SerialStatusWindow.h"
#include "gui/StackViewerWindow.h"
#include "gui/VideoCardStatusWindow.h"
#include "gui/imgui_memory_editor.h"

#include "core/Machine.h"

#include "frontend/EmulationClock.h"
#include "frontend/TestRunner.h"
#include "frontend/keyboard.h"
#include "gui/InstructionHistoryWindow.h"

// Forward declare the callback we'll register with SDL_ShowOpenFileDialog
static void FileDialogCallback(void* userdata, const char* const* filelist, int filter_index);

// Default window size (TODO: Read from config)
constexpr uint32_t windowStartWidth = 1280;
constexpr uint32_t windowStartHeight = 1024;

bool init_audio(SDL_AudioDeviceID* outAudioDevice, MIX_Mixer** outMixer, SDL_AudioStream** outStream);

struct Config
{
    bool benchmark{false};
    bool off_rails{false};
    std::string config_file;
    std::string cpu_core{"mc286"};
    std::string cpu_model{"286"};
    std::array<std::string, 2> floppy;
    std::string bios{};
    std::string test_path{};
    size_t test_max{0};
    std::string test_mode{"auto"};
    // Expect two-digit hex strings like "00".."FF"
    std::string opcode_start{"00"};
    std::string opcode_end{"FF"};
};

struct FloppyChange {
    uint8_t drive;
    std::optional<std::string> replacement; // No replacement means eject.
};

// Main application context. Holds SDL objects, Machine instance, and UI state.
struct AppContext
{
    explicit AppContext(std::unique_ptr<Machine> startup_machine) : machine(std::move(startup_machine)) {}

    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    SDL_AudioDeviceID audio_device = 0;
    MIX_Mixer* mixer = nullptr;
    SDL_AudioStream* pc_speaker_stream = nullptr;
    SDL_AppResult app_quit = SDL_APP_CONTINUE;
    std::unique_ptr<Machine> machine;
    DebuggerManager dbg_manager;
    std::array<bool, SDL_SCANCODE_COUNT> guest_keys_down{};

    bool mouse_captured = false;
    bool mouse_left = false, mouse_right = false;

    bool running{true};

    // Blip buffer for audio
    Blip_Buffer blip_buf{};
    Blip_Synth<blip_high_quality, 1> blip_synth;
    blip_sample_t samples[BLIP_SAMPLE_COUNT];

    // FPS tracking
    Uint64 counter_frequency{SDL_GetPerformanceFrequency()};
    Uint64 last_counter{0};
    double fps_timer{0.0};
    int frame_count{0};
    float fps{0.0f};
    uint64_t virtual_frame_count{0};
    double virtual_refresh_hz{0.0};

    // Active emulation work and virtual time advanced during the title interval.
    Uint64 utilization_counter_ticks{0};
    uint64_t utilization_cycles{0};

    // Emulated time follows the wall clock, independently of presentation.
    EmulationClock cpu_clock{static_cast<double>(machine->cpuHz()), counter_frequency};
    bool emulation_running{false};
    double audio_rate_ratio{1.0};

    SDL_Texture* display_texture{nullptr};
    bool display_texture_dirty{true};
    uint64_t uploaded_frame{0};
    uint64_t last_video_ticks{0};

    SDL_Texture* about_logo{nullptr}; // Owned by the SDL renderer.
    bool show_about{false};
    bool show_post_card{false};
    bool show_demo{false};
    bool show_io_debug{false};

    // Emulator Debugger flags.
    MemoryEditor mem_editor;
    bool show_memory_viewer{false};
    bool show_vram_viewer{false};
    bool show_stack_viewer{false};
    bool show_instruction_history{false};
    bool show_cpu_viewer{false};
    bool show_video_card_viewer{false};
    bool show_pic_viewer{false};
    bool show_serial_viewer{false};
    bool show_dma_viewer{false};
    bool show_display_debug{false};
    bool cpu_running{true};
    bool show_disassembly{false};

    // CPU timing display
    uint64_t last_cycle_count{0};
    double effective_mhz{0.0};

    // Cycle log UI
    bool show_cycle_log{false};
    bool cycle_log_auto_scroll{true};
    int cycle_log_capacity_ui{10000};
    size_t last_seen_cycle_log_size{0};

    // File dialog pending result handling
    std::mutex file_dialog_mutex;
    std::optional<uint8_t> dialog_drive;
    std::optional<FloppyMount> dialog_result;
    std::string pending_disk_error;
    std::string disk_error_message;
    std::optional<FloppyChange> pending_floppy_change;
    FloppyDrop floppy_drop;

    void captureMouse(bool capture) {
        if (capture == mouse_captured || !machine->getBus()->serial().hasMouse()) {
            return;
        }

        if (!SDL_SetWindowRelativeMouseMode(window, capture)) {
            SDL_Log("Could not change mouse capture: %s", SDL_GetError());
            return;
        }

        mouse_captured = capture;
        auto& io = ImGui::GetIO();

        if (capture) {
            io.ConfigFlags |= ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoMouseCursorChange;
        } else {
            io.ConfigFlags &= ~(ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoMouseCursorChange);
            mouse_left = mouse_right = false;
            machine->getBus()->serial().mouseInput(0, 0, false, false);
        }
    }

    void resetUtilization() {
        utilization_counter_ticks = 0;
        utilization_cycles = 0;
    }

    int utilizationPercent() const {
        if (utilization_cycles == 0) {
            return 0;
        }
        const double execution_seconds = static_cast<double>(utilization_counter_ticks) / counter_frequency;
        const double virtual_seconds = static_cast<double>(utilization_cycles) / machine->cpuHz();
        // Truncate so 100% is reserved for work that reaches or exceeds its budget.
        return static_cast<int>(std::clamp(100.0 * execution_seconds / virtual_seconds, 0.0, 100.0));
    }

    void resetAudio() {
        SDL_ClearAudioStream(pc_speaker_stream);
        blip_buf.clear();
        // Clearing the buffer does not clear the synth's remembered amplitude.
        blip_synth.output(&blip_buf);
        machine->getElapsedPitTicks(true);
        blip_synth.update(0, machine->getBus()->speakerLevel() ? 1 : 0);
        audio_rate_ratio = 1.0;
        SDL_SetAudioStreamFrequencyRatio(pc_speaker_stream, 1.0f);
    }

    void resetMachine() {
        machine->resetMachine();
        machine->run();
        last_cycle_count = machine->cycleCount();
        cpu_clock.reset(SDL_GetPerformanceCounter(), last_cycle_count, machine->isRunning());
        effective_mhz = 0.0;
        resetUtilization();
        display_texture_dirty = true;
        resetAudio();
    }

    void advanceEmulation(const Uint64 now, const double elapsed_seconds) {
        const uint64_t cycles_before = machine->cycleCount();
        const bool is_running = machine->isRunning();
        if (cycles_before < last_cycle_count) {
            // Includes resets made directly from the debugger window.
            cpu_clock.reset(now, cycles_before, is_running);
            resetUtilization();
            display_texture_dirty = true;
            resetAudio();
        }
        if (is_running != emulation_running) {
            resetUtilization();
            resetAudio();
        }

        // Small resampling corrections absorb drift in the audio device clock.
        // Audio buffering should never change how many CPU cycles are due.
        constexpr int bytes_per_second = AUDIO_SAMPLE_RATE * sizeof(int16_t);
        constexpr int max_queued_bytes = bytes_per_second * AUDIO_MAX_LATENCY_MS / 1000;
        int queued_bytes = SDL_GetAudioStreamQueued(pc_speaker_stream);

        if (queued_bytes > max_queued_bytes) {
            SDL_ClearAudioStream(pc_speaker_stream);
            queued_bytes = 0;
        }

        if (is_running && queued_bytes >= 0) {
            constexpr double target_seconds = AUDIO_MAX_LATENCY_MS / 2000.0;
            const double queued_seconds = static_cast<double>(queued_bytes) / bytes_per_second;
            const double desired_ratio = std::clamp(1.0 + 0.1 * (queued_seconds - target_seconds), 0.995, 1.005);
            audio_rate_ratio += (desired_ratio - audio_rate_ratio) * std::min(elapsed_seconds * 4.0, 1.0);

            SDL_SetAudioStreamFrequencyRatio(pc_speaker_stream, static_cast<float>(audio_rate_ratio));
        }

        uint64_t remaining_cycles = cpu_clock.cyclesDue(now, cycles_before, is_running);
        // About 1 ms per slice keeps audio generation granular even after a stall.
        const uint64_t max_slice_cycles = machine->cpuHz() / 1000;

        // Time emulation and audio generation, independently of host presentation.
        const Uint64 emulation_start = SDL_GetPerformanceCounter();
        while (remaining_cycles > 0) {
            const uint64_t slice_cycles = std::min(remaining_cycles, max_slice_cycles);
            machine->runCycles(slice_cycles);
            remaining_cycles -= slice_cycles;

            const auto pit_ticks = machine->getElapsedPitTicks(true);
            blip_buf.end_frame(static_cast<blip_time_t>(pit_ticks));
            int16_t audio_samples[2048];
            for (;;) {
                const int count = blip_buf.read_samples(audio_samples, 2048);
                if (count <= 0) {
                    break;
                }
                const int bytes = count * sizeof(int16_t);
                if (SDL_GetAudioStreamQueued(pc_speaker_stream) + bytes > max_queued_bytes) {
                    // Drop stale audio after a stall or a non-consuming device;
                    // retain recent sound without holding up CPU or UI progress.
                    SDL_ClearAudioStream(pc_speaker_stream);
                }
                SDL_PutAudioStreamData(pc_speaker_stream, audio_samples, bytes);
            }
            if (!machine->isRunning()) {
                cpu_clock.reset(now, machine->cycleCount(), false);
                resetAudio();
                break;
            }
        }
        const Uint64 emulation_end = SDL_GetPerformanceCounter();

        const uint64_t cycles_after = machine->cycleCount();
        if (!machine->isRunning()) {
            // Includes breakpoints reached during this batch; stepping is not sampled.
            resetUtilization();
        }
        else if (cycles_after > cycles_before) {
            utilization_counter_ticks += emulation_end - emulation_start;
            // Actual progress also handles partial batches and capped catch-up budgets.
            utilization_cycles += cycles_after - cycles_before;
        }
        // Pair executed cycles with the SAME interval that produced the budget.
        // No smoothing: missed budgets and genuine slowdowns remain visible.
        effective_mhz =
            elapsed_seconds > 0.0 ? static_cast<double>(cycles_after - cycles_before) / elapsed_seconds / 1e6 : 0.0;
        last_cycle_count = cycles_after;
        emulation_running = machine->isRunning();
    }

    void updateDisplayTexture() {
        const auto& card = machine->getBus()->vga();
        const auto frames = card.frameCount();
        const bool reset = card.ticks() < last_video_ticks;
        last_video_ticks = card.ticks();
        if (!display_texture_dirty && !reset && frames == uploaded_frame) {
            return;
        }

        const auto& frame = card.frontBuffer();
        const int width = static_cast<int>(frame.width);
        const int height = static_cast<int>(frame.height);
        if (display_texture && (display_texture->w != width || display_texture->h != height)) {
            SDL_DestroyTexture(display_texture);
            display_texture = nullptr;
        }
        if (!width || !height) {
            return;
        }
        if (!display_texture) {
            display_texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING,
                                                width, height);
        }
        static_assert(sizeof(Vga::Pixel) == 4);
        display_texture_dirty = !display_texture ||
            !SDL_UpdateTexture(display_texture, nullptr, frame.pixels.data(),
                               width * static_cast<int>(sizeof(Vga::Pixel)));
        if (display_texture_dirty) {
            SDL_Log("%s texture upload failed: %s", card.name(), SDL_GetError());
        } else {
            uploaded_frame = frames;
        }
    }
};

static std::string floppyFilename(const std::filesystem::path& path) {
    const auto name = path.filename().u8string();
    return {name.begin(), name.end()};
}

static void handleFloppyChange(AppContext& app, std::string& error) {
    if (!app.pending_floppy_change) {
        return;
    }

    const auto& [drive, replacement] = *app.pending_floppy_change;
    auto& fdc = *app.machine->getBus()->fdc();
    const auto& image = fdc.diskImage(drive);
    bool save = false;
    if (image.dirty) {
        constexpr auto title = "Unsaved floppy changes";
        if (!ImGui::IsPopupOpen(title)) {
            ImGui::OpenPopup(title);
        }
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, {0.5f, 0.5f});
        if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            return;
        }

        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 32.0f);
        ImGui::Text("Save changes to %s in drive %c: before %s it?", floppyFilename(image.source).c_str(),
                    'A' + drive, replacement ? "replacing" : "ejecting");
        ImGui::PopTextWrapPos();
        ImGui::Separator();
        ImGui::BeginDisabled(image.source.empty());
        save = ImGui::Button("Save", {100, 0});
        ImGui::EndDisabled();
        ImGui::SameLine();
        const bool discard = ImGui::Button("Discard", {100, 0});
        ImGui::SameLine();
        const bool cancel = ImGui::Button("Cancel", {100, 0}) || ImGui::IsKeyPressed(ImGuiKey_Escape);
        ImGui::SetItemDefaultFocus();
        if (save || discard || cancel) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();

        if (cancel) {
            app.pending_floppy_change.reset();
            return;
        }
        if (!save && !discard) {
            return;
        }
    }

    try {
        if (save) {
            app.machine->saveFloppy(drive);
        }
        if (replacement) {
            // Mount validates the new image before releasing the current one.
            app.machine->mountFloppy(drive, pathFromUtf8(*replacement));
            SDL_Log("Loaded floppy image '%s' into drive %c:", replacement->c_str(), 'A' + drive);
        } else {
            fdc.ejectDisk(drive);
        }
    } catch (const std::exception& e) {
        error = e.what();
    }
    app.pending_floppy_change.reset();
}

// SDL failure callback - logs the error and returns failure code.
SDL_AppResult SDL_Fail() {
    SDL_LogError(SDL_LOG_CATEGORY_CUSTOM, "Error %s", SDL_GetError());
    return SDL_APP_FAILURE;
}

#ifdef _WIN32
static void attachParentConsole() {
    // Preserve pipes and redirected files when reconnecting terminal output.
    const auto needs_console = [](FILE* stream)
    {
        const int fd = _fileno(stream);
        return fd < 0 || GetFileType(reinterpret_cast<HANDLE>(_get_osfhandle(fd))) == FILE_TYPE_UNKNOWN;
    };
    const bool connect_stdout = needs_console(stdout);
    const bool connect_stderr = needs_console(stderr);

    // Explorer has no console to attach to. Never allocate a new one.
    if (!AttachConsole(ATTACH_PARENT_PROCESS)) {
        return;
    }

    FILE* stream = nullptr;
    if (connect_stdout) {
        freopen_s(&stream, "CONOUT$", "w", stdout);
    }
    if (connect_stderr) {
        freopen_s(&stream, "CONOUT$", "w", stderr);
    }
}
#endif

// SDL Application Initialization callback. We do all our emulator initialization here.
SDL_AppResult SDL_AppInit(void** appstate, int argc, char* argv[]) {
#ifdef _WIN32
    attachParentConsole();
#endif

    auto cfg = Config{};

    // Run CLI11 to parse command-line arguments
    CLI::App cli_app{std::format("{} v{}", APP_NAME, APP_VERSION)};
    argv = cli_app.ensure_utf8(argv);
    cli_app.add_option("--cpu-core", cfg.cpu_core, "CPU core: mc286");
    cli_app.add_option("--cpu-model", cfg.cpu_model, "CPU model: 286");
    auto* off_rails_option = cli_app.add_flag(
        "--off-rails", cfg.off_rails,
        "Enable the off-rails heuristic: stop after 20 consecutive 00 or FF opcodes (disabled by default)");
    auto* config_option = cli_app.add_option("--config", cfg.config_file, "Read machine settings from a TOML file");
    auto* bios_option = cli_app.add_option("--bios", cfg.bios, "Load a BIOS ROM image (16 to 65536 bytes)");
    auto* floppy0_option =
        cli_app.add_option("--floppy0", cfg.floppy[0], "Mount a raw floppy image in drive A: (write-protected)");
    auto* floppy1_option =
        cli_app.add_option("--floppy1", cfg.floppy[1], "Mount a raw floppy image in drive B: (write-protected)");
    auto* benchmark_option =
        cli_app.add_flag("--benchmark", cfg.benchmark,
                         "Run headless and unthrottled until BIOS bootstrap (INT 19h), then print performance stats");

    // Create a subcommand 'run-tests' with options for test path and an optional max
    auto* run_test = cli_app.add_subcommand("run-tests", "Run SingleStepTests");
    run_test->excludes(benchmark_option);
    run_test->excludes(floppy0_option);
    run_test->excludes(floppy1_option);
    run_test->excludes(bios_option);
    run_test->excludes(config_option);
    run_test->excludes(off_rails_option);
    run_test->add_option("--test-path", cfg.test_path, "Path to 80286 real-mode SingleStepTests")->required();
    run_test->add_option("--test-max", cfg.test_max, "Maximum tests per file (0 = no limit)");
    run_test
        ->add_option("--test-mode", cfg.test_mode,
                     "Validation: architecture (default) or cycles")
        ->check(CLI::IsMember({"auto", "architecture", "cycles"}));
    run_test
        ->add_option(
            "--opcode-start", cfg.opcode_start,
            "Starting opcode prefix as two-digit hex (00..FF), matched against filename prefix e.g. '00.MOO.gz'")
        ->capture_default_str();
    run_test->add_option("--opcode-end", cfg.opcode_end, "Ending opcode prefix as two-digit hex (00..FF)")
        ->capture_default_str();

    // Parse the arguments (this is an expansion of the CLI11_PARSE macro)
    try {
        cli_app.parse(argc, argv);
    }
    catch (const CLI::ParseError& e) {
        return cli_app.exit(e) == 0 ? SDL_APP_SUCCESS : SDL_APP_FAILURE;
    }

    CpuSelection cpu_selection;
    try {
        cpu_selection = parseCpuSelection(cfg.cpu_core, cfg.cpu_model);
    }
    catch (const std::exception& error) {
        std::cerr << "CPU selection: " << error.what() << '\n';
        return SDL_APP_FAILURE;
    }

    // If subcommand was invoked, run tests and exit
    if (*run_test) {
        // Parse and validate two-digit hex opcode range strings
        auto parse_hex_byte = [&](const std::string& s, int& out) -> bool
        {
            if (s.size() != 2) {
                return false;
            }
            if (!std::isxdigit(static_cast<unsigned char>(s[0])) || !std::isxdigit(static_cast<unsigned char>(s[1]))) {
                return false;
            }
            try {
                out = std::stoi(s, nullptr, 16);
            }
            catch (...) {
                return false;
            }
            return out >= 0 && out <= 0xFF;
        };

        int startVal = 0;
        int endVal = 0xFF;
        if (!parse_hex_byte(cfg.opcode_start, startVal)) {
            std::cerr << "Error: --opcode-start must be a two-digit hex value (00..FF)\n";
            return SDL_APP_FAILURE;
        }
        if (!parse_hex_byte(cfg.opcode_end, endVal)) {
            std::cerr << "Error: --opcode-end must be a two-digit hex value (00..FF)\n";
            return SDL_APP_FAILURE;
        }
        if (startVal > endVal) {
            std::cerr << "Error: --opcode-start must be <= --opcode-end\n";
            return SDL_APP_FAILURE;
        }

        TestRunner test_runner(cpu_selection, cfg.test_mode);
        if (!cfg.test_path.empty()) {
            test_runner.addFiles(cfg.test_path, startVal, endVal);
            test_runner.listFiles();
        }
        const bool passed = test_runner.runAllTests(cfg.test_max);
        return passed ? SDL_APP_SUCCESS : SDL_APP_FAILURE;
    }


    std::unique_ptr<Machine> startup_machine;
    try {
        const auto* base_path = SDL_GetBasePath();
        auto settings = loadMachineConfig(pathFromUtf8(cfg.config_file),
                                          pathFromUtf8(base_path ? base_path : ""));
        if (!cfg.bios.empty()) {
            settings.bios = std::filesystem::absolute(pathFromUtf8(cfg.bios));
            settings.bios_even.clear();
            settings.bios_odd.clear();
        }
        for (size_t i = 0; i < cfg.floppy.size(); ++i) {
            if (!cfg.floppy[i].empty()) {
                settings.floppy[i] = std::filesystem::absolute(pathFromUtf8(cfg.floppy[i]));
            }
        }
        if (settings.bios.empty() && settings.bios_even.empty()) {
            throw std::runtime_error("An external AT BIOS is required. Use --bios FILE or configure bios.even and bios.odd.");
        }
        startup_machine = std::make_unique<Machine>(cpu_selection, std::move(settings));
        startup_machine->setOffRailsDetection(cfg.off_rails);
    } catch (const std::exception& error) {
        std::cerr << "Machine configuration: " << error.what() << '\n';
        return SDL_APP_FAILURE;
    }
    if (cfg.benchmark) { return runBenchmark(*startup_machine); }

    // Initialize SDL with the services we need specified in flags. We want to use Video and Audio.
    if (not SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
        return SDL_Fail();
    }

    // Create our main window. We want it to be resizable and high-DPI aware.
    SDL_Window* window = SDL_CreateWindow("ATCE", windowStartWidth, windowStartHeight,
                                          SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);

    if (not window) {
        return SDL_Fail();
    }

    // If we want to show graphics, we need a renderer, so create one now.
    SDL_Renderer* renderer = SDL_CreateRenderer(window, nullptr);
    if (not renderer) {
        return SDL_Fail();
    }

    // Limit UI/presentation to 240 Hz; the CPU still follows elapsed wall time.
    SDL_SetHint(SDL_HINT_MAIN_CALLBACK_RATE, "240");
    if (!SDL_SetRenderVSync(renderer, 0)) {
        SDL_Log("Could not disable presentation vsync: %s", SDL_GetError());
    }

    // Initialize ImGui
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard; // Enable Keyboard Controls

    // Initialize ImGui's SDL3 integrations.
    ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer3_Init(renderer);

    // Initialize audio
    SDL_AudioDeviceID audio_device = 0;
    MIX_Mixer* mixer = nullptr;
    SDL_AudioStream* stream = nullptr;
    if (!init_audio(&audio_device, &mixer, &stream)) {
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        return SDL_Fail();
    }

    auto* machine = startup_machine.get();

    // Set up our emulator application context.
    auto* ctx = new AppContext(std::move(startup_machine));
    ctx->window = window;
    ctx->renderer = renderer;
    ctx->audio_device = audio_device;
    ctx->mixer = mixer;
    ctx->pc_speaker_stream = stream;
    const auto& settings = machine->configuration();
    ctx->floppy_drop.init(renderer, settings.floppy_types);

    auto* const logo = SDL_LoadPNG_IO(SDL_IOFromConstMem(atce_logo_png, sizeof(atce_logo_png)), true);
    if (logo) {
        ctx->about_logo = SDL_CreateTextureFromSurface(renderer, logo);
        SDL_DestroySurface(logo);
    }

    if (!ctx->about_logo) {
        SDL_Log("Cannot load the ATCE logo: %s", SDL_GetError());
    }

    // Initialize Blip_Buffer
    ctx->blip_buf.sample_rate(AUDIO_SAMPLE_RATE);
    ctx->blip_buf.bass_freq(200); // 200Hz high-pass filter to reduce bass rumble
    ctx->blip_buf.clock_rate(static_cast<long>(AtClock::kPitHz));
    ctx->blip_synth.volume(0.25);
    ctx->blip_synth.output(&ctx->blip_buf);

    const blip_eq_t eq(0.0, // 0dB = fairly flat highs
                       8000, // roll off above ~8kHz
                       AUDIO_SAMPLE_RATE);

    ctx->blip_synth.treble_eq(eq);

    // Attach our callback
    ctx->machine->getBus()->setSpeakerCallback(
        [ctx](uint64_t tick, const bool state, const bool enabled)
        {
            // Calculate elapsed ticks
            const auto elapsed_ticks = static_cast<blip_time_t>(ctx->machine->getElapsedPitTicks(false));
            ctx->blip_synth.update(elapsed_ticks, enabled && state ? 1 : 0);
        });

    // Show our new SDL window, and print some debugs about its size and DPI.
    SDL_ShowWindow(window);
    {
        int width, height, bbwidth, bbheight;
        SDL_GetWindowSize(window, &width, &height);
        SDL_GetWindowSizeInPixels(window, &bbwidth, &bbheight);
        SDL_Log("Window size: %ix%i", width, height);
        SDL_Log("Backbuffer size: %ix%i", bbwidth, bbheight);
        if (width != bbwidth) {
            SDL_Log("This is a highdpi environment.");
        }
    }

    // Register our various debug windows with the AppContext's dbgManager
    ctx->dbg_manager.addWindow("Disassembly", std::make_unique<DisassemblyWindow>(machine), &ctx->show_disassembly);
    ctx->dbg_manager.addWindow("Cpu Status", std::make_unique<CpuStatusWindow>(machine), &ctx->show_cpu_viewer);
    ctx->dbg_manager.addWindow("Memory Viewer", std::make_unique<MemoryViewerWindow>(machine),
                               &ctx->show_memory_viewer);
    ctx->dbg_manager.addWindow("VRAM Viewer", std::make_unique<MemoryViewerWindow>(machine, true),
                               &ctx->show_vram_viewer);
    ctx->dbg_manager.addWindow("Stack Viewer", std::make_unique<StackViewerWindow>(machine), &ctx->show_stack_viewer);
    ctx->dbg_manager.addWindow("Cycle Log", std::make_unique<CycleLogWindow>(machine), &ctx->show_cycle_log);
    ctx->dbg_manager.addWindow("Instruction History", std::make_unique<InstructionHistoryWindow>(machine),
                               &ctx->show_instruction_history);
    ctx->dbg_manager.addWindow("Video Card Status", std::make_unique<VideoCardStatusWindow>(machine),
                               &ctx->show_video_card_viewer);
    ctx->dbg_manager.addWindow("PIC Status", std::make_unique<PicStatusWindow>(machine), &ctx->show_pic_viewer);
    ctx->dbg_manager.addWindow("Serial Ports", std::make_unique<SerialStatusWindow>(machine), &ctx->show_serial_viewer);
    ctx->dbg_manager.addWindow("DMA Status", std::make_unique<DmacStatusWindow>(machine), &ctx->show_dma_viewer);
    // Display debug window uses the app's displayTexture pointer
    ctx->dbg_manager.addWindow("Display Debug", std::make_unique<DisplayDebugWindow>(&ctx->display_texture),
                               &ctx->show_display_debug);

    // Initialize cycle log UI capacity from machine state
    ctx->cycle_log_capacity_ui = static_cast<int>(ctx->machine->getCycleLogCapacity());

    // Assign our application state via the pointer passed in.
    *appstate = ctx;

    SDL_Log("Application started successfully!");

    // Start the emulator!
    ctx->machine->run();
    ctx->emulation_running = true;
    ctx->last_counter = SDL_GetPerformanceCounter();
    ctx->last_cycle_count = ctx->machine->cycleCount();
    ctx->cpu_clock.reset(ctx->last_counter, ctx->last_cycle_count, true);

    return SDL_APP_CONTINUE;
}

// SDL's event callback. Handle UI events and pass relevant input to the Machine.
// SDL_AppEvent_func requires a non-const event pointer, even though we only read it.
// ReSharper disable once CppParameterMayBeConstPtrOrRef
SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* event) { // NOLINT(readability-non-const-parameter)
    auto* app = static_cast<AppContext*>(appstate);

    if (event->type >= SDL_EVENT_DROP_FIRST && event->type <= SDL_EVENT_DROP_LAST) {
        if (app->pending_floppy_change) {
            return SDL_APP_CONTINUE;
        }
        if (event->type == SDL_EVENT_DROP_BEGIN && app->mouse_captured) {
            app->captureMouse(false);
        }

        app->floppy_drop.handle(event->drop);
        return SDL_APP_CONTINUE;
    }

    const ImGuiIO& io = ImGui::GetIO();

    if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.button == SDL_BUTTON_MIDDLE &&
        (app->mouse_captured || !io.WantCaptureMouse) && app->machine->getBus()->serial().hasMouse()) {
        app->captureMouse(!app->mouse_captured);
        return SDL_APP_CONTINUE;
    }

    // Keep captured pointer events out of the debugger, including during a drag.
    if (app->mouse_captured) {
        auto& serial = app->machine->getBus()->serial();

        switch (event->type) {
            case SDL_EVENT_MOUSE_MOTION:
                serial.mouseInput(event->motion.xrel, event->motion.yrel, app->mouse_left, app->mouse_right);
                return SDL_APP_CONTINUE;

            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP:
                {
                    const bool down = event->type == SDL_EVENT_MOUSE_BUTTON_DOWN;

                    if (event->button.button == SDL_BUTTON_LEFT) {
                        app->mouse_left = down;
                    }

                    if (event->button.button == SDL_BUTTON_RIGHT) {
                        app->mouse_right = down;
                    }

                    serial.mouseInput(0, 0, app->mouse_left, app->mouse_right);
                    return SDL_APP_CONTINUE;
                }

            case SDL_EVENT_MOUSE_WHEEL:
                return SDL_APP_CONTINUE;

            case SDL_EVENT_KEY_DOWN:
                if (event->key.scancode == SDL_SCANCODE_F12) {
                    app->captureMouse(false);
                    return SDL_APP_CONTINUE;
                }
                break;
        }
    }

    ImGui_ImplSDL3_ProcessEvent(event);
    switch (event->type) {
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            app->captureMouse(false);
            releaseHeldKeys(*app->machine->getBus(), app->guest_keys_down);
            break;

        case SDL_EVENT_KEY_DOWN:
            if (!io.WantCaptureKeyboard && !event->key.repeat) {
                app->guest_keys_down[event->key.scancode] = true;
                app->machine->keyEvent(keyboardKey(event->key.scancode), true);
            }
            break;

        case SDL_EVENT_KEY_UP:
            if (app->guest_keys_down[event->key.scancode]) {
                app->guest_keys_down[event->key.scancode] = false;
                app->machine->keyEvent(keyboardKey(event->key.scancode), false);
            }
            break;

        case SDL_EVENT_QUIT:
            SDL_Log("QUIT event");
            app->running = false;
            break;

        default:
            break;
    }

    return SDL_APP_CONTINUE;
}

// Main SDL loop. This is called repeatedly to run our program - we do our emulation stepping and rendering here.
SDL_AppResult SDL_AppIterate(void* appstate) {
    auto* app = static_cast<AppContext*>(appstate);
    if (!app || !app->machine) {
        return SDL_APP_FAILURE;
    }

    // Get the time delta since last update.
    const Uint64 now = SDL_GetPerformanceCounter();
    const double delta = static_cast<double>(now - app->last_counter) / static_cast<double>(app->counter_frequency);
    app->last_counter = now;

    // Include elapsed time even when this iteration skips rendering.
    app->fps_timer += delta;

    // Advance emulation and see if frames were emitted
    auto* bus = app->machine->getBus();
    const auto virtual_frames_before = bus->vga().frameCount();
    app->advanceEmulation(now, delta);
    if (const auto virtual_frames_after = bus->vga().frameCount();
        virtual_frames_after >= virtual_frames_before) {
        app->virtual_frame_count += virtual_frames_after - virtual_frames_before;
    }

    // Set window title with perf stats
    if (app->fps_timer >= 0.5) {
        // Measure host presentations and completed video frames over the same wall-clock interval.
        app->fps = static_cast<float>(app->frame_count / app->fps_timer);
        app->virtual_refresh_hz = static_cast<double>(app->virtual_frame_count) / app->fps_timer;
        app->frame_count = 0;
        app->virtual_frame_count = 0;
        app->fps_timer = 0.0;

        const int utilization = app->utilizationPercent();
        app->resetUtilization();

        char title[128];
        snprintf(title, sizeof(title), "ATCE — %.1f FPS | CPU %.2f MHz | %s %.1f Hz | %d%%%s", app->fps,
                 app->effective_mhz, bus->vga().name(), app->virtual_refresh_hz, utilization,
                 app->mouse_captured ? " | F12 releases mouse" : "");
        SDL_SetWindowTitle(app->window, title);
    }

    // If nothing to run, we still yield to UI and rendering below
    if (!app->running) {
        return SDL_APP_SUCCESS;
    }

    // Ensure no stale scaling state
    SDL_SetRenderViewport(app->renderer, nullptr);
    SDL_SetRenderClipRect(app->renderer, nullptr);

    // Start a new ImGui frame - SDL integrations first, native NewFrame() second.
    ImGui_ImplSDL3_NewFrame();
    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui::NewFrame();

    // Copy the dialog result before doing file I/O or calling ImGui on the main thread.
    std::optional<FloppyMount> picked;
    std::string disk_error;
    bool file_dialog_open;
    {
        std::lock_guard<std::mutex> lk(app->file_dialog_mutex);
        if (!app->pending_floppy_change) {
            picked = std::exchange(app->dialog_result, std::nullopt);
            disk_error.swap(app->pending_disk_error);
        }
        file_dialog_open = app->dialog_drive.has_value();
    }
    if (!picked && !app->pending_floppy_change) {
        picked = app->floppy_drop.draw(disk_error);
    }
    if (picked) {
        app->pending_floppy_change = FloppyChange{picked->drive, std::move(picked->path)};
    }

    // Draw the main menu bar
    float menu_height = 0.0f;
    if (ImGui::BeginMainMenuBar()) {
        menu_height = ImGui::GetWindowHeight();
        if (ImGui::BeginMenu("Emulator")) {
            if (ImGui::MenuItem("About...")) {
                app->show_about = true; // open modal dialog
            }
            ImGui::Separator();

            if (ImGui::MenuItem("Quit", "Alt+F4")) {
                app->running = false; // signals to stop in next iteration
            }
            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("Machine")) {
            ImGui::MenuItem("POST Card", nullptr, &app->show_post_card);

            if (ImGui::MenuItem("Capture mouse", "Middle click", app->mouse_captured, bus->serial().hasMouse())) {
                app->captureMouse(!app->mouse_captured);
            }

            if (ImGui::BeginMenu("Send")) {
                const auto keyItem = [&](const char* label, std::initializer_list<SDL_Scancode> keys) {
                    if (ImGui::MenuItem(label)) {
                        sendKeyCombination(*app->machine->getBus(), app->guest_keys_down, keys);
                    }
                };
                keyItem("Ctrl+Alt+Esc", {SDL_SCANCODE_LCTRL, SDL_SCANCODE_LALT, SDL_SCANCODE_ESCAPE});
                keyItem("Ctrl+Alt+Del", {SDL_SCANCODE_LCTRL, SDL_SCANCODE_LALT, SDL_SCANCODE_DELETE});
                keyItem("Alt+Tab", {SDL_SCANCODE_LALT, SDL_SCANCODE_TAB});
                keyItem("Ctrl+Esc", {SDL_SCANCODE_LCTRL, SDL_SCANCODE_ESCAPE});
                ImGui::Separator();

                if (ImGui::BeginMenu("More")) {
                    keyItem("Pause", {SDL_SCANCODE_PAUSE});
                    keyItem("Break", {SDL_SCANCODE_LCTRL, SDL_SCANCODE_PAUSE});
                    keyItem("Print Screen", {SDL_SCANCODE_PRINTSCREEN});
                    keyItem("SysRq (Alt+Print Screen)", {SDL_SCANCODE_LALT, SDL_SCANCODE_PRINTSCREEN});
                    ImGui::Separator();
                    keyItem("Alt+Keypad +", {SDL_SCANCODE_LALT, SDL_SCANCODE_KP_PLUS});
                    keyItem("Ctrl+Keypad +", {SDL_SCANCODE_LCTRL, SDL_SCANCODE_KP_PLUS});
                    keyItem("Ctrl+Keypad -", {SDL_SCANCODE_LCTRL, SDL_SCANCODE_KP_MINUS});
                    keyItem("Ctrl+Insert", {SDL_SCANCODE_LCTRL, SDL_SCANCODE_INSERT});
                    ImGui::EndMenu();
                }
                ImGui::EndMenu();
            }

            if (ImGui::MenuItem("Reset Keyboard")) {
                resetGuestKeyboard(*bus, app->guest_keys_down);
            }

            ImGui::Separator();
            if (ImGui::MenuItem("Reboot")) {
                app->resetMachine();
            }
            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("Media")) {
            auto* fdc = bus->fdc();
            for (uint8_t i = 0; i < app->machine->configuration().floppy_types.size(); ++i) {
                const auto type = fdc->driveType(i);
                const auto label = std::format("Drive {}:  {}", char('A' + i), floppyDriveLabel(type));
                if (!ImGui::BeginMenu(label.c_str(), type != FloppyDriveType::None)) { continue; }
                const bool mounted = fdc->hasDisk(i);
                const auto& image = fdc->diskImage(i);
                const auto name = mounted ? floppyFilename(image.source) : "Empty";
                ImGui::TextDisabled("%s%s", name.c_str(), image.dirty ? " (modified)" : "");
                ImGui::Separator();
                if (ImGui::MenuItem("Load floppy image...", nullptr, false, !file_dialog_open)) {
                    static const SDL_DialogFileFilter filter{"Raw floppy images", "img;ima;dsk;bin"};
                    {
                        std::lock_guard<std::mutex> lk(app->file_dialog_mutex);
                        app->dialog_drive = i;
                    }
                    SDL_ShowOpenFileDialog(FileDialogCallback, app, app->window, &filter, 1, nullptr, false);
                }
                if (ImGui::MenuItem("Save floppy image", nullptr, false, image.dirty && !image.source.empty())) {
                    try {
                        app->machine->saveFloppy(i);
                    } catch (const std::exception& e) {
                        disk_error = e.what();
                    }
                }
                if (ImGui::MenuItem("Eject", nullptr, false, mounted && !app->pending_floppy_change)) {
                    app->pending_floppy_change = FloppyChange{i, std::nullopt};
                }
                bool write_protected = fdc->isWriteProtected(i);
                if (ImGui::MenuItem("Write protected", nullptr, &write_protected, fdc->hasDisk(i))) {
                    fdc->setWriteProtected(i, write_protected);
                }
                ImGui::EndMenu();
            }
            ImGui::EndMenu();
        }

        // Debug menu contains development and inspection tools
        if (ImGui::BeginMenu("Debug")) {
            // Add debugger window items managed by DebuggerManager
            app->dbg_manager.drawMenuItems();

            // Dump submenu for quick binary dumps of emulator state
            if (ImGui::BeginMenu("Dump")) {
                if (ImGui::MenuItem("Dump conventional RAM")) {
                    if (app->machine) {
                        const auto ram = app->machine->getBus()->memory().conventionalRamImage();
                        std::ofstream out("memdump.bin", std::ios::binary);
                        out.write(reinterpret_cast<const char*>(ram.data()), static_cast<std::streamsize>(ram.size()));
                        out.close();
                        if (out) { SDL_Log("Dump memory: Wrote %zu bytes to memdump.bin", ram.size()); }
                        else { SDL_Log("Dump memory: Could not write memdump.bin"); }
                    }
                }
                ImGui::EndMenu();
            }
            ImGui::EndMenu();
        }

        ImGui::EndMainMenuBar();
    }

    if (app->show_about) {
        if (ImGui::Begin("About ATCE", &app->show_about,
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
            auto* const logo = app->about_logo;
            if (logo) {
                constexpr float width = 400.0f;
                const float offset = std::max(0.0f, (ImGui::GetContentRegionAvail().x - width) * 0.5f);

                ImGui::Spacing();
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::round(offset));
                ImGui::Image(logo, {width, width * logo->h / logo->w});
                ImGui::Spacing();
            } else {
                ImGui::TextUnformatted("ATCE");
            }

            ImGui::Separator();
            ImGui::Text("Version: %s", APP_VERSION);
            ImGui::Text("Authors:");
            ImGui::BulletText("Daniel Balsom (gloriouscow)");

            ImGui::NewLine();
            ImGui::Text("Contributors");
            ImGui::BulletText("InfoSecDJ - for die photography enabling 80c286 microcode extraction");
            ImGui::BulletText("dreNorteR - for assisting greatly with 80c286 microcode disassembly");

            ImGui::NewLine();
            ImGui::TextWrapped(
                "ATCE emulates an IBM 5170 Personal Computer AT with microcode-level Harris 80C286 CPU emulation. "
                "Written in C++ using SDL3 and ImGui.");
            ImGui::Separator();
            ImGui::Text("CPU: %s", app->machine->getCpuName().c_str());

            ImGui::NewLine();
            if (ImGui::Button("OK", ImVec2(120, 0))) {
                app->show_about = false;
            }
        }
        ImGui::End();
    }

    if (app->show_demo) {
        ImGui::ShowDemoWindow();
    }

    if (app->show_post_card) {
        showPostCardWindow(*app->machine->getBus(), app->show_post_card);
    }

    if (app->show_io_debug) {
        const ImVec2 p = ImGui::GetMousePos();
        const ImGuiIO& io = ImGui::GetIO();
        ImGui::Begin("Input debug", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
        ImGui::Text("ImGui::GetIO: (%.1f, %.1f)", io.MousePos.x, io.MousePos.y);
        ImGui::Text("ImGui::GetMousePos(): (%.1f, %.1f)", p.x, p.y);
        ImGui::Text("WantCaptureMouse: %s", io.WantCaptureMouse ? "true" : "false");
        ImGui::End();
    }

    // Replace resized textures before the display debugger records an ImGui image.
    app->updateDisplayTexture();
    app->dbg_manager.showAll();

    handleFloppyChange(*app, disk_error);
    if (!disk_error.empty()) {
        app->disk_error_message.swap(disk_error);
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Floppy image error: %s", app->disk_error_message.c_str());
        ImGui::OpenPopup("Floppy image error");
    }

    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Floppy image error", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 32.0f);
        ImGui::TextUnformatted(app->disk_error_message.c_str());
        ImGui::PopTextWrapPos();
        ImGui::Separator();
        if (ImGui::Button("OK", ImVec2(120, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::SetItemDefaultFocus();
        ImGui::EndPopup();
    }

    SDL_SetRenderDrawColor(app->renderer, 0, 0, 0, 255);
    SDL_RenderClear(app->renderer);

    ImGui::Render();

    // Keep the guest display and ImGui in the same coordinates on high-DPI displays.
    auto* draw_data = ImGui::GetDrawData();
    SDL_SetRenderScale(app->renderer, draw_data->FramebufferScale.x, draw_data->FramebufferScale.y);
    const SDL_FRect display{0.0f, menu_height, draw_data->DisplaySize.x, draw_data->DisplaySize.y - menu_height};
    if (app->display_texture && display.w > 0 && display.h > 0) {
        if (!SDL_RenderTexture(app->renderer, app->display_texture, nullptr, &display)) {
            SDL_Log("SDL_RenderTexture failed: %s", SDL_GetError());
        }
    }

    ImGui_ImplSDLRenderer3_RenderDrawData(draw_data, app->renderer);
    if (SDL_RenderPresent(app->renderer)) {
        app->frame_count++;
    }

    return app->app_quit;
}

// Called when our SDL app needs to exit. We should clean up all our resources here.
void SDL_AppQuit(void* appstate, SDL_AppResult result) {
    // Command-line modes return from initialization without creating an SDL app.
    if (!appstate) {
        return;
    }
    if (const auto* app = static_cast<AppContext*>(appstate)) {
        if (app->display_texture) {
            SDL_DestroyTexture(app->display_texture);
        }
        SDL_DestroyRenderer(app->renderer);
        SDL_DestroyWindow(app->window);

        SDL_DestroyAudioStream(app->pc_speaker_stream);
        MIX_DestroyMixer(app->mixer);
        SDL_CloseAudioDevice(app->audio_device);

        delete app;
    }

    MIX_Quit();

    SDL_Log("Application quit successfully!");
    SDL_Quit();
}

bool init_audio(SDL_AudioDeviceID* outAudioDevice, MIX_Mixer** outMixer, SDL_AudioStream** outStream) {

    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "512");

    // 1) Init SDL_mixer
    if (!MIX_Init()) {
        SDL_Log("MIX_Init failed: %s", SDL_GetError());
        return false;
    }

    // Desired audio spec
    constexpr auto out_spec = SDL_AudioSpec{
        .format = SDL_AUDIO_S16,
        .channels = 2,
        .freq = AUDIO_SAMPLE_RATE,
    };

    // 2) Init SDL audio
    const SDL_AudioDeviceID audio_device = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &out_spec);
    if (not audio_device) {
        SDL_Log("Failed to open audio device: %s", SDL_GetError());
        MIX_Quit();
        return false;
    }

    // 3) Create a mixer bound to the default playback device.
    MIX_Mixer* mixer = MIX_CreateMixerDevice(audio_device, &out_spec);
    if (!mixer) {
        SDL_Log("MIX_CreateMixerDevice failed: %s", SDL_GetError());
        SDL_CloseAudioDevice(audio_device);
        MIX_Quit();
        return false;
    }

    // SDL converts the mono speaker samples to the device's output format.
    constexpr auto in_spec = SDL_AudioSpec{
        .format = SDL_AUDIO_S16,
        .channels = 1,
        .freq = AUDIO_SAMPLE_RATE,
    };

    // 4) Create an audio stream
    // Create an Audio stream for the PC speaker.
    SDL_AudioStream* stream = SDL_CreateAudioStream(&in_spec, &out_spec);
    if (not stream) {
        SDL_Log("SDL_CreateAudioStream failed: %s", SDL_GetError());
        MIX_DestroyMixer(mixer);
        SDL_CloseAudioDevice(audio_device);
        MIX_Quit();
        return false;
    }

    if (!SDL_BindAudioStream(audio_device, stream) || !SDL_ResumeAudioDevice(audio_device)) {
        SDL_Log("Failed to start PC speaker audio: %s", SDL_GetError());
        SDL_DestroyAudioStream(stream);
        MIX_DestroyMixer(mixer);
        SDL_CloseAudioDevice(audio_device);
        MIX_Quit();
        return false;
    }
    *outAudioDevice = audio_device;
    *outMixer = mixer;
    *outStream = stream;

    SDL_Log("Audio initialized successfully (device %u)", audio_device);
    return true;
}

// Callback invoked by SDL when the open-file dialog completes. It may be called on another thread.
static void FileDialogCallback(void* userdata, const char* const* filelist, int /*filter_index*/) {
    if (!userdata) {
        return;
    }
    auto* app = static_cast<AppContext*>(userdata);
    std::lock_guard<std::mutex> lk(app->file_dialog_mutex);
    if (!filelist) {
        app->pending_disk_error = std::string("The file picker could not be opened.\n\n") + SDL_GetError();
    }
    else if (filelist[0] && app->dialog_drive) {
        app->dialog_result = FloppyMount{*app->dialog_drive, filelist[0]};
    }
    app->dialog_drive.reset();
}
