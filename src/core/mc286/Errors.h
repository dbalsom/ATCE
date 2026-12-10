// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once

#include <stdexcept>

namespace marty::mc286 {

struct Unsupported : std::runtime_error { using std::runtime_error::runtime_error; };
struct Stall : std::runtime_error { using std::runtime_error::runtime_error; };

[[noreturn]] void unsupported(const char* message);
[[noreturn]] void unsupported(const std::string& message);

} // namespace marty::mc286
