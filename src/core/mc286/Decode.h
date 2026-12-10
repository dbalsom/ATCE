// SPDX-License-Identifier: MIT
// Copyright (C) 2026-2027 Daniel Balsom
#pragma once

#include "Iu.h"
#include "State.h"

namespace marty::mc286 {

InstructionQueueEntry decode(const std::vector<uint8_t>& code, const State& initial, const IuPlas& plas = iuPlas());
// Decode operand selections and addressing modes that the PLA outputs do not specify.
void synthesizeInstruction(InstructionQueueEntry& entry, const FormattedInstruction& format);

} // namespace marty::mc286
