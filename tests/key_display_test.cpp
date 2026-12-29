// Headless checks for the key display's labels and its shortcuts-only policy.
#include "key_display.h"
#include "typing_guard.h"

#include <cstdio>
#include <string>

namespace {
int passed = 0, failed = 0;

void Check(bool condition, const char* description) {
    std::printf("%s %s\n", condition ? "PASS" : "FAIL", description);
    condition ? ++passed : ++failed;
}

std::string Narrow(const std::wstring& text) {
    std::string result;
    for (wchar_t c : text) result += c < 128 ? static_cast<char>(c) : '?';
    return result;
}

// "Win + Shift + S" style text of the keycaps the display draws for a chord.
std::wstring ChordText(unsigned key, unsigned scan, bool extended, unsigned modifiers, HKL layout) {
    std::wstring result;
    for (const auto& part : clickshade::KeyChordParts(key, scan, extended, modifiers, layout)) {
        if (!result.empty()) result += L" + ";
        result += part;
    }
    return result;
}

bool Label(unsigned key, unsigned scan, bool extended, unsigned modifiers, const wchar_t* expected, HKL layout) {
    const auto actual = ChordText(key, scan, extended, modifiers, layout);
    if (actual != expected) std::printf("INFO expected \"%s\" but got \"%s\"\n", Narrow(expected).c_str(), Narrow(actual).c_str());
    return actual == expected;
}

// The expected characters are those of the US layout, so the checks use it
// whatever layout the host has active (AZERTY types 'è' for 7, Cyrillic has
// no 'A'). An already loaded US layout is reused; otherwise one is loaded
// without activating it and unloaded again, so the session's own layout
// list ends as it began.
struct UsLayout {
    HKL layout = nullptr;
    bool loaded = false;
    UsLayout() {
        HKL existing[64]{};
        const int count = GetKeyboardLayoutList(64, existing);
        for (int i = 0; i < count && !layout; ++i)
            if (HIWORD(reinterpret_cast<ULONG_PTR>(existing[i])) == 0x0409) layout = existing[i];
        if (layout) return;
        layout = LoadKeyboardLayoutW(L"00000409", KLF_NOTELLSHELL);
        loaded = layout != nullptr;
        for (int i = 0; i < count && loaded; ++i) loaded = existing[i] != layout;
    }
    UsLayout(const UsLayout&) = delete;
    UsLayout& operator=(const UsLayout&) = delete;
    ~UsLayout() { if (loaded) UnloadKeyboardLayout(layout); }
};
} // namespace

