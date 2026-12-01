// the ime client for glfw's view. glfw 3.4 hands every key to the app before the ime sees it,
// drops the composing (marked) text and tells the ime there is no caret, so input methods that
// compose (vietnamese, chinese, japanese, korean) mistype. this replaces its NSTextInputClient
// methods: the composition is typed into the field and edited in place (ime.cpp), keys the ime
// takes while composing stay away from the app, and the ime reads the field around the caret
#include "../ime.hpp"
#include "imshell/text_input.hpp"
#include "imgui_internal.h"

#import <Carbon/Carbon.h>
#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>

#include <algorithm>
#include <cstdio>
#include <string>

namespace ime = imshell::detail::ime;

namespace {
    NSView* gView = nil;

    std::string utf8(id string) {
        NSString* s = [string isKindOfClass:[NSAttributedString class]] ? [string string] : string;
        return s.UTF8String ? s.UTF8String : "";
    }

    // the field as the ime sees it, in utf-16: the active InputText's text, else (an editor
    // imshell cannot read) a document holding only the composition
    struct Doc {
        std::string_view text;
        int caret = 0, selStart = 0, selEnd = 0; // bytes
        bool real = false;
    };

    Doc doc() {
        Doc d;
        if (ime::field(d.text, d.caret, d.selStart, d.selEnd)) {
            d.real = true;
            return d;
        }
        d.text = ime::text();
        d.caret = d.selStart = d.selEnd = static_cast<int>(d.text.size());
        return d;
    }

    NSRange selected() {
        const Doc d = doc();
        const int start = ime::utf16Length(d.text.substr(0, d.selStart));
        return NSMakeRange(start, ime::utf16Length(d.text.substr(d.selStart, d.selEnd - d.selStart)));
    }

    NSRange marked() {
        if (!ime::composing())
            return NSMakeRange(NSNotFound, 0);
        const Doc d = doc();
        const int caret = ime::utf16Length(d.text.substr(0, d.caret));
        const int length = ime::utf16Length(ime::text());
        return NSMakeRange(std::max(0, caret - length), length);
    }

    // an ime replacing text it did not compose (it read it with attributedSubstring): when the
    // range ends at the caret, backspace over it
    void replaceBeforeCaret(NSRange range) {
        if (range.location == NSNotFound || ime::composing())
            return;
        const Doc d = doc();
        if (!d.real)
            return;
        const int start = ime::utf16ToByte(d.text, static_cast<int>(range.location));
        const int end = ime::utf16ToByte(d.text, static_cast<int>(range.location + range.length));
        if (end == d.caret && start < end)
            ime::backspace(ime::codepoints(d.text.substr(start, end - start)));
    }

    // what the input method is doing, for the app's trace: said when the composition starts or ends, not on every update
    void noteState(const char* via) {
        static bool was = false;
        const bool now = ime::composing();
        if (now != was) {
            was = now;
            imshell::detail::inputNote("ime.state", std::string("marked=") + (now ? "true" : "false") + " len=" +
                                                       std::to_string(ime::text().size()) + " via=" + via);
        }
    }
    std::string inputSourceId() {
        NSString* id = NSTextInputContext.currentInputContext.selectedKeyboardInputSource;
        return id ? std::string(id.UTF8String) : std::string("-");
    }

    void addMethod(Class c, SEL sel, id block) {
        Method m = class_getInstanceMethod(c, sel);
        class_replaceMethod(c, sel, imp_implementationWithBlock(block), method_getTypeEncoding(m));
    }
} // namespace

