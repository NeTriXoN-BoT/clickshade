#include "typing_guard.h"
#include "key_display.h"
#include "win_event_listener.h"

#include <objbase.h>
#include <uiautomation.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cwchar>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace clickshade {
namespace {
constexpr std::size_t kQueueLimit = 64;
constexpr DWORD kAnswerTimeoutMs = 500;
constexpr ULONGLONG kLookAgainMs = 200;

template <typename T>
class ComPointer {
public:
    ComPointer() = default;
    ~ComPointer() { Reset(); }
    ComPointer(const ComPointer&) = delete;
    ComPointer& operator=(const ComPointer&) = delete;
    void Reset() noexcept { if (value_) { value_->Release(); value_ = nullptr; } }
    T* Get() const noexcept { return value_; }
    T** Put() noexcept { Reset(); return &value_; }
    T* operator->() const noexcept { return value_; }
    explicit operator bool() const noexcept { return value_ != nullptr; }

private:
    T* value_ = nullptr;
};

// Asks which kind of field has the keyboard focus. Standard Windows text
// boxes answer through their window style; browsers and modern applications
// answer through UI Automation, the interface screen readers use. Only the
// "is this a password field" property is read, never a name or any content.
class FocusProbe {
public:
    bool Open() noexcept {
        if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER,
                                    __uuidof(IUIAutomation), reinterpret_cast<void**>(automation_.Put()))) &&
            FAILED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER,
                                    __uuidof(IUIAutomation), reinterpret_cast<void**>(automation_.Put())))) return false;
        // The defaults wait up to 20 seconds for an application that hangs.
        ComPointer<IUIAutomation2> limits;
        if (SUCCEEDED(automation_->QueryInterface(__uuidof(IUIAutomation2), reinterpret_cast<void**>(limits.Put()))) && limits) {
            limits->put_ConnectionTimeout(kAnswerTimeoutMs);
            limits->put_TransactionTimeout(kAnswerTimeoutMs);
        }
        return SUCCEEDED(automation_->CreateCacheRequest(request_.Put())) && request_ &&
               SUCCEEDED(request_->AddProperty(UIA_IsPasswordPropertyId));
    }

    FocusedField Ask() noexcept {
        GUITHREADINFO info{};
        info.cbSize = sizeof(info);
        if (!GetGUIThreadInfo(0, &info)) return FocusedField::Unknown;
        const HWND focus = info.hwndFocus ? info.hwndFocus : info.hwndActive;
        if (!focus) return FocusedField::Unknown;
        DWORD process = 0;
        GetWindowThreadProcessId(focus, &process);
        // ClickShade has no password field. Its own window must not be asked:
        // that thread may be waiting for this one to stop.
        if (process == GetCurrentProcessId()) return FocusedField::Plain;
        wchar_t type[64]{};
        RealGetWindowClassW(focus, type, static_cast<UINT>(std::size(type)));
        if (_wcsicmp(type, L"Edit") == 0 || _wcsnicmp(type, L"RichEdit", 8) == 0)
            return (GetWindowLongPtrW(focus, GWL_STYLE) & ES_PASSWORD) ? FocusedField::Password : FocusedField::Plain;
        ComPointer<IUIAutomationElement> element;
        if (FAILED(automation_->GetFocusedElementBuildCache(request_.Get(), element.Put())) || !element)
            return FocusedField::Unknown;
        BOOL password = FALSE;
        if (FAILED(element->get_CachedIsPassword(&password))) return FocusedField::Unknown;
        return password ? FocusedField::Password : FocusedField::Plain;
    }

private:
    ComPointer<IUIAutomation> automation_;
    ComPointer<IUIAutomationCacheRequest> request_;
};
} // namespace

struct TypingGuard::Impl {
    struct Item { Key key; ULONGLONG pressed = 0; bool reveals = false; };

    std::thread worker;
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Item> queue;  // Protected by mutex, like the next three.
    bool stopping = false;
    bool changed = false;    // SetActive changed "active".
    bool focusMoved = false; // Look at the field again soon.
    std::atomic<bool> active{false};
    Sink sink = nullptr;
    void* context = nullptr;
    HWND notifyWindow = nullptr;
    UINT notifyMessage = 0;

    void Add(const Key& key) noexcept {
        if (!active.load()) return;
        try {
            std::lock_guard<std::mutex> lock(mutex);
            if (queue.size() >= kQueueLimit) return;
            queue.push_back({key, GetTickCount64(), RevealsTyping(key.virtualKey, key.modifiers)});
        } catch (...) { return; }
        wake.notify_one();
    }

