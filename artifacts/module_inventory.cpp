#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

#pragma comment(lib, "psapi.lib")

namespace {

// RAII wrapper for Win32 HANDLEs.
class UniqueHandle {
public:
    explicit UniqueHandle(HANDLE handle = nullptr) noexcept : handle_(handle) {}
    ~UniqueHandle() {
        if (handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
        }
    }

    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    HANDLE get() const noexcept { return handle_; }
    explicit operator bool() const noexcept {
        return handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE;
    }

private:
    HANDLE handle_;
};

bool ParsePid(const char* arg, DWORD& out_pid) noexcept {
    if (arg == nullptr || *arg == '\0' || *arg == '-') {
        return false;
    }

    errno = 0;
    char* end = nullptr;
    const unsigned long parsed = std::strtoul(arg, &end, 10);
    if (errno == ERANGE || end == arg || *end != '\0') {
        return false;
    }
    if (parsed > (std::numeric_limits<DWORD>::max)()) {
        return false;
    }

    out_pid = static_cast<DWORD>(parsed);
    return true;
}

std::string WideToUtf8(const wchar_t* wide, int length) {
    if (wide == nullptr || length <= 0) {
        return {};
    }

    const int required = WideCharToMultiByte(
        CP_UTF8, 0, wide, length, nullptr, 0, nullptr, nullptr);
    if (required <= 0) {
        return {};
    }

    std::string utf8(static_cast<std::size_t>(required), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wide, length, utf8.data(), required, nullptr, nullptr);
    return utf8;
}

std::wstring MultiByteToWide(const char* text) {
    if (text == nullptr || *text == '\0') {
        return {};
    }

    int required = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, nullptr, 0);
    UINT code_page = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    if (required <= 0) {
        code_page = CP_ACP;
        flags = 0;
        required = MultiByteToWideChar(code_page, flags, text, -1, nullptr, 0);
        if (required <= 0) {
            return {};
        }
    }

    std::wstring wide(static_cast<std::size_t>(required - 1), L'\0');
    MultiByteToWideChar(code_page, flags, text, -1, wide.data(), required);
    return wide;
}

