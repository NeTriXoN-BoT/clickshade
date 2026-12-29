#pragma once
// Keeps passwords out of the key display. In every-key mode each key that
// could reveal typed text waits here until Windows has confirmed that the
// focused field is not a password field. The check runs on its own thread, so
// a slow application never delays the mouse, the cursors or the renderer.

#include "runtime.h"
#include <memory>

namespace clickshade {

enum class FocusedField { Unknown, Plain, Password };

// Decides whether one typed key may be shown. The field has to be a normal one
// both before and after the press: the focus can move between a press and its
// check, and a password's last letter must not appear because of that.
class TypingGate {
public:
    // Typing stays hidden this long after a password field lost the focus.
    static constexpr unsigned long long kPasswordMarginMs = 150;

    void Seen(FocusedField field, unsigned long long nowMs) noexcept {
        if (last_ == FocusedField::Password && field != FocusedField::Password) passwordLeft_ = nowMs + 1;
        last_ = field;
    }
    bool Allow(FocusedField field, unsigned long long nowMs) noexcept {
        const bool plainBefore = last_ == FocusedField::Plain;
        Seen(field, nowMs);
        return plainBefore && field == FocusedField::Plain &&
               (!passwordLeft_ || nowMs + 1 - passwordLeft_ >= kPasswordMarginMs);
    }

private:
    FocusedField last_ = FocusedField::Unknown;
    unsigned long long passwordLeft_ = 0; // Tick + 1; zero: never.
};

class TypingGuard {
public:
    struct Key { unsigned virtualKey = 0, scanCode = 0; bool extended = false; unsigned modifiers = 0; };
    using Sink = void (*)(void* context, const Key& key);

    TypingGuard();
    ~TypingGuard();
    TypingGuard(const TypingGuard&) = delete;
    TypingGuard& operator=(const TypingGuard&) = delete;

    // The sink runs on the guard's thread. notifyMessage is posted once if
    // Windows cannot answer at all; typed text then stays hidden.
    void Configure(Sink sink, void* context, HWND notifyWindow, UINT notifyMessage) noexcept;
    // Starts the thread on first use. While inactive the guard observes
    // nothing and holds nothing.
    void SetActive(bool active) noexcept;
    bool Active() const noexcept;
    // Keys leave in the order they arrive. Keys that reveal no text pass
    // without a check; a hidden key is dropped, never kept.
    void Submit(const Key& key) noexcept;
    // Something may have moved the focus.
    void Recheck() noexcept;
    void Stop() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace clickshade