int wmain() {
    using namespace clickshade;
    Check(!KeyName('A', 0x1e, false, 0, GetKeyboardLayout(0)).empty(), "the active layout labels a letter key");
    const UsLayout us;
    Check(us.layout != nullptr, "the US keyboard layout is available for the layout-specific checks");
    const HKL layout = us.layout ? us.layout : GetKeyboardLayout(0);
    Check(Label('A', 0x1e, false, 0, L"A", layout), "a letter key is labelled with its upper-case character");
    Check(Label('7', 0x08, false, 0, L"7", layout), "a digit key is labelled with the digit");
    Check(Label(VK_F5, 0x3f, false, 0, L"F5", layout), "function keys use their F names");
    Check(Label(VK_F24, 0, false, 0, L"F24", layout), "the full function-key range is covered");
    Check(Label(VK_RETURN, 0x1c, false, 0, L"Enter", layout) && Label(VK_RETURN, 0x1c, true, 0, L"Enter", layout),
          "both Enter keys share one label");
    Check(Label(VK_RIGHT, 0x4d, true, 0, L"→", layout) && Label(VK_UP, 0x48, true, 0, L"↑", layout),
          "arrow keys are shown as arrows");
    Check(Label(VK_NUMPAD5, 0x4c, false, 0, L"Num 5", layout) && Label(VK_ADD, 0x4e, false, 0, L"Num +", layout),
          "numeric keypad keys are marked as Num");
    Check(Label(VK_SNAPSHOT, 0x37, true, 0, L"Print Screen", layout) && Label(VK_ESCAPE, 0x01, false, 0, L"Esc", layout) &&
          Label(VK_SPACE, 0x39, false, 0, L"Space", layout) && Label(VK_BACK, 0x0e, false, 0, L"Backspace", layout),
          "named keys use fixed English names");
    Check(Label('S', 0x1f, false, kModControl | kModShift, L"Ctrl + Shift + S", layout),
          "modifiers are listed before the key in Ctrl, Alt, Shift order");
    Check(Label('S', 0x1f, false, kModWin | kModShift, L"Win + Shift + S", layout), "the Windows key comes first");
    Check(Label(VK_DELETE, 0x53, true, kModControl | kModAlt, L"Ctrl + Alt + Delete", layout), "three-key chords read naturally");
    Check(Label('Q', 0x10, false, kModAltGr, L"AltGr + Q", layout), "AltGr replaces its synthetic Ctrl and Alt pair");
    Check(Label(VK_LWIN, 0x5b, true, 0, L"Win", layout) && Label(VK_CONTROL, 0x1d, false, 0, L"Ctrl", layout),
          "a tapped modifier is labelled by itself");
    Check(Label(VK_SHIFT, 0x36, false, kModControl | kModShift, L"Ctrl + Shift", layout),
          "a released modifier chord does not repeat the key's own modifier");
    Check(Label(VK_RMENU, 0x38, true, kModAltGr, L"AltGr", layout), "a tapped AltGr is labelled AltGr once");
    Check(Label(VK_LBUTTON, 0, false, kModMouse, L"Left click", layout) &&
          Label(VK_RBUTTON, 0, false, kModMouse | kModControl, L"Ctrl + Right click", layout) &&
          Label(VK_XBUTTON2, 0, false, kModMouse, L"Forward button", layout),
          "mouse buttons get their own labels, with modifiers");
    Check(!KeyName(0xe7, 0, false, 0, layout).empty(), "an unknown key still produces a nonempty label");
    {
        const auto parts = KeyChordParts('S', 0x1f, false, kModWin | kModControl | kModShift, layout);
        Check(parts.size() == 4 && parts[0] == L"Win" && parts[1] == L"Ctrl" && parts[2] == L"Shift" && parts[3] == L"S",
              "keycaps list the modifiers in Windows order, then the key");
        const auto altGr = KeyChordParts('Q', 0x10, false, kModAltGr, layout);
        Check(altGr.size() == 2 && altGr[0] == L"AltGr", "AltGr is one keycap, not Ctrl and Alt");
        Check(KeyChordParts(VK_LWIN, 0x5b, true, 0, layout).size() == 1, "a tapped modifier is a single keycap");
    }
    Check(TypedText('A', 0x1e, 0, layout) == L"a" && TypedText('A', 0x1e, kModShift, layout) == L"A",
          "typed letters follow Shift");
    Check(TypedText('A', 0x1e, kModCapsLock, layout) == L"A" && TypedText('A', 0x1e, kModCapsLock | kModShift, layout) == L"a",
          "typed letters follow Caps Lock, and Shift reverses it");
    Check(TypedText(VK_SPACE, 0x39, 0, layout) == L" ", "Space types a space");
    Check(TypedText('A', 0x1e, kModControl, layout).empty() && TypedText('A', 0x1e, kModAlt, layout).empty() &&
          TypedText('A', 0x1e, kModWin, layout).empty(), "shortcuts type nothing");
    Check(TypedText(VK_RETURN, 0x1c, 0, layout).empty() && TypedText(VK_BACK, 0x0e, 0, layout).empty() &&
          TypedText(VK_ESCAPE, 0x01, 0, layout).empty() && TypedText(VK_TAB, 0x0f, 0, layout).empty(),
          "Enter, Backspace, Esc and Tab are keys, not typed characters");
    Check(TypedText(VK_F5, 0x3f, 0, layout).empty() && TypedText(VK_LEFT, 0x4b, 0, layout).empty() &&
          TypedText(VK_LSHIFT, 0x2a, kModShift, layout).empty() && TypedText(VK_CAPITAL, 0x3a, 0, layout).empty(),
          "function, arrow and modifier keys type nothing");
    Check(TypedText(VK_LBUTTON, 0, kModMouse, layout).empty(), "mouse buttons type nothing");
    Check(TypedText('7', 0x08, 0, layout) == L"7", "digits type themselves");

    Check(KeyDisplayWanted(0, 'S', kModControl) && KeyDisplayWanted(0, 'S', kModAlt | kModShift) && KeyDisplayWanted(0, 'S', kModWin),
          "shortcuts-only shows chords with Ctrl, Alt or Win");
    Check(!KeyDisplayWanted(0, 'S', 0) && !KeyDisplayWanted(0, 'S', kModShift) && !KeyDisplayWanted(0, VK_SPACE, 0) &&
          !KeyDisplayWanted(0, VK_RETURN, 0) && !KeyDisplayWanted(0, VK_BACK, 0),
          "shortcuts-only hides typing, including shifted letters, Space, Enter and Backspace");
    Check(KeyDisplayWanted(0, VK_F2, 0) && KeyDisplayWanted(0, VK_F11, kModShift) && KeyDisplayWanted(0, VK_ESCAPE, 0) &&
          KeyDisplayWanted(0, VK_SNAPSHOT, 0), "shortcuts-only shows function keys, Esc and Print Screen on their own");
    Check(!KeyDisplayWanted(0, 'Q', kModAltGr) && !KeyDisplayWanted(0, '2', kModAltGr | kModShift),
          "shortcuts-only treats AltGr characters as typing");
    Check(KeyDisplayWanted(0, VK_LWIN, 0) && KeyDisplayWanted(0, VK_CONTROL, 0), "shortcuts-only shows a tapped modifier");
    Check(KeyDisplayWanted(0, VK_LBUTTON, kModMouse), "mouse labels bypass the shortcuts filter (they have their own switch)");
    Check(KeyDisplayWanted(1, 'S', 0) && KeyDisplayWanted(1, VK_SPACE, 0) && KeyDisplayWanted(1, 'Q', kModAltGr),
          "every-key mode shows everything");
    Check(IsModifierKey(VK_LSHIFT) && IsModifierKey(VK_RWIN) && IsModifierKey(VK_MENU) && !IsModifierKey('A') && !IsModifierKey(VK_CAPITAL),
          "modifier detection covers Ctrl, Shift, Alt and Win variants only");
    Check(ModifierBit(VK_RCONTROL) == kModControl && ModifierBit(VK_LMENU) == kModAlt && ModifierBit(VK_TAB) == 0,
          "modifier bits map left and right variants to one flag");
    Check(Label(kWheelUp, 0, false, kModMouse | kModControl, L"Ctrl + Scroll up", layout) &&
          Label(kWheelDown, 0, false, kModMouse | kModShift, L"Shift + Scroll down", layout) &&
          Label(kWheelLeft, 0, false, kModMouse | kModAlt, L"Alt + Scroll left", layout) &&
          Label(kWheelRight, 0, false, kModMouse | kModWin, L"Win + Scroll right", layout), "scrolling with a modifier is labelled");
    Check(KeyDisplayWanted(0, kWheelUp, kModMouse | kModControl) && TypedText(kWheelUp, 0, kModMouse, layout).empty(),
          "scrolling follows the mouse switch and types nothing");
    {
        ModifierTap tap;
        tap.Pressed(kModWin);
        Check(tap.Released() == kModWin && tap.Released() == 0, "a tapped modifier is reported once");
        tap.Pressed(kModControl); tap.Used();
        Check(tap.Released() == 0, "a modifier held for a click or the wheel is not a tap");
        tap.Pressed(kModControl); tap.Pressed(kModShift);
        Check(tap.Released() == (kModControl | kModShift), "two modifiers tapped together are both reported");
        tap.Used(); tap.Reset(); tap.Pressed(kModAlt);
        Check(tap.Released() == kModAlt, "a reset forgets earlier use");
    }
    {
        WheelNotches wheel;
        Check(wheel.Add(120) == 1 && wheel.Add(-120) == -1 && wheel.Add(360) == 3, "a normal wheel gives one label per notch");
        wheel.Reset();
        Check(wheel.Add(30) == 0 && wheel.Add(30) == 0 && wheel.Add(30) == 0 && wheel.Add(30) == 1, "small steps add up to a notch");
        wheel.Reset();
        Check(wheel.Add(90) == 0 && wheel.Add(-90) == 0 && wheel.Add(-30) == -1, "a change of direction starts over");
    }
    Check(RevealsTyping('A', 0) && RevealsTyping('A', kModShift) && RevealsTyping('7', 0) && RevealsTyping(VK_SPACE, 0) &&
          RevealsTyping(VK_OEM_1, 0) && RevealsTyping(VK_NUMPAD5, 0) && RevealsTyping(VK_BACK, 0) && RevealsTyping(0xe7, 0),
          "letters, digits, symbols, Space and Backspace count as typing");
    Check(RevealsTyping('Q', kModAltGr) && RevealsTyping('Q', kModControl | kModAlt) && RevealsTyping(VK_NUMPAD1, kModAlt),
          "AltGr, Ctrl+Alt and Alt codes type characters too");
    Check(!RevealsTyping('V', kModControl) && !RevealsTyping('V', kModControl | kModShift) && !RevealsTyping('D', kModWin) &&
          !RevealsTyping('F', kModAlt) && !RevealsTyping(VK_DELETE, kModControl | kModAlt), "shortcuts do not");
    Check(!RevealsTyping(VK_RETURN, 0) && !RevealsTyping(VK_TAB, 0) && !RevealsTyping(VK_ESCAPE, 0) && !RevealsTyping(VK_LEFT, kModShift) &&
          !RevealsTyping(VK_F5, 0) && !RevealsTyping(VK_SHIFT, 0) && !RevealsTyping(VK_VOLUME_UP, 0) && !RevealsTyping(VK_CAPITAL, 0) &&
          !RevealsTyping(VK_LBUTTON, kModMouse) && !RevealsTyping(kWheelUp, kModMouse | kModControl), "nor do command keys and the mouse");
    {
        using Field = FocusedField;
        TypingGate gate;
        Check(!gate.Allows(1000), "nothing shows before a first look at the field");
        gate.Seen(Field::Plain, 1000);
        Check(!gate.Allows(990) && !gate.Allows(1010), "a key needs an answer both before and after its press");
        gate.Seen(Field::Plain, 1120);
        Check(gate.Allows(1010) && gate.Allows(1100), "typing in a normal field shows");
        gate.Seen(Field::Password, 1300);
        Check(!gate.Allows(1250) && !gate.Allows(1300), "a password field hides typing, also the letter just before it was seen");
        gate.Seen(Field::Plain, 2000);
        Check(!gate.Allows(1700) && !gate.Allows(1990), "a password's last letters stay hidden when the answer comes after the field was left");
        gate.Seen(Field::Plain, 2300);
        Check(!gate.Allows(2100) && gate.Allows(2000 + TypingGate::kPasswordMarginMs), "typing shows again a moment after the password field");
        gate.Seen(Field::Plain, 5000);
        Check(!gate.Allows(5000 - TypingGate::kFreshMs - 1) && gate.Allows(5000 - TypingGate::kFreshMs), "a late answer hides typing");
        gate.Seen(Field::Unknown, 6000);
        Check(!gate.Allows(5950), "no answer hides typing");
        gate.Seen(Field::Plain, 6100); gate.Seen(Field::Plain, 6200);
        Check(!gate.Allows(6050) && gate.Allows(6150), "and typing shows again after the next answers");
        gate.Seen(Field::Password, 7000); gate.Seen(Field::Unknown, 7100); gate.Seen(Field::Plain, 7200); gate.Seen(Field::Plain, 7400);
        Check(!gate.Allows(7250) && gate.Allows(7350), "leaving through an unknown field keeps the margin");
    }
    std::printf("RESULT %d passed, %d failed; labels and policy only, no input observation.\n", passed, failed);
    return failed ? 1 : 0;
}
