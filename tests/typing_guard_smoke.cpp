// Interactive check of the password guard: a second process opens a small
// window with a normal and a password box, and this one watches which keys the
// guard lets through. No key is pressed and the mouse does not move, but the
// window takes the keyboard focus for a few seconds.
#include "typing_guard.h"

#include <cstdio>
#include <cwchar>
#include <mutex>
#include <string>

namespace {
constexpr wchar_t kClass[] = L"ClickShade.TypingGuardTest";
constexpr UINT kFocusBox = WM_APP + 1;
int passed = 0, failed = 0;
void Check(bool condition, const char* label) {
    std::printf("%s %s\n", condition ? "PASS" : "FAIL", label);
    condition ? ++passed : ++failed;
}

LRESULT CALLBACK FieldsProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == kFocusBox) {
        SetForegroundWindow(window);
        SetFocus(GetDlgItem(window, static_cast<int>(wParam)));
        return GetFocus() == GetDlgItem(window, static_cast<int>(wParam)) && GetForegroundWindow() == window;
    }
    if (message == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(window, message, wParam, lParam);
}

int Fields() {
    WNDCLASSW type{};
    type.lpfnWndProc = FieldsProc;
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = kClass;
    type.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    RegisterClassW(&type);
    HWND window = CreateWindowExW(WS_EX_TOPMOST, kClass, L"ClickShade password check", WS_OVERLAPPED | WS_CAPTION | WS_VISIBLE,
                                  200, 200, 360, 140, nullptr, nullptr, type.hInstance, nullptr);
    CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER, 20, 15, 300, 24, window, reinterpret_cast<HMENU>(1), type.hInstance, nullptr);
    CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_PASSWORD, 20, 55, 300, 24, window, reinterpret_cast<HMENU>(2), type.hInstance, nullptr);
    SetTimer(window, 1, 60000, [](HWND target, UINT, UINT_PTR, DWORD) { DestroyWindow(target); }); // Never left behind.
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) { TranslateMessage(&message); DispatchMessageW(&message); }
    return 0;
}

std::mutex shownMutex;
std::string shown;
void Show(void*, const clickshade::TypingGuard::Key& key) {
    std::lock_guard<std::mutex> lock(shownMutex);
    shown += key.virtualKey == VK_TAB ? '>' : (key.modifiers & clickshade::kModControl) ? '^' : static_cast<char>(key.virtualKey);
}
std::string Take() {
    Sleep(400);
    std::lock_guard<std::mutex> lock(shownMutex);
    std::string result;
    result.swap(shown);
    return result;
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    using namespace clickshade;
    if (argc == 2 && wcscmp(argv[1], L"--fields") == 0) return Fields();
    if (argc != 2 || wcscmp(argv[1], L"--run") != 0) {
        std::puts("Opens a small window that takes the keyboard focus for a few seconds. Run with --run.");
        return 2;
    }
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring command = L"\"" + std::wstring(path) + L"\" --fields";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(path, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) return 3;
    WaitForInputIdle(process.hProcess, 5000);
    AllowSetForegroundWindow(process.dwProcessId);
    HWND window = nullptr;
    for (int n = 0; n < 50 && !window; ++n) { window = FindWindowW(kClass, nullptr); if (!window) Sleep(100); }
    const auto focus = [&](int box) {
        const bool done = SendMessageW(window, kFocusBox, static_cast<WPARAM>(box), 0) != 0;
        Sleep(400);
        return done;
    };
    Check(window && focus(1), "the test window has the keyboard focus");
    {
        TypingGuard guard;
        guard.Configure(Show, nullptr, nullptr, 0);
        guard.Submit({'A', 0, false, 0});
        Check(Take().empty(), "an inactive guard holds and shows nothing");
        guard.SetActive(true);
        Sleep(600);
        for (const char c : std::string("HELLO")) guard.Submit({static_cast<unsigned>(c), 0, false, 0});
        Check(Take() == "HELLO", "a normal text box shows typing, in order");
        Check(focus(2), "the password box takes the focus");
        for (const char c : std::string("SECRET")) guard.Submit({static_cast<unsigned>(c), 0, false, 0});
        guard.Submit({VK_BACK, 0, false, 0});
        Check(Take().empty(), "a password box shows no typed key");
        guard.Submit({'V', 0, false, kModControl});
        guard.Submit({VK_TAB, 0, false, 0});
        Check(Take() == "^>", "shortcuts and Tab still show in a password box");
        Check(focus(1), "the normal box takes the focus back");
        guard.Submit({'O', 0, false, 0});
        guard.Submit({'K', 0, false, 0});
        Check(Take() == "OK", "typing shows again after leaving the password box");
        guard.SetActive(false);
        guard.Submit({'A', 0, false, 0});
        Check(Take().empty(), "switching the guard off stops it");
        guard.SetActive(true);
        Sleep(400);
        guard.Submit({'B', 0, false, 0});
        Check(Take() == "B", "and it can be switched on again");
    }
    PostMessageW(window, WM_CLOSE, 0, 0);
    WaitForSingleObject(process.hProcess, 3000);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    std::printf("RESULT %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
