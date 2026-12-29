#pragma once
// Keeps passwords out of the key display. In every-key mode each key that
// could reveal typed text waits here until Windows has confirmed that the
// focused field is not a password field. The check runs on its own thread, so
// a slow application never delays the mouse, the cursors or the renderer.

#include "runtime.h"
#include <memory>

namespace clickshade {

enum class FocusedField { Unknown, Plain, Password };

// Decides whether one typed key may be shown. An answer describes the field at
// the time of the answer, not at the time of the press, and applications can
// answer late. So a key counts as normal text only if a normal field was already
// confirmed before the press, is confirmed again a moment after it, and that
// second answer did not take long.
class TypingGate {
public:
    // Applications report a moved focus a little late, so a key is judged this
    // long after its press.
    static constexpr unsigned long long kSettleMs = 100;
    // An answer later than this says nothing about the press any more.
    static constexpr unsigned long long kFreshMs = 400;
    // Typing stays hidden this long after a password field lost the focus.
    static constexpr unsigned long long kPasswordMarginMs = 150;

    void Seen(FocusedField field, unsigned long long answeredMs) noexcept {
        if (field == FocusedField::Password) leftPassword_ = true;
        if (field != FocusedField::Plain) plain_ = false;
        else if (!plain_) {
            plain_ = true;
            plainFrom_ = answeredMs + (leftPassword_ ? kPasswordMarginMs : 0);
            leftPassword_ = false;
        }
        answered_ = answeredMs;
    }
    // Uses the last answer, which has to be newer than the press.
    bool Allows(unsigned long long pressedMs) const noexcept {
        return plain_ && pressedMs >= plainFrom_ && answered_ >= pressedMs && answered_ - pressedMs <= kFreshMs;
    }

private:
    bool plain_ = false;          // The last answer was a normal field.
    bool leftPassword_ = false;   // A password field was seen since the last normal one.
    unsigned long long plainFrom_ = 0; // Presses from here on fell into the normal field.
    unsigned long long answered_ = 0;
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
    // Keys leave in the order they arrive, typed ones about a tenth of a second
    // after the press. Keys that reveal no text need no check; a hidden key is
    // dropped, never kept.
    void Submit(const Key& key) noexcept;
    // Something may have moved the focus.
    void Recheck() noexcept;
    void Stop() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace clickshade