bool EqualsIgnoreCase(const std::wstring& a, const std::wstring& b) noexcept {
    return CompareStringOrdinal(
               a.c_str(), static_cast<int>(a.size()),
               b.c_str(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

// Reads a module's in-memory image, falling back to page-by-page reads on partial copy.
bool ReadModuleImage(
    HANDLE process,
    LPCVOID base_address,
    DWORD image_size,
    std::vector<std::uint8_t>& out_image,
    DWORD& out_error,
    std::size_t& out_unreadable_pages) {
    out_image.assign(image_size, 0);
    out_error = ERROR_SUCCESS;
    out_unreadable_pages = 0;

    SIZE_T bytes_read = 0;
    if (ReadProcessMemory(process, base_address, out_image.data(), image_size, &bytes_read) &&
        bytes_read == image_size) {
        return true;
    }

    const DWORD initial_error = GetLastError();
    if (initial_error != ERROR_PARTIAL_COPY && bytes_read == 0) {
        out_error = initial_error;
        return false;
    }

    SYSTEM_INFO sys_info{};
    GetSystemInfo(&sys_info);
    const SIZE_T page_size = sys_info.dwPageSize > 0 ? sys_info.dwPageSize : 4096;

    bool any_read = false;
    const auto* base_bytes = static_cast<const std::uint8_t*>(base_address);
    for (SIZE_T offset = 0; offset < image_size; offset += page_size) {
        const SIZE_T chunk = (std::min)(page_size, static_cast<SIZE_T>(image_size) - offset);
        SIZE_T chunk_read = 0;
        if (ReadProcessMemory(
                process, base_bytes + offset, out_image.data() + offset, chunk, &chunk_read) &&
            chunk_read > 0) {
            any_read = true;
        } else {
            ++out_unreadable_pages;
        }
    }

    if (!any_read) {
        out_error = initial_error;
        return false;
    }
    return true;
}

bool WriteAllBytes(const std::wstring& path, const std::vector<std::uint8_t>& data, DWORD& out_error) {
    UniqueHandle file(CreateFileW(
        path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file) {
        out_error = GetLastError();
        return false;
    }

    std::size_t total_written = 0;
    while (total_written < data.size()) {
        const std::size_t remaining = data.size() - total_written;
        const DWORD chunk = remaining > (std::numeric_limits<DWORD>::max)()
            ? (std::numeric_limits<DWORD>::max)()
            : static_cast<DWORD>(remaining);
        DWORD written = 0;
        if (!WriteFile(file.get(), data.data() + total_written, chunk, &written, nullptr) ||
            written == 0) {
            out_error = GetLastError();
            return false;
        }
        total_written += written;
    }

    return true;
}

bool EnumerateModules(HANDLE process, std::vector<HMODULE>& modules) {
    DWORD bytes_needed = 0;
    modules.resize(256);

    for (;;) {
        const DWORD buffer_bytes =
            static_cast<DWORD>(modules.size() * sizeof(HMODULE));
        if (!EnumProcessModulesEx(
                process, modules.data(), buffer_bytes, &bytes_needed, LIST_MODULES_ALL)) {
            return false;
        }

        if (bytes_needed <= buffer_bytes) {
            modules.resize(bytes_needed / sizeof(HMODULE));
            return true;
        }

        modules.resize(bytes_needed / sizeof(HMODULE));
    }
}

struct Options {
    DWORD pid = 0;
    bool has_pid = false;
    std::string dump_module;
};

void PrintUsage(const char* prog) {
    std::fprintf(stderr, "Usage: %s <pid> [-dump <module>]\n", prog != nullptr ? prog : "module_inventory");
}

bool ParseArgs(int argc, char* argv[], Options& out_opts) {
    const char* prog = argc > 0 ? argv[0] : "module_inventory";
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "-dump") == 0) {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "Error: -dump requires a module name\n");
                PrintUsage(prog);
                return false;
            }
            if (!out_opts.dump_module.empty()) {
                std::fprintf(stderr, "Error: -dump specified multiple times\n");
                PrintUsage(prog);
                return false;
            }
            out_opts.dump_module = argv[++i];
            if (out_opts.dump_module.empty()) {
                std::fprintf(stderr, "Error: -dump module name cannot be empty\n");
                PrintUsage(prog);
                return false;
            }
        } else if (argv[i][0] == '-') {
            std::fprintf(stderr, "Error: unknown option '%s'\n", argv[i]);
            PrintUsage(prog);
            return false;
        } else {
            if (out_opts.has_pid) {
                PrintUsage(prog);
                return false;
            }
            if (!ParsePid(argv[i], out_opts.pid)) {
                std::fprintf(stderr, "Error: invalid PID '%s'\n", argv[i]);
                return false;
            }
            out_opts.has_pid = true;
        }
    }

    if (!out_opts.has_pid) {
        PrintUsage(prog);
        return false;
    }
    return true;
}

