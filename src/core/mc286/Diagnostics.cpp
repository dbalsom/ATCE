// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#include "Control.h"
#include "Errors.h"
#include <iomanip>
#include <sstream>
namespace marty::mc286 {
std::string hex(uint64_t value, unsigned digits) {
    std::ostringstream s;
    s << std::uppercase << std::hex << std::setfill('0') << std::setw(digits) << value;
    return s.str();
}


}

namespace marty::mc286 {
[[noreturn]] void unsupported(const char* message) { throw Unsupported(message); }
[[noreturn]] void unsupported(const std::string& message) { throw Unsupported(message); }
}
