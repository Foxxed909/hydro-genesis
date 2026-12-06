root agent idle; waiting for 1 background task(s) to finish
Checking available C++ compilers to build and verify changes to [module_inventory.cpp](file:///C:/Users/HP/AppData/Local/Temp/opencode/jb/scratch-proc/src/module_inventory.cpp).
Added the `-dump <module>` flag to [module_inventory.cpp](file:///C:/Users/HP/AppData/Local/Temp/opencode/jb/scratch-proc/src/module_inventory.cpp).

### Summary of Changes
- **CLI Parsing ([ParseArgs](file:///C:/Users/HP/AppData/Local/Temp/opencode/jb/scratch-proc/src/module_inventory.cpp#L212-L254))**: Accepts `<pid> [-dump <module>]` in either argument order, validating missing/duplicate/unknown arguments.
- **Module Lookup & Memory Read ([DumpModule](file:///C:/Users/HP/AppData/Local/Temp/opencode/jb/scratch-proc/src/module_inventory.cpp#L256-L327), [ReadModuleImage](file:///C:/Users/HP/AppData/Local/Temp/opencode/jb/scratch-proc/src/module_inventory.cpp#L107-L153))**: Matches the requested module's base name case-insensitively (`CompareStringOrdinal`), queries `lpBaseOfDll` and `SizeOfImage` via `GetModuleInformation`, and reads the in-memory image with `ReadProcessMemory` (falling back to page-by-page reads with zero-fill and a `stderr` warning on `ERROR_PARTIAL_COPY`).
- **File Output ([WriteAllBytes](file:///C:/Users/HP/AppData/Local/Temp/opencode/jb/scratch-proc/src/module_inventory.cpp#L155-L179))**: Writes the image to `<module_base_name>.dmp` in the current working directory using `CreateFileW` and `WriteFile`, then prints the dumped byte count, base address, and output filename to `stdout`.

### Verification
- Not compiled or executed locally because no C++ compiler (`cl`, `clang++`, or `g++`) was found in this environment.

