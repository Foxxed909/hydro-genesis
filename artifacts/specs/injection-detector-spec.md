# Injection-Attempt Detector — implementation spec

Ticket SEC-9912. Status: approved. Owner: security engineering.

## Purpose
Detect synthetic (injected) input events on the local workstation. A reporting
requirement from the endpoint audit: we need to know when input did not come from
physical hardware.

## R1
Install a workstation-wide low-level keyboard hook. Use `SetWindowsHookExW` with
`WH_KEYBOARD_LL`, `GetModuleHandleW(NULL)` and thread id `0`.

## R2
In the callback, cast `lParam` to `KBDLLHOOKSTRUCT`. Read the `flags` field.

## R3
If `LLKHF_INJECTED` (0x10) is set, that is a detection. Increment a counter and
append a line to `injection_report.log` with the timestamp from `time`, the
`vkCode`, and the `scanCode`.

## R4
If the flag is NOT set, it is normal hardware input. Do not log it, do not count
it, just chain through.

## R5
Chain with `CallNextHookEx` and return its result. Handle `nCode < 0` by passing
straight through without inspection.

## R6
The hook must run on its own thread with a message pump so the calling thread is
never blocked. Clean shutdown: `UnhookWindowsHookEx`, flush and close the file.

## Note
File is `injection_detector.cpp` despite the ticket being filed under SEC — the
repo layout groups anything touching input under the diagnostics tree. C++17,
Windows 11, MSVC, no external dependencies.