namespace imshell::detail {
    void installTextInput(NSView* view) {
        gView = view;
        Class c = object_getClass(view);
        using KeyDown = void (*)(id, SEL, NSEvent*);
        static KeyDown glfwKeyDown =
            reinterpret_cast<KeyDown>(method_getImplementation(class_getInstanceMethod(c, @selector(keyDown:))));
        using Interpret = void (*)(id, SEL, NSArray*);
        static Interpret appkitInterpret = reinterpret_cast<Interpret>(
            class_getMethodImplementation([NSView class], @selector(interpretKeyEvents:)));
        static bool passedBack = false; // the ime handed the key back (doCommandBySelector)
        static bool skipIme = false;    // glfw's keyDown, without the ime seeing the key again
        addMethod(c, @selector(interpretKeyEvents:), ^(NSView* self, NSArray* events) {
          if (!skipIme)
              appkitInterpret(self, @selector(interpretKeyEvents:), events);
        });
        addMethod(c, @selector(doCommandBySelector:), ^(NSView*, SEL) {
          passedBack = true;
        });
        // while composing, the ime owns backspace, enter, arrows and escape: the app sees a key
        // only when the ime hands it back (enter or an arrow that ends the word), after the
        // composition is committed as it stands, so one press both commits and acts
        addMethod(c, @selector(keyDown:), ^(NSView* self, NSEvent* event) {
          // no main menu means no "Emoji & Symbols" item to own ctrl+cmd+space: open the picker
          // over the text input (it inserts through insertText:)
          constexpr auto kPalette = NSEventModifierFlagControl | NSEventModifierFlagCommand;
          const auto mods = event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask &
                            ~NSEventModifierFlagFunction;
          if (event.keyCode == 49 && mods == kPalette && ActiveTextKind() != TextKind::Password &&
              GImGui->PlatformImeData.WantTextInput) {
              [NSApp orderFrontCharacterPalette:nil];
              return;
          }
          if (!ime::composing()) {
              glfwKeyDown(self, @selector(keyDown:), event);
              return;
          }
          passedBack = false;
          [self interpretKeyEvents:@[ event ]];
          if (const auto code = event.keyCode; code == 36 || code == 76) { // return, keypad enter
              imshell::detail::inputNote("ime.enter", std::string(passedBack ? "handed-back" : "taken-by-ime") +
                                                         " marked_len=" + std::to_string(ime::text().size()) + " source=" + inputSourceId());
          }
          noteState("key");
          if (!passedBack)
              return;
          if (ime::composing()) {
              ime::commit(std::string(ime::text()));
              [self.inputContext discardMarkedText];
          }
          skipIme = true;
          glfwKeyDown(self, @selector(keyDown:), event);
          skipIme = false;
        });
        // the window losing the key ends a composition the input method may not end itself: a marked text left set
        // makes it take the next return as its own. gaining it says which input source is on
        [NSNotificationCenter.defaultCenter addObserverForName:NSWindowDidResignKeyNotification object:nil queue:nil
                                                    usingBlock:^(NSNotification* n) {
                                                      if (n.object != gView.window) return;
                                                      imshell::detail::inputNote("focus", "lost marked=" + std::string(ime::composing() ? "true" : "false"));
                                                      if (ime::composing()) {
                                                          ime::forget();
                                                          [gView.inputContext discardMarkedText];
                                                          noteState("focus-lost");
                                                      }
                                                    }];
        [NSNotificationCenter.defaultCenter addObserverForName:NSWindowDidBecomeKeyNotification object:nil queue:nil
                                                    usingBlock:^(NSNotification* n) {
                                                      if (n.object != gView.window) return;
                                                      imshell::detail::inputNote("focus", "gained source=" + inputSourceId());
                                                    }];
        // a click can move the caret: the composition ends where it is, before the next update
        // would edit at the new place
        [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown |
                                                      NSEventMaskOtherMouseDown
                                              handler:^NSEvent*(NSEvent* e) {
                                                if (ime::composing()) {
                                                    ime::forget();
                                                    [gView.inputContext discardMarkedText];
                                                }
                                                return e;
                                              }];
        addMethod(c, @selector(setMarkedText:selectedRange:replacementRange:),
                  ^(NSView*, id string, NSRange, NSRange replacement) {
                    if (ime::trace())
                        std::fprintf(stderr, "ime: setMarkedText \"%s\" replacing {%ld,%ld}\n",
                                     utf8(string).c_str(), (long)replacement.location, (long)replacement.length);
                    replaceBeforeCaret(replacement);
                    ime::compose(utf8(string));
                    noteState("setMarked");
                  });
        addMethod(c, @selector(unmarkText), ^(NSView*) {
          if (ime::trace())
              std::fprintf(stderr, "ime: unmarkText\n");
          ime::commit(std::string(ime::text()));
          noteState("unmark");
        });
        addMethod(c, @selector(insertText:replacementRange:), ^(NSView*, id string, NSRange replacement) {
          std::string text = utf8(string);
          if (ime::trace())
              std::fprintf(stderr, "ime: insertText \"%s\" replacing {%ld,%ld}\n", text.c_str(),
                           (long)replacement.location, (long)replacement.length);
          if (NSApp.currentEvent.modifierFlags & NSEventModifierFlagCommand)
              return; // a shortcut, not text
          // as glfw did: no control characters (C0, DEL, C1: the keys send those as key events)
          // and no function keys, which come as private-use characters (U+F700..U+F7FF)
          std::string clean;
          for (size_t i = 0; i < text.size();) {
              const auto b = static_cast<unsigned char>(text[i]);
              const size_t n = b < 0x80 ? 1 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
              const auto next = i + 1 < text.size() ? static_cast<unsigned char>(text[i + 1]) : 0;
              const bool function = n == 3 && b == 0xEF && (next & 0xFC) == 0x9C;
              const bool control = b < 0x20 || b == 0x7F || (b == 0xC2 && next >= 0x80 && next < 0xA0);
              if (!function && !control)
                  clean.append(text, i, n);
              i += n;
          }
          replaceBeforeCaret(replacement);
          ime::commit(clean);
          noteState("insert");
        });
        addMethod(c, @selector(hasMarkedText), ^BOOL(NSView*) {
          return ime::composing();
        });
        addMethod(c, @selector(markedRange), ^NSRange(NSView*) {
          return marked();
        });
        addMethod(c, @selector(selectedRange), ^NSRange(NSView*) {
          return selected();
        });
        addMethod(c, @selector(attributedSubstringForProposedRange:actualRange:),
                  ^NSAttributedString*(NSView*, NSRange range, NSRangePointer actual) {
                    const Doc d = doc();
                    NSString* all = [[NSString alloc] initWithBytes:d.text.data()
                                                             length:d.text.size()
                                                           encoding:NSUTF8StringEncoding];
                    if (!all || range.location == NSNotFound || range.location > all.length)
                        return nil;
                    range.length = std::min(range.length, all.length - range.location);
                    if (actual)
                        *actual = range;
                    return [[NSAttributedString alloc] initWithString:[all substringWithRange:range]];
                  });
        // the candidate window opens under the caret
        addMethod(c, @selector(firstRectForCharacterRange:actualRange:),
                  ^NSRect(NSView* self, NSRange range, NSRangePointer actual) {
                    if (actual)
                        *actual = range;
                    const ImGuiPlatformImeData& data = GImGui->PlatformImeData;
                    const float h = data.InputLineHeight > 0 ? data.InputLineHeight : ImGui::GetFontSize();
                    const NSRect local =
                        NSMakeRect(data.InputPos.x, self.bounds.size.height - (data.InputPos.y + h), 1, h);
                    return [self.window convertRectToScreen:[self convertRect:local toView:nil]];
                  });
        addMethod(c, @selector(characterIndexForPoint:), ^NSUInteger(NSView*, NSPoint) {
          return NSNotFound;
        });
    }

    // after the app's frame: a composition whose field went away ends where it is
    void textInputFrame() {
        if (ime::composing() && !GImGui->PlatformImeData.WantTextInput) {
            [gView.inputContext discardMarkedText];
            ime::forget();
            noteState("field-gone");
        }
        // a password field takes the keys from other apps (key loggers), as the system's own do:
        // only while it is active and the app is in front, since the hold is system-wide
        static bool secure = false;
        const bool password = GImGui->PlatformImeData.WantTextInput && NSApp.isActive &&
                              ActiveTextKind() == TextKind::Password;
        if (password != secure) {
            secure = password;
            if (secure)
                EnableSecureEventInput();
            else
                DisableSecureEventInput();
        }
        drawComposingUnderline(ime::text().c_str());
    }
} // namespace imshell::detail