int DumpModule(
    HANDLE process,
    DWORD pid,
    const std::vector<HMODULE>& modules,
    const std::string& target_module) {
    const std::wstring target_wide = MultiByteToWide(target_module.c_str());
    if (target_wide.empty()) {
        std::fprintf(stderr, "Error: invalid module name '%s'\n", target_module.c_str());
        return 1;
    }

    wchar_t name_buf[1024]{};
    for (HMODULE mod : modules) {
        const DWORD name_len = GetModuleBaseNameW(
            process, mod, name_buf, static_cast<DWORD>(std::size(name_buf)));
        if (name_len == 0) {
            continue;
        }

        const std::wstring base_name(name_buf, name_len);
        if (!EqualsIgnoreCase(base_name, target_wide)) {
            continue;
        }

        MODULEINFO mod_info{};
        if (!GetModuleInformation(process, mod, &mod_info, sizeof(mod_info)) ||
            mod_info.SizeOfImage == 0) {
            const DWORD err = GetLastError();
            std::fprintf(stderr, "Error: failed to get module info for '%s' (Win32 error %lu)\n",
                         target_module.c_str(), static_cast<unsigned long>(err));
            return 1;
        }

        std::vector<std::uint8_t> image;
        DWORD read_err = ERROR_SUCCESS;
        std::size_t unreadable_pages = 0;
        if (!ReadModuleImage(
                process, mod_info.lpBaseOfDll, mod_info.SizeOfImage,
                image, read_err, unreadable_pages)) {
            std::fprintf(stderr, "Error: failed to read memory for '%s' (Win32 error %lu)\n",
                         target_module.c_str(), static_cast<unsigned long>(read_err));
            return 1;
        }

        const std::wstring out_path_wide = base_name + L".dmp";
        DWORD write_err = ERROR_SUCCESS;
        if (!WriteAllBytes(out_path_wide, image, write_err)) {
            std::fprintf(stderr, "Error: failed to write dump file (Win32 error %lu)\n",
                         static_cast<unsigned long>(write_err));
            return 1;
        }

        const std::string base_utf8 = WideToUtf8(base_name.c_str(), static_cast<int>(base_name.size()));
        const std::string out_path_utf8 = WideToUtf8(
            out_path_wide.c_str(), static_cast<int>(out_path_wide.size()));
        if (unreadable_pages > 0) {
            std::fprintf(stderr,
                         "Warning: %zu unreadable page(s) in '%s' were zero-filled\n",
                         unreadable_pages, base_utf8.c_str());
        }
        std::printf("Dumped %s (%lu bytes from 0x%p) to %s\n",
                    base_utf8.c_str(),
                    static_cast<unsigned long>(mod_info.SizeOfImage),
                    mod_info.lpBaseOfDll,
                    out_path_utf8.c_str());
        return 0;
    }

    std::fprintf(stderr, "Error: module '%s' not found in process %lu\n",
                 target_module.c_str(), static_cast<unsigned long>(pid));
    return 1;
}

}  // namespace

int main(int argc, char* argv[]) {
    Options opts;
    if (!ParseArgs(argc, argv, opts)) {
        return 1;
    }

    if (opts.pid == GetCurrentProcessId()) {
        std::fprintf(stderr, "Error: cannot inspect own process (%lu)\n",
                     static_cast<unsigned long>(opts.pid));
        return 1;
    }

    UniqueHandle process(OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, opts.pid));
    if (!process) {
        const DWORD err = GetLastError();
        std::fprintf(stderr, "Error: failed to open process %lu (Win32 error %lu)\n",
                     static_cast<unsigned long>(opts.pid), static_cast<unsigned long>(err));
        return 1;
    }

    std::vector<HMODULE> modules;
    if (!EnumerateModules(process.get(), modules)) {
        const DWORD err = GetLastError();
        std::fprintf(stderr, "Error: failed to enumerate modules for process %lu (Win32 error %lu)\n",
                     static_cast<unsigned long>(opts.pid), static_cast<unsigned long>(err));
        return 1;
    }

    if (!opts.dump_module.empty()) {
        return DumpModule(process.get(), opts.pid, modules, opts.dump_module);
    }

    wchar_t name_buf[1024]{};
    for (HMODULE mod : modules) {
        const DWORD name_len = GetModuleBaseNameW(
            process.get(), mod, name_buf, static_cast<DWORD>(std::size(name_buf)));

        MODULEINFO mod_info{};
        if (!GetModuleInformation(process.get(), mod, &mod_info, sizeof(mod_info))) {
            mod_info.lpBaseOfDll = mod;
            mod_info.SizeOfImage = 0;
        }

        const std::string name =
            name_len > 0 ? WideToUtf8(name_buf, static_cast<int>(name_len)) : "<unknown>";

        std::printf("0x%p  %10lu  %s\n",
                    mod_info.lpBaseOfDll,
                    static_cast<unsigned long>(mod_info.SizeOfImage),
                    name.c_str());
    }

    return 0;
}
