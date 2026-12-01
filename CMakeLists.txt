cmake_minimum_required(VERSION 3.23)
project(imshell LANGUAGES CXX)

# glfw is the window layer on macOS and Windows: use an installed one (vcpkg, brew), else fetch it,
# so a render-only project needs no package manager
option(IMSHELL_FETCH_GLFW "always build glfw from source (static), ignoring an installed one: for a binary that is handed to other machines" OFF)
macro(imshell_find_glfw)
    if(NOT IMSHELL_FETCH_GLFW)
        find_package(glfw3 CONFIG QUIET)
    endif()
    if(NOT TARGET glfw AND NOT TARGET glfw3::glfw)
        include(FetchContent)
        set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
        set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(imshell_glfw GIT_REPOSITORY https://github.com/glfw/glfw.git GIT_TAG 3.4 GIT_SHALLOW TRUE)
        FetchContent_MakeAvailable(imshell_glfw)
    endif()
endmacro()

# dear imgui and the libraries on it are submodules in external/ (git submodule update --init
# --recursive); a host may set these to its own copies. the host still compiles imgui core once,
# from IMSHELL_IMGUI_DIR: a second copy of imgui's statics would silently split the context
set(IMSHELL_EXTERNAL ${CMAKE_CURRENT_SOURCE_DIR}/external)
set(IMSHELL_IMGUI_DIR "" CACHE PATH "Dear ImGui source folder (imgui.h, imconfig.h)")
if(NOT IMSHELL_IMGUI_DIR)
    set(IMSHELL_IMGUI_DIR ${IMSHELL_EXTERNAL}/imgui CACHE PATH "Dear ImGui source folder (imgui.h, imconfig.h)" FORCE)
endif()
if(NOT EXISTS ${IMSHELL_IMGUI_DIR}/imgui.h)
    message(FATAL_ERROR "imshell: no imgui.h in ${IMSHELL_IMGUI_DIR}; run git submodule update --init --recursive, or set IMSHELL_IMGUI_DIR")
endif()
# the test engine's sources, for a host to compile with its imgui (IMGUI_ENABLE_TEST_ENGINE)
set(IMSHELL_TEST_ENGINE_DIR ${IMSHELL_EXTERNAL}/imgui_test_engine/imgui_test_engine CACHE PATH "imgui_test_engine sources")
set(IMSHELL_NODE_EDITOR_DIR ${IMSHELL_EXTERNAL}/imgui-node-editor CACHE PATH "imgui-node-editor sources, for imshell::node_editor")

add_library(imshell STATIC
    src/activity.cpp
    src/alert.cpp
    src/clipboard.cpp
    src/app.cpp
    src/data_dir.cpp
    src/animation.cpp
    src/button.cpp
    src/embedded.cpp
    src/fonts.cpp
    src/icons.cpp
    src/frame_skip.cpp
    src/ime.cpp
    src/image.cpp
    src/select.cpp
    src/resizable.cpp
    src/spinner.cpp
    src/text.cpp
    src/themes.cpp
    src/toggle_button.cpp
)
add_library(imshell::imshell ALIAS imshell)
if(NOT APPLE OR IOS)
    target_sources(imshell PRIVATE src/system_theme_none.cpp)
endif()

# 32-bit characters in imgui: emoji and other text past U+FFFF (16-bit ImWchar shows them as
# "?"). it changes imgui's structs, so every file that includes imgui.h must see it: the
# host's own imgui sources get it through linking imshell
target_compile_definitions(imshell PUBLIC IMGUI_USE_WCHAR32)
add_compile_definitions(IMGUI_USE_WCHAR32) # imshell's own targets that do not link it (tests)

# colour emoji merged into AddFont's font: coretext on apple; directwrite with Segoe UI Emoji on
# windows; freetype with the system's colour font (Noto Color Emoji) on linux and android when
# freetype is found; none on the web yet
target_sources(imshell PRIVATE src/emoji_glyph.cpp)
if(APPLE)
    target_sources(imshell PRIVATE src/apple/emoji.mm)
    set_source_files_properties(src/apple/emoji.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
    target_link_libraries(imshell PUBLIC "-framework CoreText")
elseif(WIN32)
    target_sources(imshell PRIVATE src/windows/emoji.cpp)
    target_link_libraries(imshell PRIVATE dwrite d2d1)
elseif((ANDROID OR UNIX) AND NOT EMSCRIPTEN)
    find_package(Freetype QUIET)
    if(FREETYPE_FOUND)
        target_sources(imshell PRIVATE src/emoji_freetype.cpp)
        target_link_libraries(imshell PRIVATE Freetype::Freetype)
    else()
        message(STATUS "imshell: no freetype, so no colour emoji")
        target_sources(imshell PRIVATE src/emoji_none.cpp)
    endif()
else()
    target_sources(imshell PRIVATE src/emoji_none.cpp)
endif()

# native icons as glyphs (imshell/icons.hpp): SF Symbols on apple, the icon theme on linux, a bundled Material Symbols font on android, Segoe Fluent Icons on windows;
# elsewhere none yet, and Icon() returns the host's fallback
if(APPLE)
    target_sources(imshell PRIVATE src/apple/icons.mm src/apple/motion.mm)
    set(IMSHELL_MOTION_SOURCES src/animation.cpp src/apple/motion.mm)
    set_source_files_properties(src/apple/icons.mm src/apple/motion.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
elseif(ANDROID AND FREETYPE_FOUND) # a bundled icon font through freetype (the system has none)
    target_sources(imshell PRIVATE src/android/icons.cpp src/motion_none.cpp)
    set(IMSHELL_MOTION_SOURCES src/animation.cpp src/motion_none.cpp)
elseif(UNIX AND NOT ANDROID AND NOT EMSCRIPTEN)
    target_sources(imshell PRIVATE src/linux/icons.cpp src/motion_none.cpp)
    set(IMSHELL_MOTION_SOURCES src/animation.cpp src/motion_none.cpp)
else()
    if(WIN32)
        target_sources(imshell PRIVATE src/windows/icons.cpp)
    else()
        target_sources(imshell PRIVATE src/icons_none.cpp)
    endif()
    target_sources(imshell PRIVATE src/motion_none.cpp)
    set(IMSHELL_MOTION_SOURCES src/animation.cpp src/motion_none.cpp)
endif()

# WinUI 3 on windows (imshell/winui.hpp): the native controls in WinUI, and what a host's own WinUI views
# use. fetches nuget packages at configure time; at run time needs the Windows App Runtime installed
option(IMSHELL_WINUI "native views and controls in WinUI 3 on windows" OFF)

# native controls (imshell/native_controls.hpp): the os's switch, segmented control and pop-up through
# NativeView on apple and linux (gtk); imshell's own widgets elsewhere until a platform has a backend
target_sources(imshell PRIVATE src/native_controls.cpp)
if(APPLE)
    target_sources(imshell PRIVATE src/apple/native_controls.mm)
    set_source_files_properties(src/apple/native_controls.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
elseif(UNIX AND NOT ANDROID AND NOT EMSCRIPTEN)
    target_sources(imshell PRIVATE src/linux/native_controls.cpp)
elseif(WIN32 AND IMSHELL_WINUI)
    include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/ImShellWinUI.cmake)
    imshell_winui(imshell)
    target_compile_definitions(imshell PUBLIC IMSHELL_WINUI=1)
    target_sources(imshell PRIVATE src/windows/winui.cpp src/windows/native_controls.cpp)
else()
    target_sources(imshell PRIVATE src/native_controls_none.cpp)
endif()

# native context menus (imshell/native_menu.hpp): an NSMenu on macos, a UIMenu on ios, TrackPopupMenu on
# windows, a GtkPopoverMenu on linux; elsewhere imshell's own menu
target_sources(imshell PRIVATE src/native_menu.cpp)
if(APPLE AND NOT IOS)
    target_sources(imshell PRIVATE src/macos/native_menu.mm)
    set_source_files_properties(src/macos/native_menu.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
elseif(IOS)
    target_sources(imshell PRIVATE src/ios/native_menu.mm)
    set_source_files_properties(src/ios/native_menu.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
elseif(WIN32)
    target_sources(imshell PRIVATE src/windows/native_menu.cpp)
elseif(UNIX AND NOT ANDROID AND NOT EMSCRIPTEN)
    target_sources(imshell PRIVATE src/linux/native_menu.cpp)
else()
    target_sources(imshell PRIVATE src/native_menu_none.cpp)
endif()

# vibrancy (imshell/vibrancy.hpp): an NSVisualEffectView region behind the imgui layer on macos; elsewhere
# the host keeps its opaque sidebar
if(APPLE AND NOT IOS)
    target_sources(imshell PRIVATE src/macos/vibrancy.mm)
    set_source_files_properties(src/macos/vibrancy.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
else()
    target_sources(imshell PRIVATE src/vibrancy_none.cpp)
endif()

# optional components (imshell/components.hpp): a host links imshell::components to use them
add_library(imshell_components STATIC src/components.cpp)
add_library(imshell::components ALIAS imshell_components)
target_link_libraries(imshell_components PUBLIC imshell)

# optional code editor (imshell/editor.hpp): a host links imshell::editor to use it
add_library(imshell_editor STATIC src/editor.cpp)
add_library(imshell::editor ALIAS imshell_editor)
target_link_libraries(imshell_editor PUBLIC imshell)

# optional animation engine (imshell/anim.hpp) through ImAnim: the submodule, or another folder in
# IMSHELL_IMANIM_DIR. a host links imshell::anim; only im_anim.cpp is built (not its demos)
set(IMSHELL_IMANIM_DIR ${IMSHELL_EXTERNAL}/imanim CACHE PATH "ImAnim source folder, for imshell::anim")
if(EXISTS ${IMSHELL_IMANIM_DIR}/im_anim.cpp)
    add_library(imshell_anim STATIC src/anim.cpp ${IMSHELL_IMANIM_DIR}/im_anim.cpp)
    add_library(imshell::anim ALIAS imshell_anim)
    target_include_directories(imshell_anim PUBLIC ${IMSHELL_IMANIM_DIR})
    target_link_libraries(imshell_anim PUBLIC imshell)
endif()

# optional markdown (imshell/markdown.hpp) through imgui_rich_md: the submodule, another folder in
# IMSHELL_RICH_MD_DIR, or the host's own imgui_rich_md target added before imshell
set(IMSHELL_RICH_MD_DIR ${IMSHELL_EXTERNAL}/imgui_rich_md CACHE PATH "imgui_rich_md source folder, for imshell::markdown")
if(EXISTS ${IMSHELL_RICH_MD_DIR}/CMakeLists.txt AND NOT TARGET imgui_rich_md)
    # it links a target named imgui; the host compiles imgui, so headers only
    if(NOT TARGET imgui)
        add_library(imgui INTERFACE)
        target_include_directories(imgui INTERFACE ${IMSHELL_IMGUI_DIR})
    endif()
    set(IMGUI_RICHMD_STB_IMAGE_IMPLEMENTATION OFF CACHE BOOL "" FORCE) # src/image.cpp has it
    add_subdirectory(${IMSHELL_RICH_MD_DIR} ${CMAKE_CURRENT_BINARY_DIR}/imgui_rich_md EXCLUDE_FROM_ALL)
endif()
if(TARGET imgui_rich_md)
    add_library(imshell_markdown STATIC src/markdown.cpp)
    add_library(imshell::markdown ALIAS imshell_markdown)
    target_link_libraries(imshell_markdown PUBLIC imshell_editor PRIVATE imgui_rich_md)
    target_compile_definitions(imgui_rich_md PUBLIC IMGUI_USE_WCHAR32)
endif()

# optional video (imshell/video.hpp): imgui to an mp4 with no window. the frame helpers are header
# only; the renderer is metal on apple, an EGL one on linux, direct3d 11 on windows
if(APPLE)
    add_library(imshell_video STATIC src/video/metal.mm src/video/ffmpeg.cpp src/video/audio.cpp)
    add_library(imshell::video ALIAS imshell_video)
    set_source_files_properties(src/video/metal.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
    target_link_libraries(imshell_video PUBLIC imshell "-framework AVFoundation" "-framework CoreMedia"
        "-framework CoreVideo" "-framework Metal" "-framework ImageIO" "-framework CoreGraphics" "-framework Foundation")
elseif(UNIX AND NOT ANDROID AND NOT EMSCRIPTEN AND NOT IOS) # linux: desktop GL on an EGL pbuffer (mesa llvmpipe works with no gpu), ffmpeg encodes
    add_library(imshell_video STATIC src/video/generic.cpp src/video/egl.cpp src/video/png.cpp src/video/ffmpeg.cpp src/video/audio.cpp src/video/preview.cpp)
    add_library(imshell::video ALIAS imshell_video)
    target_link_libraries(imshell_video PUBLIC imshell PkgConfig::IMSHELL_EPOXY)
elseif(WIN32) # direct3d 11 offscreen (warp with no gpu), ffmpeg encodes
    add_library(imshell_video STATIC src/video/generic.cpp src/video/d3d11.cpp src/video/png.cpp src/video/ffmpeg.cpp src/video/audio.cpp src/video/mf.cpp src/video/preview.cpp)
    add_library(imshell::video ALIAS imshell_video)
    target_compile_definitions(imshell_video PRIVATE NOMINMAX)
    target_link_libraries(imshell_video PUBLIC imshell d3d11 dxgi mfplat mfreadwrite mfuuid ole32)
endif()
if(TARGET imshell_video)
    target_sources(imshell_video PRIVATE src/video/cli.cpp src/video/check.cpp src/video/footage.cpp) # the command line and the checks, over the public api only
    # imshell-video: the command line over a scene written in JavaScript (quickjs-ng, fetched at a pinned tag), so a video needs no compiler
    option(IMSHELL_VIDEO_JS "build imshell-video, which runs a scene.js through the video command line" OFF)
    if(IMSHELL_VIDEO_JS)
        include(FetchContent)
        include(cmake/ImShellEmbed.cmake)
        FetchContent_Declare(imshell_quickjs GIT_REPOSITORY https://github.com/quickjs-ng/quickjs.git GIT_TAG v0.9.0 GIT_SHALLOW TRUE)
        FetchContent_GetProperties(imshell_quickjs)
        if(NOT imshell_quickjs_POPULATED)
            FetchContent_Populate(imshell_quickjs)
            add_subdirectory(${imshell_quickjs_SOURCE_DIR} ${imshell_quickjs_BINARY_DIR} EXCLUDE_FROM_ALL)
        endif()
        imshell_embed_fonts(${CMAKE_CURRENT_SOURCE_DIR}/assets/video-fonts)
        file(GLOB IMSHELL_VIDEO_IMGUI ${IMSHELL_IMGUI_DIR}/imgui*.cpp)
        add_executable(imshell-video src/video/js_main.cpp src/video/js.cpp src/video/svg_path.cpp ${EMBEDDED_FONTS_FILE} ${IMSHELL_VIDEO_IMGUI})
        target_link_libraries(imshell-video PRIVATE imshell_video qjs)
    endif()
endif()

# optional node editor (imshell/node_editor.hpp): imgui-node-editor, themed
if(EXISTS ${IMSHELL_NODE_EDITOR_DIR}/imgui_node_editor.cpp)
    add_library(imshell_node_editor STATIC src/node_editor.cpp
        ${IMSHELL_NODE_EDITOR_DIR}/imgui_node_editor.cpp
        ${IMSHELL_NODE_EDITOR_DIR}/imgui_node_editor_api.cpp
        ${IMSHELL_NODE_EDITOR_DIR}/crude_json.cpp
        ${IMSHELL_NODE_EDITOR_DIR}/imgui_canvas.cpp)
    add_library(imshell::node_editor ALIAS imshell_node_editor)
    target_include_directories(imshell_node_editor PUBLIC ${IMSHELL_NODE_EDITOR_DIR})
    target_link_libraries(imshell_node_editor PUBLIC imshell)
endif()

# the platform shell. imgui core stays the host's; its platform backends are ours
if(EMSCRIPTEN) # before UNIX, which emscripten's toolchain also sets
    target_sources(imshell PRIVATE
        src/web/app.cpp
        src/haptics_none.cpp
        src/web/notifications.cpp
        src/web/text_input.cpp
        src/touch.cpp
        src/native_view.cpp
        ${IMSHELL_IMGUI_DIR}/backends/imgui_impl_glfw.cpp
        ${IMSHELL_IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
    )
    # glfw on a canvas (emscripten's contrib port: hidpi, resizing, clipboard), webgl2
    target_compile_options(imshell PUBLIC --use-port=contrib.glfw3)
    target_link_options(imshell PUBLIC --use-port=contrib.glfw3 -sMAX_WEBGL_VERSION=2 -sMIN_WEBGL_VERSION=2
                                      -sALLOW_MEMORY_GROWTH=1)
elseif(IOS)
    target_sources(imshell PRIVATE src/ios/app.mm src/ios/file_dialog.mm src/ios/clipboard.mm src/apple/haptics.mm src/apple/native_view.mm src/native_view.cpp src/touch.cpp src/apple/notifications.mm
                                  ${IMSHELL_IMGUI_DIR}/backends/imgui_impl_metal.mm)
    set_source_files_properties(src/ios/app.mm src/ios/file_dialog.mm src/ios/clipboard.mm src/apple/haptics.mm src/apple/native_view.mm src/apple/notifications.mm
                                PROPERTIES COMPILE_OPTIONS -fobjc-arc)
    target_link_libraries(imshell PUBLIC "-framework UIKit" "-framework Metal" "-framework MetalKit"
        "-framework QuartzCore" "-framework Foundation" "-framework UniformTypeIdentifiers"
        "-framework UserNotifications")
elseif(APPLE)
    imshell_find_glfw()
    target_sources(imshell PRIVATE
        src/macos/app.mm
        src/macos/metal_backend.mm
        src/macos/native_button.mm
        src/macos/clipboard.mm
        src/macos/text_input.mm
        src/macos/tray.mm
        src/macos/system_theme.mm
        src/apple/notifications.mm
        src/apple/haptics.mm
        src/apple/native_view.mm
        src/native_view.cpp
        ${IMSHELL_IMGUI_DIR}/backends/imgui_impl_glfw.cpp
        ${IMSHELL_IMGUI_DIR}/backends/imgui_impl_metal.mm
    )
    # arc for both: they share MetalBackend, whose id members must be owned one way
    set_source_files_properties(src/macos/app.mm src/macos/metal_backend.mm src/macos/native_button.mm
                                src/macos/clipboard.mm src/macos/text_input.mm src/macos/tray.mm src/macos/system_theme.mm src/apple/notifications.mm src/apple/haptics.mm src/apple/native_view.mm
                                PROPERTIES COMPILE_OPTIONS -fobjc-arc)
    target_link_libraries(imshell PUBLIC glfw
        "-framework Metal" "-framework QuartzCore" "-framework AppKit" "-framework Carbon" "-framework Foundation"
        "-framework ImageIO" "-framework CoreGraphics" "-framework UniformTypeIdentifiers"
        "-framework UserNotifications")
elseif(WIN32)
    imshell_find_glfw()
    target_sources(imshell PRIVATE
        src/windows/app.cpp
        src/windows/clipboard.cpp
        src/windows/dx11_backend.cpp
        src/windows/native_view.cpp
        src/haptics_none.cpp
        src/windows/notifications.cpp
        src/windows/text_input.cpp
        src/windows/tray.cpp
        src/native_view.cpp
        ${IMSHELL_IMGUI_DIR}/backends/imgui_impl_glfw.cpp
        ${IMSHELL_IMGUI_DIR}/backends/imgui_impl_dx11.cpp
    )
    target_compile_definitions(imshell PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(imshell PUBLIC glfw d3d11 dxgi dwmapi shell32 shlwapi ole32 windowscodecs windowsapp imm32)
elseif(ANDROID)
    # NativeActivity through the ndk's glue; its entry point must survive static linking
    enable_language(C)
    set(IMSHELL_GLUE_DIR ${ANDROID_NDK}/sources/android/native_app_glue)
    target_sources(imshell PRIVATE
        src/android/app.cpp
        src/android/file_dialog.cpp
        src/android/notifications.cpp
        src/touch.cpp
        src/native_view.cpp
        ${IMSHELL_GLUE_DIR}/android_native_app_glue.c
        ${IMSHELL_IMGUI_DIR}/backends/imgui_impl_android.cpp
        ${IMSHELL_IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
    )
    target_include_directories(imshell PUBLIC ${IMSHELL_GLUE_DIR})
    target_link_libraries(imshell PUBLIC android EGL GLESv3 log)
    target_link_options(imshell INTERFACE -u ANativeActivity_onCreate)
    include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/ImShellAndroid.cmake)
elseif(UNIX)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(IMSHELL_GTK4 REQUIRED IMPORTED_TARGET gtk4)
    pkg_check_modules(IMSHELL_EPOXY REQUIRED IMPORTED_TARGET epoxy)
    target_sources(imshell PRIVATE
        src/linux/app.cpp
        src/linux/clipboard.cpp
        src/linux/notifications.cpp
        src/linux/tray.cpp
        src/haptics_none.cpp
        src/native_view.cpp
        ${IMSHELL_IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
    )
    target_link_libraries(imshell PUBLIC PkgConfig::IMSHELL_GTK4 PkgConfig::IMSHELL_EPOXY)
endif()

# desktop file dialogs: native file dialog extended (vcpkg nativefiledialog-extended). a host that only
# renders (video tools) can turn them off and not need the package: dialogs then never open
option(IMSHELL_FILE_DIALOGS "desktop file dialogs through nativefiledialog-extended" ON)
if(NOT IOS AND NOT ANDROID AND NOT EMSCRIPTEN)
    if(IMSHELL_FILE_DIALOGS)
        find_package(nfd CONFIG REQUIRED)
        target_sources(imshell PRIVATE src/file_dialog_nfd.cpp)
        target_link_libraries(imshell PUBLIC nfd::nfd)
    else()
        target_sources(imshell PRIVATE src/file_dialog_none.cpp)
    endif()
endif()

# auto-update (imshell/updater.hpp). sparkle (macos) and winsparkle (windows) are downloaded at
# configure time unless the host brings its own (IMSHELL_SPARKLE_FRAMEWORK, a WinSparkle target);
# imshell_app() (at the end) ships them with the app. on linux imshell finds httplib, nlohmann_json and openssl
option(IMSHELL_UPDATER "auto-update through sparkle, winsparkle or an appimage swap" OFF)
set(IMSHELL_SPARKLE_FRAMEWORK "" CACHE PATH "macos: Sparkle.framework (empty: downloaded)")
if(NOT IMSHELL_UPDATER OR IOS OR ANDROID OR EMSCRIPTEN)
    target_sources(imshell PRIVATE src/updater_none.cpp)
elseif(APPLE)
    if(NOT IMSHELL_SPARKLE_FRAMEWORK)
        include(FetchContent)
        FetchContent_Declare(imshell_sparkle
            URL https://github.com/sparkle-project/Sparkle/releases/download/2.9.1/Sparkle-2.9.1.tar.xz
            URL_HASH SHA256=c0dde519fd2a43ddfc6a1eb76aec284d7d888fe281414f9177de3164d98ba4c7
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
        FetchContent_MakeAvailable(imshell_sparkle)
        set(IMSHELL_SPARKLE_FRAMEWORK ${imshell_sparkle_SOURCE_DIR}/Sparkle.framework CACHE PATH "" FORCE)
    endif()
    target_sources(imshell PRIVATE src/macos/updater.mm)
    set_source_files_properties(src/macos/updater.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
    target_include_directories(imshell PRIVATE "${IMSHELL_SPARKLE_FRAMEWORK}/Headers")
    target_link_libraries(imshell PUBLIC "${IMSHELL_SPARKLE_FRAMEWORK}")
elseif(WIN32)
    if(NOT TARGET WinSparkle)
        include(FetchContent)
        FetchContent_Declare(imshell_winsparkle
            URL https://github.com/vslavik/winsparkle/releases/download/v0.9.2/WinSparkle-0.9.2.zip
            URL_HASH SHA256=2a5facf5a22056edf7afc4d0a4bf05620b7aa7cc1619c3078b281e374cdb9996
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
        FetchContent_MakeAvailable(imshell_winsparkle)
        add_library(WinSparkle SHARED IMPORTED GLOBAL)
        set_target_properties(WinSparkle PROPERTIES
            IMPORTED_IMPLIB ${imshell_winsparkle_SOURCE_DIR}/x64/Release/WinSparkle.lib
            IMPORTED_LOCATION ${imshell_winsparkle_SOURCE_DIR}/x64/Release/WinSparkle.dll
            INTERFACE_INCLUDE_DIRECTORIES ${imshell_winsparkle_SOURCE_DIR}/include)
    endif()
    target_sources(imshell PRIVATE src/windows/updater.cpp src/staged_update.cpp)
    target_link_libraries(imshell PUBLIC WinSparkle)
    # a staged update's helper (updater::Config::stageArguments): the host ships it as
    # tools\imshell-update.exe; no imgui, so it is small
    add_executable(imshell_update_helper WIN32 src/windows/update_helper.cpp src/staged_update.cpp)
    set_target_properties(imshell_update_helper PROPERTIES OUTPUT_NAME imshell-update)
    target_compile_features(imshell_update_helper PRIVATE cxx_std_20)
    target_link_libraries(imshell_update_helper PRIVATE shell32 user32)
else()
    find_package(httplib CONFIG REQUIRED)
    find_package(nlohmann_json CONFIG REQUIRED)
    find_package(OpenSSL REQUIRED)
    target_sources(imshell PRIVATE src/linux/updater.cpp)
    target_link_libraries(imshell PRIVATE httplib::httplib nlohmann_json::nlohmann_json
                                         OpenSSL::SSL OpenSSL::Crypto)
endif()

target_compile_features(imshell PUBLIC cxx_std_20)
target_include_directories(imshell PUBLIC include ${IMSHELL_IMGUI_DIR} ${IMSHELL_IMGUI_DIR}/backends
                                  PRIVATE third_party)

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/ImShellEmbed.cmake)

# examples are hosts too: each compiles its own imgui core
option(IMSHELL_BUILD_EXAMPLES "Build the examples" OFF)
if(IMSHELL_BUILD_EXAMPLES AND NOT IOS)
    file(GLOB IMSHELL_IMGUI_CORE ${IMSHELL_IMGUI_DIR}/imgui*.cpp)
    if(ANDROID)
        add_library(imshell_hello SHARED examples/hello/main.cpp examples/hello/native_android.cpp ${IMSHELL_IMGUI_CORE})
        imshell_android_apk(imshell_hello PACKAGE io.imshell.hello LABEL "Hello imshell"
                            PERMISSIONS android.permission.POST_NOTIFICATIONS)
    elseif(EMSCRIPTEN) # hello.html (+ .js, .wasm); serve the folder
        add_executable(imshell_hello examples/hello/main.cpp examples/hello/native_web.cpp ${IMSHELL_IMGUI_CORE})
        set_target_properties(imshell_hello PROPERTIES SUFFIX .html)
        target_link_options(imshell_hello PRIVATE --shell-file ${CMAKE_CURRENT_SOURCE_DIR}/examples/web_shell.html)
    elseif(APPLE)
        add_executable(imshell_hello examples/hello/main.cpp examples/hello/native_macos.mm ${IMSHELL_IMGUI_CORE})
        set_source_files_properties(examples/hello/native_macos.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
    elseif(WIN32)
        add_executable(imshell_hello examples/hello/main.cpp examples/hello/native_windows.cpp ${IMSHELL_IMGUI_CORE})
        target_link_libraries(imshell_hello PRIVATE comctl32)
        if(IMSHELL_WINUI) # the native views in WinUI 3 (see IMSHELL_WINUI above)
            imshell_winui(imshell_hello)
            imshell_winui_runtime(imshell_hello)
        endif()
    else()
        add_executable(imshell_hello examples/hello/main.cpp examples/hello/native_linux.cpp ${IMSHELL_IMGUI_CORE})
    endif()
    target_link_libraries(imshell_hello PRIVATE imshell)
    if(TARGET imshell_video)
        add_executable(imshell_video_demo examples/video/main.cpp ${IMSHELL_IMGUI_CORE})
        target_link_libraries(imshell_video_demo PRIVATE imshell_video)
        add_executable(imshell_video_bench examples/video/bench.cpp ${IMSHELL_IMGUI_CORE})
        target_link_libraries(imshell_video_bench PRIVATE imshell_video)
        if(NOT ANDROID AND NOT EMSCRIPTEN) # the README's pictures: the gallery drawn offscreen
            add_executable(imshell_screenshots examples/screenshots/main.cpp ${IMSHELL_IMGUI_CORE})
            target_link_libraries(imshell_screenshots PRIVATE imshell_video imshell_components imshell_editor)
            add_executable(imshell_intro examples/intro/main.cpp ${IMSHELL_IMGUI_CORE})
            target_link_libraries(imshell_intro PRIVATE imshell_video imshell_components imshell_editor)
        endif()
    endif()
    # the components gallery; on the web it is the site's demo
    if(NOT ANDROID)
        add_executable(imshell_gallery examples/gallery/main.cpp ${IMSHELL_IMGUI_CORE})
        target_link_libraries(imshell_gallery PRIVATE imshell_components imshell_editor)
        if(WIN32 AND IMSHELL_WINUI)
            imshell_winui_runtime(imshell_gallery)
        endif()
        if(EMSCRIPTEN)
            set_target_properties(imshell_gallery PROPERTIES SUFFIX .html)
            target_link_options(imshell_gallery PRIVATE --shell-file ${CMAKE_CURRENT_SOURCE_DIR}/examples/web_shell.html)
        endif()
    endif()
endif()

# ReadText and WriteText through imgui's hooks where the shell fills them (and Read and Write
# on the web, text only)
if(NOT APPLE)
    target_sources(imshell PRIVATE src/clipboard_text.cpp)
endif()

# the touch engine's test: a bare imgui context, no platform
option(IMSHELL_BUILD_TESTS "Build the tests" OFF)
if(IMSHELL_BUILD_TESTS)
    enable_testing()
    file(GLOB IMSHELL_TEST_IMGUI ${IMSHELL_IMGUI_DIR}/imgui*.cpp)
    add_executable(imshell_touch_test tests/touch_test.cpp src/touch.cpp ${IMSHELL_TEST_IMGUI})
    target_include_directories(imshell_touch_test PRIVATE src ${IMSHELL_IMGUI_DIR})
    target_compile_features(imshell_touch_test PRIVATE cxx_std_20)
    add_test(NAME imshell_touch_test COMMAND imshell_touch_test)
    add_executable(imshell_video_test tests/video_test.cpp src/video/audio.cpp)
    target_include_directories(imshell_video_test PRIVATE include src/video)
    target_compile_features(imshell_video_test PRIVATE cxx_std_20)
    add_test(NAME imshell_video_test COMMAND imshell_video_test)
    # the portable layer over a fake rasterizer: runs on any machine with no gpu
    add_executable(imshell_video_generic_test tests/video_generic_test.cpp src/video/generic.cpp src/video/png.cpp
                   src/video/ffmpeg.cpp src/video/audio.cpp src/video/cli.cpp src/video/check.cpp ${IMSHELL_TEST_IMGUI})
    target_include_directories(imshell_video_generic_test PRIVATE include src/video ${IMSHELL_IMGUI_DIR})
    target_compile_features(imshell_video_generic_test PRIVATE cxx_std_20)
    if(WIN32)
        target_sources(imshell_video_generic_test PRIVATE src/video/mf.cpp)
        target_link_libraries(imshell_video_generic_test PRIVATE mfplat mfreadwrite mfuuid ole32)
    endif()
    add_test(NAME imshell_video_generic_test COMMAND imshell_video_generic_test)
    if(TARGET imshell-video)
    set(JS_TESTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/video_js)
    add_test(NAME imshell_video_js_inspect COMMAND imshell-video ${JS_TESTS}/ok.js inspect all)
    add_test(NAME imshell_video_js_deterministic COMMAND imshell-video ${JS_TESTS}/ok.js verify)
    # a script that throws, or never calls video(), must fail loudly (exit 1), not render a blank frame
    add_test(NAME imshell_video_js_throws COMMAND imshell-video ${JS_TESTS}/throws.js verify)
    add_test(NAME imshell_video_js_no_video COMMAND imshell-video ${JS_TESTS}/none.js timeline)
    set_tests_properties(imshell_video_js_throws PROPERTIES PASS_REGULAR_EXPRESSION "boom at frame 2")
    set_tests_properties(imshell_video_js_no_video PROPERTIES WILL_FAIL TRUE)
    add_test(NAME imshell_video_js_onion COMMAND imshell-video ${JS_TESTS}/ok.js onion -n 4 -o ${CMAKE_CURRENT_BINARY_DIR}/onion_test.png)
    # an unknown colour string is an error naming it, not an opaque white rectangle
    add_test(NAME imshell_video_js_bad_colour COMMAND imshell-video ${JS_TESTS}/badcolour.js verify)
    set_tests_properties(imshell_video_js_bad_colour PROPERTIES PASS_REGULAR_EXPRESSION "not a colour: .chartreuse.")
    add_test(NAME imshell_video_js_path COMMAND imshell-video ${JS_TESTS}/path.js verify)
    add_test(NAME imshell_video_js_path_arc COMMAND imshell-video ${JS_TESTS}/patharc.js verify)
    set_tests_properties(imshell_video_js_path_arc PROPERTIES PASS_REGULAR_EXPRESSION "arcs .A, a. are not supported")
    add_test(NAME imshell_video_js_text COMMAND imshell-video ${JS_TESTS}/text.js verify --set font=${CMAKE_CURRENT_SOURCE_DIR}/assets/video-fonts/JetBrainsMono-Medium.ttf --data ${JS_TESTS}/data.json)
    add_test(NAME imshell_video_js_unknown_font COMMAND imshell-video ${JS_TESTS}/nofont.js verify)
    set_tests_properties(imshell_video_js_unknown_font PROPERTIES PASS_REGULAR_EXPRESSION "no font named 'missing'")
    add_test(NAME imshell_video_js_multiply COMMAND imshell-video ${JS_TESTS}/multiply.js verify --set paper=${JS_TESTS}/paper.png)
    add_test(NAME imshell_video_js_primitives COMMAND imshell-video ${JS_TESTS}/primitives.js verify)
    add_test(NAME imshell_video_js_multiply_no_image COMMAND imshell-video ${JS_TESTS}/multiplynoimage.js timeline)
    set_tests_properties(imshell_video_js_multiply_no_image PROPERTIES PASS_REGULAR_EXPRESSION "needs image" WILL_FAIL FALSE)
    endif()
    if(TARGET imshell_video)
        add_executable(imshell_video_render_test tests/video_render_test.cpp ${IMSHELL_TEST_IMGUI})
        target_include_directories(imshell_video_render_test PRIVATE include ${IMSHELL_IMGUI_DIR})
        target_compile_features(imshell_video_render_test PRIVATE cxx_std_20)
        target_link_libraries(imshell_video_render_test PRIVATE imshell_video)
        add_test(NAME imshell_video_render_test COMMAND imshell_video_render_test)
    endif()
    if(APPLE AND NOT IOS)
        add_executable(imshell_clipboard_test tests/clipboard_test.mm src/macos/clipboard.mm src/clipboard.cpp)
        set_source_files_properties(tests/clipboard_test.mm src/macos/clipboard.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
        target_include_directories(imshell_clipboard_test PRIVATE include)
        target_compile_features(imshell_clipboard_test PRIVATE cxx_std_20)
        target_link_libraries(imshell_clipboard_test PRIVATE "-framework AppKit" "-framework UniformTypeIdentifiers")
        add_test(NAME imshell_clipboard_test COMMAND imshell_clipboard_test)
    elseif(IOS) # run in the simulator: xcrun simctl spawn booted imshell_clipboard_test
        add_executable(imshell_clipboard_test tests/clipboard_test_ios.mm src/ios/clipboard.mm src/clipboard.cpp)
        set_source_files_properties(tests/clipboard_test_ios.mm src/ios/clipboard.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
        target_include_directories(imshell_clipboard_test PRIVATE include)
        target_compile_features(imshell_clipboard_test PRIVATE cxx_std_20)
        target_link_libraries(imshell_clipboard_test PRIVATE "-framework UIKit" "-framework UniformTypeIdentifiers")
    elseif(WIN32) # replaces what is on the clipboard
        add_executable(imshell_clipboard_test tests/clipboard_test_win.cpp src/windows/clipboard.cpp src/clipboard.cpp)
        target_include_directories(imshell_clipboard_test PRIVATE include)
        target_compile_features(imshell_clipboard_test PRIVATE cxx_std_20)
        target_compile_definitions(imshell_clipboard_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        target_link_libraries(imshell_clipboard_test PRIVATE shell32 shlwapi ole32 windowscodecs)
        add_test(NAME imshell_clipboard_test COMMAND imshell_clipboard_test)
    elseif(UNIX AND NOT ANDROID AND NOT EMSCRIPTEN) # needs a display (xvfb-run); replaces what is on the clipboard
        add_executable(imshell_clipboard_test tests/clipboard_test_gtk.cpp src/linux/clipboard.cpp src/clipboard.cpp)
        target_include_directories(imshell_clipboard_test PRIVATE include)
        target_compile_features(imshell_clipboard_test PRIVATE cxx_std_20)
        target_link_libraries(imshell_clipboard_test PRIVATE PkgConfig::IMSHELL_GTK4)
        add_test(NAME imshell_clipboard_test COMMAND imshell_clipboard_test)
    endif()
    # the staged update's swap: plain std::filesystem, so every desktop runs it
    if(NOT IOS AND NOT ANDROID AND NOT EMSCRIPTEN)
        add_executable(imshell_staged_update_test tests/staged_update_test.cpp src/staged_update.cpp)
        target_include_directories(imshell_staged_update_test PRIVATE src)
        target_compile_features(imshell_staged_update_test PRIVATE cxx_std_20)
        add_test(NAME imshell_staged_update_test COMMAND imshell_staged_update_test)
    endif()
    add_executable(imshell_frame_skip_test tests/frame_skip_test.cpp src/frame_skip.cpp ${IMSHELL_TEST_IMGUI})
    target_include_directories(imshell_frame_skip_test PRIVATE src ${IMSHELL_IMGUI_DIR})
    target_compile_features(imshell_frame_skip_test PRIVATE cxx_std_20)
    add_test(NAME imshell_frame_skip_test COMMAND imshell_frame_skip_test)
    add_executable(imshell_ime_test tests/ime_test.cpp src/ime.cpp ${IMSHELL_TEST_IMGUI})
    target_include_directories(imshell_ime_test PRIVATE src include ${IMSHELL_IMGUI_DIR})
    target_compile_features(imshell_ime_test PRIVATE cxx_std_20)
    add_test(NAME imshell_ime_test COMMAND imshell_ime_test)
    add_executable(imshell_handles_test tests/handles_test.cpp src/touch.cpp ${IMSHELL_TEST_IMGUI})
    target_include_directories(imshell_handles_test PRIVATE src ${IMSHELL_IMGUI_DIR})
    target_compile_features(imshell_handles_test PRIVATE cxx_std_20)
    add_test(NAME imshell_handles_test COMMAND imshell_handles_test)
    add_executable(imshell_components_test tests/components_test.cpp src/components.cpp src/button.cpp ${IMSHELL_MOTION_SOURCES} src/themes.cpp ${IMSHELL_TEST_IMGUI})
    target_include_directories(imshell_components_test PRIVATE include ${IMSHELL_IMGUI_DIR})
    target_compile_features(imshell_components_test PRIVATE cxx_std_20)
    if(APPLE)
        target_link_libraries(imshell_components_test PRIVATE "-framework AppKit")
    endif()
    target_compile_definitions(imshell_components_test PRIVATE IMGUI_ENABLE_TEST_ENGINE)
    add_test(NAME imshell_components_test COMMAND imshell_components_test)
    add_executable(imshell_theme_test tests/theme_test.cpp src/themes.cpp ${IMSHELL_TEST_IMGUI})
    if(APPLE AND NOT IOS)
        target_sources(imshell_theme_test PRIVATE src/macos/system_theme.mm)
        set_source_files_properties(src/macos/system_theme.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
        target_link_libraries(imshell_theme_test PRIVATE "-framework AppKit")
    else()
        target_sources(imshell_theme_test PRIVATE src/system_theme_none.cpp)
    endif()
    target_include_directories(imshell_theme_test PRIVATE include ${IMSHELL_IMGUI_DIR})
    target_compile_features(imshell_theme_test PRIVATE cxx_std_20)
    add_test(NAME imshell_theme_test COMMAND imshell_theme_test)
    # the emoji loader this platform builds (see above)
    get_target_property(IMSHELL_SOURCES imshell SOURCES)
    set(IMSHELL_EMOJI_SOURCES src/emoji_glyph.cpp src/icons.cpp)
    foreach(f src/apple/emoji.mm src/windows/emoji.cpp src/emoji_freetype.cpp src/emoji_none.cpp src/apple/icons.mm src/windows/icons.cpp src/icons_none.cpp)
        if(f IN_LIST IMSHELL_SOURCES)
            list(APPEND IMSHELL_EMOJI_SOURCES ${f})
        endif()
    endforeach()
    if(UNIX AND NOT APPLE AND NOT ANDROID AND NOT EMSCRIPTEN) # the other tests skip the gtk icon loader
        list(APPEND IMSHELL_EMOJI_SOURCES src/icons_none.cpp)
    endif()
    add_executable(imshell_emoji_test tests/emoji_test.cpp ${IMSHELL_EMOJI_SOURCES} ${IMSHELL_TEST_IMGUI})
    target_include_directories(imshell_emoji_test PRIVATE include src ${IMSHELL_IMGUI_DIR})
    target_compile_features(imshell_emoji_test PRIVATE cxx_std_20)
    if(APPLE)
        target_link_libraries(imshell_emoji_test PRIVATE "-framework CoreText" "-framework CoreFoundation" "-framework CoreGraphics" "-framework AppKit")
    elseif(WIN32)
        target_link_libraries(imshell_emoji_test PRIVATE dwrite d2d1)
    elseif(FREETYPE_FOUND)
        target_link_libraries(imshell_emoji_test PRIVATE Freetype::Freetype)
    endif()
    add_test(NAME imshell_emoji_test COMMAND imshell_emoji_test)
    set(IMSHELL_ICONS_SOURCES ${IMSHELL_EMOJI_SOURCES})
    if(UNIX AND NOT APPLE AND NOT ANDROID AND NOT EMSCRIPTEN)
        list(REMOVE_ITEM IMSHELL_ICONS_SOURCES src/icons_none.cpp)
        list(APPEND IMSHELL_ICONS_SOURCES src/linux/icons.cpp)
    endif()
    add_executable(imshell_icons_test tests/icons_test.cpp ${IMSHELL_ICONS_SOURCES} ${IMSHELL_TEST_IMGUI})
    target_include_directories(imshell_icons_test PRIVATE include src ${IMSHELL_IMGUI_DIR})
    target_compile_features(imshell_icons_test PRIVATE cxx_std_20)
    if(APPLE)
        target_link_libraries(imshell_icons_test PRIVATE "-framework CoreText" "-framework CoreFoundation" "-framework CoreGraphics" "-framework AppKit")
    elseif(WIN32)
        target_link_libraries(imshell_icons_test PRIVATE dwrite d2d1)
    elseif(UNIX AND NOT ANDROID AND NOT EMSCRIPTEN)
        target_link_libraries(imshell_icons_test PRIVATE PkgConfig::IMSHELL_GTK4)
        if(FREETYPE_FOUND)
            target_link_libraries(imshell_icons_test PRIVATE Freetype::Freetype)
        endif()
    endif()
    add_test(NAME imshell_icons_test COMMAND imshell_icons_test)
    add_executable(imshell_native_menu_test tests/native_menu_test.cpp src/native_menu.cpp ${IMSHELL_EMOJI_SOURCES} ${IMSHELL_TEST_IMGUI})
    if(APPLE AND NOT IOS)
        target_sources(imshell_native_menu_test PRIVATE src/macos/native_menu.mm)
        set_source_files_properties(src/macos/native_menu.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
    elseif(WIN32)
        target_sources(imshell_native_menu_test PRIVATE src/windows/native_menu.cpp)
        target_link_libraries(imshell_native_menu_test PRIVATE user32)
    elseif(UNIX AND NOT ANDROID AND NOT EMSCRIPTEN)
        target_sources(imshell_native_menu_test PRIVATE src/linux/native_menu.cpp)
        target_link_libraries(imshell_native_menu_test PRIVATE PkgConfig::IMSHELL_GTK4)
    else()
        target_sources(imshell_native_menu_test PRIVATE src/native_menu_none.cpp)
    endif()
    target_include_directories(imshell_native_menu_test PRIVATE include src ${IMSHELL_IMGUI_DIR})
    target_compile_features(imshell_native_menu_test PRIVATE cxx_std_20)
    if(APPLE)
        target_link_libraries(imshell_native_menu_test PRIVATE "-framework CoreText" "-framework CoreFoundation" "-framework CoreGraphics" "-framework AppKit")
    elseif(WIN32)
        target_link_libraries(imshell_native_menu_test PRIVATE dwrite d2d1)
    elseif(FREETYPE_FOUND)
        target_link_libraries(imshell_native_menu_test PRIVATE Freetype::Freetype)
    endif()
    add_test(NAME imshell_native_menu_test COMMAND imshell_native_menu_test)
    add_executable(imshell_native_controls_test tests/native_controls_test.cpp src/native_controls.cpp src/native_controls_none.cpp
                   src/button.cpp src/toggle_button.cpp src/select.cpp ${IMSHELL_MOTION_SOURCES} src/themes.cpp src/icons.cpp src/icons_none.cpp ${IMSHELL_TEST_IMGUI})
    target_include_directories(imshell_native_controls_test PRIVATE include src ${IMSHELL_IMGUI_DIR})
    target_compile_features(imshell_native_controls_test PRIVATE cxx_std_20)
    if(APPLE)
        target_link_libraries(imshell_native_controls_test PRIVATE "-framework AppKit")
    endif()
    add_test(NAME imshell_native_controls_test COMMAND imshell_native_controls_test)
    if(TARGET imshell_anim)
        add_executable(imshell_anim_test tests/anim_test.cpp src/anim.cpp ${IMSHELL_IMANIM_DIR}/im_anim.cpp ${IMSHELL_TEST_IMGUI})
        target_include_directories(imshell_anim_test PRIVATE include ${IMSHELL_IMGUI_DIR} ${IMSHELL_IMANIM_DIR})
        target_compile_features(imshell_anim_test PRIVATE cxx_std_20)
        add_test(NAME imshell_anim_test COMMAND imshell_anim_test)
    endif()
    add_executable(imshell_animation_test tests/animation_test.cpp src/animation.cpp ${IMSHELL_TEST_IMGUI})
    if(APPLE)
        target_sources(imshell_animation_test PRIVATE src/apple/motion.mm)
        target_link_libraries(imshell_animation_test PRIVATE "-framework AppKit")
    else()
        target_sources(imshell_animation_test PRIVATE src/motion_none.cpp)
    endif()
    target_include_directories(imshell_animation_test PRIVATE include src ${IMSHELL_IMGUI_DIR})
    target_compile_features(imshell_animation_test PRIVATE cxx_std_20)
    add_test(NAME imshell_animation_test COMMAND imshell_animation_test)
    add_executable(imshell_resizable_test tests/resizable_test.cpp src/resizable.cpp ${IMSHELL_TEST_IMGUI})
    target_include_directories(imshell_resizable_test PRIVATE include ${IMSHELL_IMGUI_DIR})
    target_compile_features(imshell_resizable_test PRIVATE cxx_std_20)
    target_compile_definitions(imshell_resizable_test PRIVATE IMGUI_ENABLE_TEST_ENGINE)
    add_test(NAME imshell_resizable_test COMMAND imshell_resizable_test)
    add_executable(imshell_text_test tests/text_test.cpp src/text.cpp ${IMSHELL_TEST_IMGUI})
    target_include_directories(imshell_text_test PRIVATE include ${IMSHELL_IMGUI_DIR})
    target_compile_features(imshell_text_test PRIVATE cxx_std_20)
    add_test(NAME imshell_text_test COMMAND imshell_text_test)
    add_executable(imshell_editor_test tests/editor_test.cpp src/editor.cpp src/button.cpp ${IMSHELL_MOTION_SOURCES} src/themes.cpp ${IMSHELL_TEST_IMGUI})
    target_include_directories(imshell_editor_test PRIVATE include ${IMSHELL_IMGUI_DIR})
    target_compile_features(imshell_editor_test PRIVATE cxx_std_20)
    if(APPLE)
        target_link_libraries(imshell_editor_test PRIVATE "-framework AppKit")
    endif()
    target_compile_definitions(imshell_editor_test PRIVATE IMGUI_ENABLE_TEST_ENGINE)
    add_test(NAME imshell_editor_test COMMAND imshell_editor_test)
    if(TARGET imshell_node_editor)
        add_executable(imshell_node_editor_test tests/node_editor_test.cpp src/node_editor.cpp src/themes.cpp
            ${IMSHELL_NODE_EDITOR_DIR}/imgui_node_editor.cpp ${IMSHELL_NODE_EDITOR_DIR}/imgui_node_editor_api.cpp
            ${IMSHELL_NODE_EDITOR_DIR}/crude_json.cpp ${IMSHELL_NODE_EDITOR_DIR}/imgui_canvas.cpp ${IMSHELL_TEST_IMGUI})
        target_include_directories(imshell_node_editor_test PRIVATE include ${IMSHELL_IMGUI_DIR} ${IMSHELL_NODE_EDITOR_DIR})
        target_compile_features(imshell_node_editor_test PRIVATE cxx_std_20)
        add_test(NAME imshell_node_editor_test COMMAND imshell_node_editor_test)
    endif()
    if(TARGET imgui_rich_md)
        # fonts.cpp and the emoji loader: markdown merges emoji into its faces
        add_executable(imshell_markdown_test tests/markdown_test.cpp src/markdown.cpp src/editor.cpp src/button.cpp ${IMSHELL_MOTION_SOURCES} src/themes.cpp
                       src/fonts.cpp ${IMSHELL_EMOJI_SOURCES} ${IMSHELL_TEST_IMGUI})
        target_include_directories(imshell_markdown_test PRIVATE include src third_party ${IMSHELL_IMGUI_DIR})
        target_compile_features(imshell_markdown_test PRIVATE cxx_std_20)
        target_link_libraries(imshell_markdown_test PRIVATE imgui_rich_md)
        if(APPLE)
            target_link_libraries(imshell_markdown_test PRIVATE "-framework CoreText" "-framework CoreFoundation" "-framework CoreGraphics" "-framework AppKit")
        elseif(WIN32)
            target_link_libraries(imshell_markdown_test PRIVATE dwrite d2d1)
        elseif(FREETYPE_FOUND)
            target_link_libraries(imshell_markdown_test PRIVATE Freetype::Freetype)
        endif()
        add_test(NAME imshell_markdown_test COMMAND imshell_markdown_test)
    endif()
    # the smoke test: hello drives its own window (title bar, native views, the close veto) and
    # prints "probe: ok"; needs a desktop session
    if(TARGET imshell_hello AND NOT ANDROID AND NOT EMSCRIPTEN)
        add_test(NAME imshell_hello_smoke COMMAND imshell_hello)
        set_tests_properties(imshell_hello_smoke PROPERTIES
            ENVIRONMENT "IMSHELL_HELLO_PROBE=1;IMSHELL_HELLO_QUIT=20"
            PASS_REGULAR_EXPRESSION "probe: ok" FAIL_REGULAR_EXPRESSION "probe: FAILED")
    endif()
endif()

# an app as people get it: imshell_app(<target> [NAME <name>] [ID <bundle id>] [VERSION <v>] [ICON <.icns>]
# [ICON_ICO <.ico>]
# [APPCAST <url>] [PUBLIC_KEY <ed25519 key>]). windows, with the updater: WinSparkle.dll next to
# the exe, and the .ico (ICON_ICO, or ICON when it ends in .ico) as its icon. macos: a <target>-app
# target that makes <NAME>.app (ICON: the .icns in Resources, named in Info.plist) and <target>-macos-<arch>.zip in the
# build folder (cmake/macos-app.cmake: bundle, sparkle, signature, notarizing)
function(imshell_app target)
    cmake_parse_arguments(A "" "NAME;ID;VERSION;APPCAST;PUBLIC_KEY;ICON;ICON_ICO" "" ${ARGN})
    if(A_ICON)
        get_filename_component(A_ICON "${A_ICON}" ABSOLUTE)
        if(A_ICON MATCHES "\\.ico$" AND NOT A_ICON_ICO)
            set(A_ICON_ICO "${A_ICON}")
        endif()
    endif()
    if(A_ICON_ICO)
        get_filename_component(A_ICON_ICO "${A_ICON_ICO}" ABSOLUTE)
    endif()
    if(IOS OR ANDROID OR EMSCRIPTEN)
        return()
    endif()
    if(WIN32 AND A_ICON_ICO)
        # the exe's icon (explorer takes the lowest id): a generated .rc, neutral language
        enable_language(RC)
        set(rc "${CMAKE_CURRENT_BINARY_DIR}/${target}_icon.rc")
        file(WRITE "${rc}" "LANGUAGE 0, 0\n1 ICON \"${A_ICON_ICO}\"\n")
        target_sources(${target} PRIVATE "${rc}")
        set_source_files_properties("${rc}" PROPERTIES OBJECT_DEPENDS "${A_ICON_ICO}")
    endif()
    if(WIN32 AND IMSHELL_UPDATER)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:WinSparkle> $<TARGET_FILE_DIR:${target}>)
    elseif(APPLE)
        set(sparkle "")
        if(IMSHELL_UPDATER)
            set(sparkle "${IMSHELL_SPARKLE_FRAMEWORK}")
        endif()
        set(arch "${CMAKE_OSX_ARCHITECTURES}")
        if(NOT arch)
            set(arch "${CMAKE_HOST_SYSTEM_PROCESSOR}")
        elseif(arch MATCHES ";")
            set(arch universal)
        endif()
        if(NOT A_NAME)
            set(A_NAME ${target})
        endif()
        if(NOT A_VERSION)
            set(A_VERSION "${PROJECT_VERSION}")
        endif()
        set(mac_icon "")
        if(A_ICON AND NOT A_ICON MATCHES "\\.ico$")
            set(mac_icon "${A_ICON}")
        endif()
        add_custom_target(${target}-app
            COMMAND ${CMAKE_COMMAND} "-DEXE=$<TARGET_FILE:${target}>" "-DNAME=${A_NAME}" "-DID=${A_ID}"
                    "-DVERSION=${A_VERSION}" "-DMIN_OS=${CMAKE_OSX_DEPLOYMENT_TARGET}" "-DAPPCAST=${A_APPCAST}"
                    "-DPUBLIC_KEY=${A_PUBLIC_KEY}" "-DSPARKLE=${sparkle}" "-DICON=${mac_icon}" "-DOUT=${CMAKE_BINARY_DIR}"
                    "-DZIP=${CMAKE_BINARY_DIR}/${target}-macos-${arch}.zip"
                    -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/cmake/macos-app.cmake"
            DEPENDS ${target} ${mac_icon} VERBATIM USES_TERMINAL)
    endif()
endfunction()
