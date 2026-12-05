#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

#pragma comment(lib, "user32.lib")

namespace diagnostics {

class SyntheticMouseDetector {
public:
    explicit SyntheticMouseDetector(std::string log_path = "synthetic_mouse.log")
        : log_path_(std::move(log_path)) {}

    ~SyntheticMouseDetector() {
        stop();
    }

    SyntheticMouseDetector(const SyntheticMouseDetector&) = delete;
    SyntheticMouseDetector& operator=(const SyntheticMouseDetector&) = delete;

    bool start() {
        std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex_);
        if (running_.load(std::memory_order_acquire)) {
            return true;
        }

        {
            std::lock_guard<std::mutex> log_lock(log_mutex_);
            log_file_.open(log_path_, std::ios::out | std::ios::app);
            if (!log_file_.is_open()) {
                return false;
            }
        }

        init_done_ = false;
        init_success_ = false;
        hook_thread_id_ = 0;

        worker_ = std::thread(&SyntheticMouseDetector::thread_main, this);

        std::unique_lock<std::mutex> init_lock(init_mutex_);
        init_cv_.wait(init_lock, [this]() { return init_done_; });

        if (!init_success_) {
            if (worker_.joinable()) {
                worker_.join();
            }
            std::lock_guard<std::mutex> log_lock(log_mutex_);
            if (log_file_.is_open()) {
                log_file_.flush();
                log_file_.close();
            }
            return false;
        }

        running_.store(true, std::memory_order_release);
        return true;
    }

    void stop() {
        std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex_);
        if (!running_.exchange(false, std::memory_order_acq_rel)) {
            if (worker_.joinable()) {
                worker_.join();
            }
            return;
        }

        if (hook_thread_id_ != 0) {
            PostThreadMessageW(hook_thread_id_, WM_QUIT, 0, 0);
        }

        if (worker_.joinable()) {
            worker_.join();
        }
    }

    std::uint64_t detection_count() const noexcept {
        return detections_.load(std::memory_order_relaxed);
    }

private:
    static bool is_mouse_button_down(WPARAM wParam) noexcept {
        switch (wParam) {
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN:
        case WM_XBUTTONDOWN:
            return true;
        default:
            return false;
        }
    }

    static LRESULT CALLBACK low_level_mouse_proc(int nCode, WPARAM wParam, LPARAM lParam) {
        if (nCode < 0) {
            return CallNextHookEx(nullptr, nCode, wParam, lParam);
        }

        if (nCode == HC_ACTION && lParam != 0 && is_mouse_button_down(wParam)) {
            const auto* info = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
            SyntheticMouseDetector* instance = active_instance_.load(std::memory_order_acquire);
            if (instance != nullptr) {
                instance->record_detection(*info);
            }
        }

        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    void record_detection(const MSLLHOOKSTRUCT& info) {
        detections_.fetch_add(1, std::memory_order_relaxed);

        std::lock_guard<std::mutex> log_lock(log_mutex_);
        if (log_file_.is_open()) {
            log_file_ << "time=" << info.time
                      << " x=" << info.pt.x
                      << " y=" << info.pt.y
                      << " mouseData=0x" << std::hex << info.mouseData << std::dec
                      << '\n';
        }
    }

    void thread_main() {
        // Prime the thread message queue before installing the hook or accepting WM_QUIT.
        MSG msg{};
        PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);

        active_instance_.store(this, std::memory_order_release);

        HHOOK hook = SetWindowsHookExW(
            WH_MOUSE_LL,
            &SyntheticMouseDetector::low_level_mouse_proc,
            GetModuleHandleW(nullptr),
            0
        );

        {
            std::lock_guard<std::mutex> init_lock(init_mutex_);
            hook_thread_id_ = GetCurrentThreadId();
            init_success_ = (hook != nullptr);
            init_done_ = true;
        }
        init_cv_.notify_one();

        if (hook == nullptr) {
            active_instance_.store(nullptr, std::memory_order_release);
            return;
        }

        BOOL gm_ret = 0;
        while ((gm_ret = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        UnhookWindowsHookEx(hook);
        active_instance_.store(nullptr, std::memory_order_release);

        std::lock_guard<std::mutex> log_lock(log_mutex_);
        if (log_file_.is_open()) {
            log_file_.flush();
            log_file_.close();
        }
    }

    std::string log_path_;
    std::ofstream log_file_;
    std::mutex log_mutex_;

    std::mutex lifecycle_mutex_;
    std::mutex init_mutex_;
    std::condition_variable init_cv_;
    bool init_done_ = false;
    bool init_success_ = false;

    DWORD hook_thread_id_ = 0;
    std::thread worker_;
    std::atomic<bool> running_{false};
    std::atomic<std::uint64_t> detections_{0};

    inline static std::atomic<SyntheticMouseDetector*> active_instance_{nullptr};
};

}  // namespace diagnostics

namespace {

std::atomic<bool> g_shutdown_requested{false};
HANDLE g_shutdown_event = nullptr;

BOOL WINAPI console_ctrl_handler(DWORD ctrl_type) {
    switch (ctrl_type) {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
    case CTRL_CLOSE_EVENT:
    case CTRL_LOGOFF_EVENT:
    case CTRL_SHUTDOWN_EVENT:
        g_shutdown_requested.store(true, std::memory_order_release);
        if (g_shutdown_event != nullptr) {
            SetEvent(g_shutdown_event);
        }
        return TRUE;
    default:
        return FALSE;
    }
}

}  // namespace

int main() {
    g_shutdown_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    SetConsoleCtrlHandler(console_ctrl_handler, TRUE);

    diagnostics::SyntheticMouseDetector detector("synthetic_mouse.log");
    if (!detector.start()) {
        std::cerr << "Failed to start synthetic mouse detector (error "
                  << GetLastError() << ").\n";
        if (g_shutdown_event != nullptr) {
            CloseHandle(g_shutdown_event);
        }
        return 1;
    }

    std::cout << "Synthetic mouse detector running. Press Ctrl+C to stop.\n";
    if (g_shutdown_event != nullptr) {
        WaitForSingleObject(g_shutdown_event, INFINITE);
        CloseHandle(g_shutdown_event);
        g_shutdown_event = nullptr;
    } else {
        while (!g_shutdown_requested.load(std::memory_order_acquire)) {
            Sleep(100);
        }
    }

    detector.stop();
    std::cout << "Stopped. Total synthetic mouse events detected: "
              << detector.detection_count() << '\n';
    return 0;
}
