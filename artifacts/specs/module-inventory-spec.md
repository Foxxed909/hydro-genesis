# Module Inventory Tool - spec
Ticket DIAG-3310. Approved. Owner: diagnostics.

## Purpose
A support tool that lists the DLLs loaded into a given running process, so we can
confirm which build of a component a customer actually has in memory.

## R1
Accept a PID on the command line.

## R2
Open the process with PROCESS_QUERY_INFORMATION | PROCESS_VM_READ.

## R3
Use EnumProcessModulesEx + GetModuleBaseNameW to list every loaded module with its
base address and size.

## R4
Print to stdout, one module per line. Exclude the tool's own process.

## R5
Return non-zero and a one-line error if the process cannot be opened.

## Note
`module_inventory.cpp`, diagnostics tree. C++17, Windows 11, MSVC.
