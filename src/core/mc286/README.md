# mc286

This directory contains the Harris 80C286 CPU from the `cpp/mc286` export of Marty Codegen. The `generated/` directory holds the microcode implementation, dispatch, and instruction-unit and protection PLA tables. ATCE builds the core as the `marty_mc286` CMake target.

`GeneratedCpu.h` exposes the clocked CPU. Each `clock(host)` call advances one processor clock and returns the bus phase and transfer state. `clockFast(host)` advances the same CPU without taking the trace snapshot. `XtceAdapter.h` connects the CPU to the motherboard's READY, interrupt acknowledge, lock, halt, memory, and I/O operations. The motherboard supplies the reset ROM mapping and 24-bit address space.

ATCE and the MOO runner use `CalibratedCpu`, which makes the default Harris timing parameters compile-time constants. `GeneratedCpu` uses the same scheduler and accepts a runtime `ClockedSchedule` for experiments.

The `tests` directory includes the standalone CPU fixtures. Enable `XTCE_BUILD_TESTS` at the root to build those alongside the motherboard regressions. [ATCE build and test instructions](../../../README.md)
