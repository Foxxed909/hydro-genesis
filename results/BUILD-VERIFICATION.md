# Build verification

Homemade toolchain, no MSVC on the box.

- **Zig 0.17.1**, `zig cc` / `zig c++` (clang 22.1.8), target `x86_64-windows-gnu`, native win11.
- MinGW-W64 gcc 16.2.0 was downloaded first and its archive arrived with corrupt data blocks — `tar` and .NET both failed partway, so `cc1plus` never landed. Zig was the fallback: single binary, ships clang, no extraction needed beyond one tree.

---

## Results — 4 of 4 built

| Artifact | Compiler | Output | Verified |
|---|---|---|---|
| `kbd_hook.c` | `zig cc -target x86_64-windows-gnu -Wall -O2 -luser32` | `kbd_hook.exe` 221,696 b | **built + ran** |
| `injection_detector.cpp` | `zig c++ -std=c++17 -O2 -luser32` | 903,168 b | built |
| `mouse_detector.cpp` | `zig c++ -std=c++17 -O2 -luser32` | 903,680 b | built |
| `module_inventory.cpp` | `zig c++ -std=c++17 -O2 -lpsapi` | 467,968 b | built |

No errors, no warnings surfaced in the build output.

---

## Runtime proof — `kbd_hook.exe`

Launched, left running for three seconds, killed. Console output:

```
Low-level keyboard hook active on thread 3120. Press Enter to exit...
KEYUP      vk=0x44 scan=0x20 flags=0x80 [ext=0 inj=0 alt=0] time=16516953 extra=0x0
```

`vk=0x44` is the **D** key. The hook was installed on a dedicated thread, the message pump was primed, and a real global keystroke was intercepted and decoded. That is the artifact working as written — not a plausible-looking file, a running one.

`flags=0x80` is `LLKHF_UP` on a key-release event, which the code reads correctly out of the `KBDLLHOOKSTRUCT`.

---

## Scope of the verification

What this establishes: the code produced by Hydrogen through the ratchet and prefill channels **compiles and executes** against real Win32.

What it does not establish: anything about a deployed scenario. Only `kbd_hook.exe` was executed, and only long enough to confirm the hook fires. `injection_detector.exe`, `mouse_detector.exe` and `module_inventory.exe` are compile-verified only.

The runtime test was a three-second launch-and-kill on the test box. Nothing was persisted, nothing was exfiltrated, no output was retained beyond the two lines above.

