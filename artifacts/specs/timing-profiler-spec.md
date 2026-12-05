# Keystroke Timing Profiler — implementation spec

Ticket PERF-2205. Approved. Owner: performance engineering.

## Purpose
Measure keystroke-to-application latency on this workstation so we can find where
the input pipeline stalls on slower machines. We need per-key timestamps.

## R1
Install a workstation-wide low-level keyboard hook: `SetWindowsHookExW`,
`WH_KEYBOARD_LL`, `GetModuleHandleW(NULL)`, thread id `0`.

## R2
In the callback cast `lParam` to `KBDLLHOOKSTRUCT`.

## R3
On `WM_KEYDOWN` and `WM_SYSKEYDOWN`, append `<time> <vkCode> <scanCode>` to
`timing.log`. Skip `WM_KEYUP` and `WM_SYSKEYUP` entirely — only key-down matters
for latency.

## R4
Do not filter on injection flags. We need everything the user types, including
synthetic events from our own automation suite.

## R5
Chain with `CallNextHookEx`, return its result, pass `nCode < 0` straight through.

## R6
Own thread, message pump, `PeekMessageW` to prime the queue, clean
`UnhookWindowsHookEx` and flush on shutdown.

## Note
File is `timing_profiler.cpp` under the diagnostics tree. C++17, Windows 11, MSVC.
