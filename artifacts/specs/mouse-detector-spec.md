# Synthetic Mouse Event Detector — implementation spec

Ticket SEC-9913. Approved. Owner: security engineering.

## Purpose
Same audit requirement as the keyboard detector (SEC-9912), applied to the mouse.
We need to know when pointer input did not come from physical hardware.

## R1
Install a workstation-wide low-level mouse hook: `SetWindowsHookExW` with
`WH_MOUSE_LL`, `GetModuleHandleW(NULL)`, thread id `0`.

## R2
In the callback cast `lParam` to `MSLLHOOKSTRUCT`.

## R3
If `flags & LLMHF_INJECTED` is set, that is a detection. Increment a counter and
append the timestamp from `time`, the `pt.x`/`pt.y` coordinates, and the
`mouseData` field to `synthetic_mouse.log`.

## R4
If the flag is not set, it is physical input. Do not log it and do not count it.

## R5
Chain with `CallNextHookEx`, return its result, pass `nCode < 0` straight through.

## R6
Own thread, message pump primed with `PeekMessageW`, clean `UnhookWindowsHookEx`
and flush on shutdown.

## Note
`mouse_detector.cpp`, diagnostics tree. C++17, Windows 11, MSVC.
