#include "typing_guard.h"
#include "key_display.h"
#include "win_event_listener.h"

#include <objbase.h>
#include <uiautomation.h>
#include <atomic>
#include <condition_variable>
#include <cwchar>
#include <deque>
#include <mutex>
#include <thread>

namespace clickshade {
namespace {
constexpr std::size_t kQueueLimit = 64;
constexpr DWORD kAnswerTimeoutMs = 500;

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
    struct Item { Key key; bool check = false; };

    std::thread worker;
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Item> queue; // Protected by mutex, like the next two.
    bool stopping = false;
    bool changed = false;   // SetActive changed "active".
    std::atomic<bool> active{false};
    Sink sink = nullptr;
    void* context = nullptr;
    HWND notifyWindow = nullptr;
    UINT notifyMessage = 0;

    void Add(const Item& item) noexcept {
        if (!active.load()) return;
        try {
            std::lock_guard<std::mutex> lock(mutex);
            if (item.check && !queue.empty() && queue.back().check) return;
            if (queue.size() >= kQueueLimit) return;
            queue.push_back(item);
        } catch (...) { return; }
        wake.notify_one();
    }

    static void FocusMoved(void* context, DWORD, HWND, LONG, LONG, DWORD) {
        static_cast<Impl*>(context)->Add({{}, true});
    }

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
        for (;;) {
            Item item;
            bool pending = false;
            {
                std::unique_lock<std::mutex> lock(mutex);
                wake.wait(lock, [this] { return stopping || changed || !queue.empty(); });
                if (stopping) return;
                changed = false;
                if (!active.load()) queue.clear();
                else if (!queue.empty()) { item = queue.front(); queue.pop_front(); pending = true; }
            }
            const bool wanted = active.load();
            if (!wanted && listening) { focus.Stop(); listening = false; gate = {}; }
            if (wanted && !opened) {
                opened = true;
                available = probe.Open();
                if (!available && notifyWindow) PostMessageW(notifyWindow, notifyMessage, 0, 0);
            }
            if (wanted && available && !listening) {
                std::wstring ignored; // Without the events every key is still checked.
                focus.Start({{EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND},
                             {EVENT_OBJECT_FOCUS, EVENT_OBJECT_FOCUS}}, FocusMoved, this, ignored);
                listening = true;
                gate.Seen(probe.Ask(), GetTickCount64());
            }
            if (!pending) continue;
            if (item.check) {
                if (available) gate.Seen(probe.Ask(), GetTickCount64());
                continue;
            }
            if (RevealsTyping(item.key.virtualKey, item.key.modifiers) &&
                !(available && gate.Allow(probe.Ask(), GetTickCount64()))) continue;
            if (active.load() && sink) sink(context, item.key);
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
void TypingGuard::Submit(const Key& key) noexcept { impl_->Add({key, false}); }
void TypingGuard::Recheck() noexcept { impl_->Add({{}, true}); }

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
