#pragma once

#include <cstdint>

// what a text field holds, so the system keyboard and input method offer what fits it: spell
// check and autocorrect for prose, the code from a text message for a one-time code, password
// autofill and secure input for a password. call right after an InputText or
// InputTextMultiline, every frame it is drawn; a field without a call is code and keeps what
// the platform did before kinds existed. an InputText with ImGuiInputTextFlags_Password is a
// password without a call. TextEditor is always code. what each platform does with it:
// docs/platform-shell.md
namespace imshell {
    enum class TextKind : std::uint8_t {
        Code,        // the default: typed as is
        Prose,       // sentences: spell check, autocorrect, capitals, the full keyboard
        OneTimeCode, // digits, filled from a text message where the system can
        Password,    // never read, never learned, autofilled where the system can
    };

    // for the item just submitted (ImGui::GetItemID())
    void SetTextKind(TextKind kind);
    // the active field's kind
    TextKind ActiveTextKind();
} // namespace imshell

namespace imshell {
    // where the keyboard and input method path says what it does that is hard to see from a frame: a
    // composition starting or ending, the window gaining or losing the key, a held key that the
    // system no longer holds, a return the input method took. `what` is a short name, `detail` a
    // line of key=value. one sink for the app (the trace log); null (the default) says nothing
    using InputDiagnostics = void (*)(const char* what, const char* detail);
    void SetInputDiagnostics(InputDiagnostics sink);
} // namespace imshell
