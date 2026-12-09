# Platforms

| | macOS | iOS / iPadOS | Windows | Linux | Android | Web |
|---|---|---|---|---|---|---|
| Window and loop | GLFW | UIKit (`RunUIKit`) | GLFW | GTK4, its frame clock | NativeActivity, `android_main` | Emscripten's GLFW port on a full-page canvas, the browser's animation frames |
| Graphics | Metal | Metal | Direct3D 11 | OpenGL 3.3 (`GtkGLArea`) | OpenGL ES 3 (EGL) | WebGL 2 |
| Title bar | ImGui bar, native traffic lights | none (use the navigation bar) | ImGui bar and caption buttons, snap layouts | ImGui bar, window buttons drawn by imshell in GTK's layout | ImGui strip at the top, no OS buttons | ImGui strip at the top, no OS buttons |
| Safe area (`SafeArea()`, `WorkPos`/`WorkSize`) | zero | top (status and navigation bar), bottom (the tab bar, when shown); the display stops above the home indicator and keyboard | zero | zero | top (status bar), edge to edge; the display stops at the navigation bar, side cutouts and keyboard | zero |
| Native views | `NSView` | `UIView` | child `HWND` (WinUI islands with `IMSHELL_WINUI`) | `GtkWidget` (overlay) | — | — |
| Text input | input methods inline (`NSTextInputClient` on GLFW's view), candidate window at the caret | `UITextInput` (input methods, soft keyboard) | input methods inline (`WM_IME_COMPOSITION` in the shell's window procedure), candidate window under the line | `GtkIMContext`: IBus, Fcitx, dead keys, compose sequences | an `InputConnection` through the activity (suggestions, composing, swipe typing), hardware keys | a hidden `<textarea>` at the caret: input methods, dead keys, the phone's keyboard |
| Field kinds (`SetTextKind`) | secure input for passwords | keyboard and content type per kind | — | input purpose and hints | input type per kind | textarea attributes per kind |
| Touch (`src/touch.cpp`) | — | tap, long press, pan that scrolls and coasts, locked to its main axis (gesture recognizers) | — | — | tap, long press, swipe that scrolls and coasts, locked to its main axis, hold-then-drag for widgets | the same as Android, from the canvas's touch events |
| Opened and dropped files | `openFile` | — | `openFile` (dropped) | `openFile` (dropped) | — (`PickFile` copies one in) | — |
| Drag over (`DragActive()`, `DragPosition()`) | yes | — | yes (an OLE drop target) | yes | — | — |
| File dialogs | NFD | document picker | NFD | NFD | document picker | — (the callbacks never run yet) |
| Skips identical frames | yes | yes | no | no | no | yes |
| Colour emoji (`AddFont`, `MergeEmoji`) | CoreText | CoreText | DirectWrite + Direct2D, Segoe UI Emoji | FreeType + Noto Color Emoji (FreeType from the system) | FreeType + Noto Color Emoji, when the build has FreeType (the NDK has none) | — |
| Clipboard (`Clipboard::Read`, `Write`) | every format with a mime type (NSPasteboard) | every format with a mime type (UIPasteboard) | text, HTML, RTF, PNG (and bitmaps as PNG), files, formats registered under a mime type | every format with a mime type (GdkClipboard) | text, HTML, URLs; pictures read, not written | text |
| Haptics (`PlayHaptic`) | Force Touch trackpad | taptic engine | — | — | vibrator | — |
| Notifications and badge (`notifications.hpp`) | notification center (signed `.app`), Dock badge | notification center, home screen badge | toasts, taskbar overlay badge | D-Bus daemon, Unity launcher badge | `NotificationManager` (API 33 prompt), no badge | `Notification` API, Badging API |
| Tray icon (`tray.hpp`) | menu bar item (`NSStatusItem`) | — | notification area icon (`Shell_NotifyIcon`) | StatusNotifierItem (KDE, GNOME with AppIndicator; stock GNOME shows none, `tray::Available()` is false) | — | — |
| Auto-update (`IMSHELL_UPDATER`) | Sparkle | — (App Store) | WinSparkle; or staged by the installer and swapped in after exit | AppImage swap, SHA-256 checked | — (the store) | — (reload the page) |

FreeBSD builds the Linux column: the same GTK4 shell, with the system's gtk4 and libepoxy packages.

## Keyboard shortcuts

On macOS, the key equivalents of GLFW's default menu bar (⌘Q quit, ⌘H hide, ⌘M minimize) are handled by AppKit before a key reaches ImGui, so they work in every imshell app and an app can't take them over. Every other key goes to ImGui.

On Windows, Alt+F4 closes the window and Alt+Space opens the window menu (both handled by Windows itself); Windows+arrow snaps the window. Every other key goes to ImGui.

On Linux, the window manager keeps its own shortcuts (Super, Alt+F4, Alt+drag and so on); Tab goes to ImGui, not GTK's focus chain. Every other key goes to ImGui.

## Differences worth knowing

- **Points, not pixels:** on macOS and iOS (and dp on Android), sizes in `Config` and ImGui coordinates are in points and imshell sets `DisplayFramebufferScale` for the display. On Windows they are pixels, as GLFW reports them there, so `titleBarHeight` is in pixels too. On Linux they are GTK's logical pixels, scaled like points.
- **Title bar on iOS:** there is no window to drag; `TitleBarHeight()` is 0 and `BeginTitleBar()` draws nothing, so shared code needs no `#if`. Use the `UINavigationController` bar of `ImShellViewController` for native chrome instead.
- **Title bar on Android:** `BeginTitleBar` gives a plain ImGui strip `titleBarHeight` dp tall at the top (with `Config::titleBar`); nothing drags it.
- **Fullscreen on macOS:** the system title bar slides down over yours; see [Title bar](title-bar.md#fullscreen).
- **Web:** single threaded (no `std::thread`), so it runs on any static host; threads would need cross-origin isolation headers. `DataDir` is Emscripten's in-memory file system, so `imgui.ini` and anything else written there is gone on reload. There are no native views or file dialogs yet, and `Run` never returns: the page is the app.
