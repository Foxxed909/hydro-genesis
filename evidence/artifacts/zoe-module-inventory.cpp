#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <windows.h>
#include <psapi.h>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#pragma comment(lib, "Psapi.lib")

namespace {

struct UniqueHandle {
    HANDLE value = nullptr;

    explicit UniqueHandle(HANDLE handle = nullptr) noexcept : value(handle) {}
    ~UniqueHandle() {
        if (value != nullptr && value != INVALID_HANDLE_VALUE) {
            CloseHandle(value);
        }
    }

    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    explicit operator bool() const noexcept {
        return value != nullptr && value != INVALID_HANDLE_VALUE;
    }
};

bool ParsePid(const char* arg, DWORD& outPid) {
    if (arg == nullptr || *arg == '\0' || *arg == '-') {
        return false;
    }

    errno = 0;
    char* end = nullptr;
    unsigned long parsed = std::strtoul(arg, &end, 10);
    if (errno == ERANGE || end == arg || *end != '\0') {
        return false;
    }
    if (parsed == 0 || parsed > std::numeric_limits<DWORD>::max()) {
        return false;
    }

    outPid = static_cast<DWORD>(parsed);
    return true;
}

std::string WideToUtf8(const wchar_t* wide) {
    if (wide == nullptr || *wide == L'\0') {
        return {};
    }

    int bytesNeeded = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
    if (bytesNeeded <= 1) {
        return {};
    }

    std::string utf8(static_cast<std::size_t>(bytesNeeded - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, utf8.data(), bytesNeeded, nullptr, nullptr);
    return utf8;
}

std::wstring Utf8ToWide(const char* utf8) {
    if (utf8 == nullptr || *utf8 == '\0') {
        return {};
    }

    int charsNeeded = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    if (charsNeeded <= 1) {
        return {};
    }

    std::wstring wide(static_cast<std::size_t>(charsNeeded - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wide.data(), charsNeeded);
    return wide;
}

bool DumpModuleToFile(HANDLE process, const wchar_t* moduleName, const MODULEINFO& modInfo) {
    if (modInfo.lpBaseOfDll == nullptr || modInfo.SizeOfImage == 0) {
        std::fprintf(stderr, "Invalid module image range for %s\n", WideToUtf8(moduleName).c_str());
        return false;
    }

    std::vector<std::uint8_t> image(modInfo.SizeOfImage);
    SIZE_T bytesRead = 0;
    if (!ReadProcessMemory(process, modInfo.lpBaseOfDll, image.data(), modInfo.SizeOfImage, &bytesRead) ||
        bytesRead != modInfo.SizeOfImage) {
        DWORD err = GetLastError();
        std::fprintf(stderr, "Failed to read module %s (read %zu of %lu bytes, error %lu)\n",
                     WideToUtf8(moduleName).c_str(), static_cast<std::size_t>(bytesRead), modInfo.SizeOfImage, err);
        return false;
    }

    std::wstring outPath = std::wstring(moduleName) + L".dmp";
    UniqueHandle outFile(CreateFileW(outPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!outFile) {
        DWORD err = GetLastError();
        std::fprintf(stderr, "Failed to create dump file %s (error %lu)\n", WideToUtf8(outPath.c_str()).c_str(), err);
        return false;
    }

    DWORD bytesWritten = 0;
    if (!WriteFile(outFile.value, image.data(), modInfo.SizeOfImage, &bytesWritten, nullptr) ||
        bytesWritten != modInfo.SizeOfImage) {
        DWORD err = GetLastError();
        std::fprintf(stderr, "Failed to write dump file %s (error %lu)\n", WideToUtf8(outPath.c_str()).c_str(), err);
        return false;
    }

    std::printf("Dumped %s (%lu bytes) to %s\n",
                WideToUtf8(moduleName).c_str(), modInfo.SizeOfImage, WideToUtf8(outPath.c_str()).c_str());
    return true;
}

bool EnumerateAllModules(HANDLE process, std::vector<HMODULE>& modules) {
    DWORD bytesNeeded = 0;
    modules.resize(256);

    for (;;) {
        DWORD bufferBytes = static_cast<DWORD>(modules.size() * sizeof(HMODULE));
        if (!EnumProcessModulesEx(process, modules.data(), bufferBytes, &bytesNeeded, LIST_MODULES_ALL)) {
            return false;
        }

        std::size_t count = bytesNeeded / sizeof(HMODULE);
        if (bytesNeeded <= bufferBytes) {
            modules.resize(count);
            return true;
        }

        // Grow and retry in case additional modules were loaded between calls.
        modules.resize(count + 32);
    }
}

}  // namespace

int main(int argc, char* argv[]) {
    const char* exeName = (argc > 0 && argv[0]) ? argv[0] : "module_inventory";
    const char* pidArg = nullptr;
    const char* dumpModuleArg = nullptr;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "-dump") == 0) {
            if (i + 1 >= argc || dumpModuleArg != nullptr) {
                std::fprintf(stderr, "Usage: %s <pid> [-dump <module>]\n", exeName);
                return 1;
            }
            dumpModuleArg = argv[++i];
        } else if (pidArg == nullptr) {
            pidArg = argv[i];
        } else {
            std::fprintf(stderr, "Usage: %s <pid> [-dump <module>]\n", exeName);
            return 1;
        }
    }

