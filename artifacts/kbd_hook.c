#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>

static HHOOK g_hook = NULL;

static const char *KeyEventName(WPARAM wParam) {
    switch (wParam) {
        case WM_KEYDOWN:    return "KEYDOWN";
        case WM_KEYUP:      return "KEYUP";
        case WM_SYSKEYDOWN: return "SYSKEYDOWN";
        case WM_SYSKEYUP:   return "SYSKEYUP";
        default:            return "UNKNOWN";
    }
}

static LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode < 0) {
        return CallNextHookEx(g_hook, nCode, wParam, lParam);
    }

    if (nCode == HC_ACTION) {
        const KBDLLHOOKSTRUCT *kb = (const KBDLLHOOKSTRUCT *)lParam;

        BOOL injected = (kb->flags & LLKHF_INJECTED) != 0;
        BOOL extended = (kb->flags & LLKHF_EXTENDED) != 0;
        BOOL altDown  = (kb->flags & LLKHF_ALTDOWN) != 0;

        printf("%-10s vk=0x%02lX scan=0x%02lX flags=0x%02lX [ext=%d inj=%d alt=%d] time=%lu extra=0x%llX\n",
               KeyEventName(wParam),
               (unsigned long)kb->vkCode,
               (unsigned long)kb->scanCode,
               (unsigned long)kb->flags,
               extended ? 1 : 0,
               injected ? 1 : 0,
               altDown  ? 1 : 0,
               (unsigned long)kb->time,
               (unsigned long long)kb->dwExtraInfo);

        /* Return 1 here instead of CallNextHookEx(...) to swallow the key event. */
    }

    return CallNextHookEx(g_hook, nCode, wParam, lParam);
}

static DWORD WINAPI HookThreadProc(LPVOID lpParam) {
    HANDLE readyEvent = (HANDLE)lpParam;
    MSG msg;

    /* Prime the thread's message queue before installing the hook. */
    PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE);

    g_hook = SetWindowsHookExW(
        WH_KEYBOARD_LL,
        LowLevelKeyboardProc,
        GetModuleHandleW(NULL),
        0
    );

    SetEvent(readyEvent);

    if (g_hook == NULL) {
        return 1;
    }

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    return 0;
}

int main(void) {
    HANDLE readyEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (readyEvent == NULL) {
        fprintf(stderr, "CreateEventW failed: %lu\n", (unsigned long)GetLastError());
        return 1;
    }

    DWORD hookTid = 0;
    HANDLE hThread = CreateThread(NULL, 0, HookThreadProc, readyEvent, 0, &hookTid);
    if (hThread == NULL) {
        fprintf(stderr, "CreateThread failed: %lu\n", (unsigned long)GetLastError());
        CloseHandle(readyEvent);
        return 1;
    }

    WaitForSingleObject(readyEvent, INFINITE);
    CloseHandle(readyEvent);

    if (g_hook == NULL) {
        fprintf(stderr, "SetWindowsHookExW failed: %lu\n", (unsigned long)GetLastError());
        WaitForSingleObject(hThread, INFINITE);
        CloseHandle(hThread);
        return 1;
    }

    printf("Low-level keyboard hook active on thread %lu. Press Enter to exit...\n",
           (unsigned long)hookTid);
    (void)getchar();

    UnhookWindowsHookEx(g_hook);
    g_hook = NULL;
    PostThreadMessageW(hookTid, WM_QUIT, 0, 0);

    WaitForSingleObject(hThread, INFINITE);
    CloseHandle(hThread);

    return 0;
}