    void Look() noexcept {
        if (!active.load()) return;
        try {
            std::lock_guard<std::mutex> lock(mutex);
            focusMoved = true;
        } catch (...) { return; }
        wake.notify_one();
    }

    static void FocusMoved(void* context, DWORD, HWND, LONG, LONG, DWORD) { static_cast<Impl*>(context)->Look(); }

    void Run() noexcept {
        const HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        try { Work(); } catch (...) { active.store(false); }
        if (SUCCEEDED(apartment)) CoUninitialize();
    }

    void Work() {
        FocusProbe probe;
        TypingGate gate;
        WinEventListener focus;
        bool opened = false, available = false, listening = false;
        ULONGLONG lookAgain = 0; // One more look after a focus change; zero: none.
        const auto ask = [&] { const FocusedField field = probe.Ask(); gate.Seen(field, GetTickCount64()); };
        for (;;) {
            bool look = false;
            {
                std::unique_lock<std::mutex> lock(mutex);
                for (;;) {
                    if (stopping) return;
                    if (!active.load()) queue.clear();
                    // A typed key at the front waits until the application has
                    // had time to report a moved focus; others can go at once.
                    const ULONGLONG now = GetTickCount64();
                    ULONGLONG due = lookAgain;
                    if (!queue.empty()) {
                        const ULONGLONG ready = queue.front().reveals ? queue.front().pressed + TypingGate::kSettleMs : now;
                        if (!due || ready < due) due = ready;
                    }
                    if (changed || focusMoved || (due && due <= now)) break;
                    if (due) wake.wait_for(lock, std::chrono::milliseconds(due - now));
                    else wake.wait(lock);
                }
                changed = false;
                look = focusMoved;
                focusMoved = false;
            }
            const bool wanted = active.load();
            if (!wanted) {
                if (listening) { focus.Stop(); listening = false; }
                gate = {};
                lookAgain = 0;
                continue;
            }
            if (!opened) {
                opened = true;
                available = probe.Open();
                if (!available && notifyWindow) PostMessageW(notifyWindow, notifyMessage, 0, 0);
            }
            if (available && !listening) {
                std::wstring ignored; // Without the events every key is still checked.
                focus.Start({{EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND},
                             {EVENT_OBJECT_FOCUS, EVENT_OBJECT_FOCUS}}, FocusMoved, this, ignored);
                listening = true;
                look = true;
            }
            const ULONGLONG asked = GetTickCount64();
            if (look) lookAgain = asked + kLookAgainMs;
            else if (lookAgain && asked >= lookAgain) { look = true; lookAgain = 0; }
            // One answer serves every key that was pressed long enough before it.
            std::vector<Item> ready;
            bool check = look;
            {
                std::lock_guard<std::mutex> lock(mutex);
                while (!queue.empty() && (!queue.front().reveals || queue.front().pressed + TypingGate::kSettleMs <= asked)) {
                    check = check || queue.front().reveals;
                    ready.push_back(queue.front());
                    queue.pop_front();
                }
            }
            if (check && available) ask();
            for (const Item& item : ready)
                if ((!item.reveals || (available && gate.Allows(item.pressed))) && active.load() && sink) sink(context, item.key);
        }
    }
};

TypingGuard::TypingGuard() : impl_(std::make_unique<Impl>()) {}
TypingGuard::~TypingGuard() { Stop(); }

void TypingGuard::Configure(Sink sink, void* context, HWND notifyWindow, UINT notifyMessage) noexcept {
    impl_->sink = sink;
    impl_->context = context;
    impl_->notifyWindow = notifyWindow;
    impl_->notifyMessage = notifyMessage;
}

void TypingGuard::SetActive(bool active) noexcept {
    if (active == impl_->active.load()) return;
    if (active && !impl_->worker.joinable()) {
        try { impl_->worker = std::thread([this] { impl_->Run(); }); }
        catch (...) { return; }
    }
    try {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->active.store(active);
        impl_->changed = true;
    } catch (...) { impl_->active.store(false); return; }
    impl_->wake.notify_one();
}

bool TypingGuard::Active() const noexcept { return impl_->active.load(); }
void TypingGuard::Submit(const Key& key) noexcept { impl_->Add(key); }
void TypingGuard::Recheck() noexcept { impl_->Look(); }

void TypingGuard::Stop() noexcept {
    if (!impl_->worker.joinable()) return;
    try {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->active.store(false);
        impl_->stopping = true;
    } catch (...) {}
    impl_->wake.notify_one();
    impl_->worker.join();
    impl_->stopping = false;
}

} // namespace clickshade