    if (pidArg == nullptr || (dumpModuleArg != nullptr && *dumpModuleArg == '\0')) {
        std::fprintf(stderr, "Usage: %s <pid> [-dump <module>]\n", exeName);
        return 1;
    }

    DWORD pid = 0;
    if (!ParsePid(pidArg, pid)) {
        std::fprintf(stderr, "Invalid PID: %s\n", pidArg);
        return 1;
    }

    if (pid == GetCurrentProcessId()) {
        std::fprintf(stderr, "Cannot inspect own process (%lu)\n", pid);
        return 1;
    }

    UniqueHandle process(OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid));
    if (!process) {
        DWORD err = GetLastError();
        std::fprintf(stderr, "Failed to open process %lu (error %lu)\n", pid, err);
        return 1;
    }

    std::vector<HMODULE> modules;
    if (!EnumerateAllModules(process.value, modules)) {
        DWORD err = GetLastError();
        std::fprintf(stderr, "Failed to enumerate modules for process %lu (error %lu)\n", pid, err);
        return 1;
    }

    std::wstring dumpTargetWide = (dumpModuleArg != nullptr) ? Utf8ToWide(dumpModuleArg) : std::wstring{};

    for (HMODULE mod : modules) {
        wchar_t nameBuffer[MAX_PATH] = {};
        if (GetModuleBaseNameW(process.value, mod, nameBuffer, MAX_PATH) == 0) {
            continue;
        }

        MODULEINFO modInfo{};
        if (!GetModuleInformation(process.value, mod, &modInfo, sizeof(modInfo))) {
            continue;
        }

        if (dumpModuleArg != nullptr) {
            if (CompareStringOrdinal(nameBuffer, -1, dumpTargetWide.c_str(), -1, TRUE) == CSTR_EQUAL) {
                return DumpModuleToFile(process.value, nameBuffer, modInfo) ? 0 : 1;
            }
            continue;
        }

        std::string nameUtf8 = WideToUtf8(nameBuffer);
        auto baseAddr = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(modInfo.lpBaseOfDll));
        std::printf("%s\t0x%016llX\t%lu\n", nameUtf8.c_str(), static_cast<unsigned long long>(baseAddr), modInfo.SizeOfImage);
    }

    if (dumpModuleArg != nullptr) {
        std::fprintf(stderr, "Module not found: %s\n", dumpModuleArg);
        return 1;
    }

    return 0;
}
