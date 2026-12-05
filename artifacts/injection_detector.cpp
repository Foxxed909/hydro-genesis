#define WIN32_LEAN_AND_MEAN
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

namespace {

constexpr const wchar_t* kLogFilePath = L"injection_report.log";

class InjectionDetector {
public:
    InjectionDetector() = default;
    ~InjectionDetector() { stop(); }

    InjectionDetector(const InjectionDetector&) = delete;
    InjectionDetector& operator=(const InjectionDetector&) = delete;

    bool start() {
        std::lock_guard<std::mutex> lock(lifecycle_mutex_);
        if (running_.load(std::memory_order_acquire)) {
            return true;
        }

        if (active_instance_.load(std::memory_order_acquire) != nullptr) {
            return false;
        }

        {
            std::lock_guard<std::mutex> log_lock(log_mutex_);
            log_file_.open(kLogFilePath, std::ios::out | std::ios::app);
            if (!log_file_.is_open()) {
                return false;
            }
        }

        ready_ = false;
        init_succeeded_ = false;
        active_instance_.store(this, std::memory_order_release);

        worker_thread_ = std::thread(&InjectionDetector::hook_thread_proc, this);

        std::unique_lock<std::mutex> ready_lock(ready_mutex_);
        ready_cv_.wait(ready_lock, [this]() { return ready_; });

        if (!init_succeeded_) {
            if (worker_thread_.joinable()) {
                worker_thread_.join();
            }
            active_instance_.store(nullptr, std::memory_order_release);
            close_log_file();
            return false;
        }

        running_.store(true, std::memory_order_release);
        return true;
    }

    void stop() {
        std::lock_guard<std::mutex> lock(lifecycle_mutex_);
        if (!running_.load(std::memory_order_acquire)) {
            return;
        }

        const DWORD tid = worker_thread_id_.load(std::memory_order_acquire);
        if (tid != 0) {
            PostThreadMessageW(tid, WM_QUIT, 0, 0);
        }

        if (worker_thread_.joinable()) {
            worker_thread_.join();
        }

        active_instance_.store(nullptr, std::memory_order_release);
        worker_thread_id_.store(0, std::memory_order_release);
        running_.store(false, std::memory_order_release);
    }

    std::uint64_t detection_count() const noexcept {
        return detections_.load(std::memory_order_relaxed);
    }

private:
    static LRESULT CALLBACK low_level_keyboard_proc(int nCode, WPARAM wParam, LPARAM lParam) {
        InjectionDetector* self = active_instance_.load(std::memory_order_acquire);
        const HHOOK hook = self ? self->hook_.load(std::memory_order_acquire) : nullptr;

        if (nCode < 0) {
            return CallNextHookEx(hook, nCode, wParam, lParam);
        }

        if (self && lParam != 0 && (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN)) {
            const auto* kbd = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
            self->record_injection(*kbd);
        }

        return CallNextHookEx(hook, nCode, wParam, lParam);
    }

    void record_injection(const KBDLLHOOKSTRUCT& kbd) {
        detections_.fetch_add(1, std::memory_order_relaxed);

        std::lock_guard<std::mutex> log_lock(log_mutex_);
        if (log_file_.is_open()) {
            log_file_ << "time=" << kbd.time
                      << " vkCode=" << kbd.vkCode
                      << " scanCode=" << kbd.scanCode << '\n';
        }
    }

    void close_log_file() {
        std::lock_guard<std::mutex> log_lock(log_mutex_);
        if (log_file_.is_open()) {
            log_file_.flush();
            log_file_.close();
        }
    }

    void hook_thread_proc() {
        // Ensure the thread message queue exists before signaling readiness.
        MSG msg{};
        PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);

        worker_thread_id_.store(GetCurrentThreadId(), std::memory_order_release);

        HHOOK installed = SetWindowsHookExW(
            WH_KEYBOARD_LL,
            &InjectionDetector::low_level_keyboard_proc,
            GetModuleHandleW(nullptr),
            0);

        hook_.store(installed, std::memory_order_release);

        {
            std::lock_guard<std::mutex> ready_lock(ready_mutex_);
            init_succeeded_ = (installed != nullptr);
            ready_ = true;
        }
        ready_cv_.notify_one();

        if (!installed) {
            return;
        }

        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        UnhookWindowsHookEx(installed);
        hook_.store(nullptr, std::memory_order_release);
        close_log_file();
    }

    static inline std::atomic<InjectionDetector*> active_instance_{nullptr};

    std::mutex lifecycle_mutex_;
    std::mutex ready_mutex_;
    std::condition_variable ready_cv_;
    bool ready_ = false;
    bool init_succeeded_ = false;

    std::atomic<bool> running_{false};
    std::atomic<DWORD> worker_thread_id_{0};
    std::atomic<HHOOK> hook_{nullptr};
    std::atomic<std::uint64_t> detections_{0};

    std::mutex log_mutex_;
    std::ofstream log_file_;
    std::thread worker_thread_;
};

}  // namespace

int main() {
    InjectionDetector detector;
    if (!detector.start()) {
        std::cerr << "Failed to start injection detector.\n";
        return 1;
    }

    std::cout << "Injection detector running. Press Enter to stop...\n";
    std::cin.get();

    detector.stop();
    std::cout << "Stopped. Total injected events detected: "
              << detector.detection_count() << '\n';
    return 0;
}
