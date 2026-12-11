#include "gui/editor.hpp"

#if defined(_WIN32)
#include <windows.h>  // before choc, whose own LoadLibrary declarations clash with mingw-w64's
#endif

#include "choc/gui/choc_WebView.h"
#include "choc/text/choc_JSON.h"

#if defined(__APPLE__)
#include "choc/platform/choc_ObjectiveCHelpers.h"
#endif

namespace wr {

namespace ui {
extern const unsigned char kIndexHtml[];
extern const size_t kIndexHtmlSize;
}  // namespace ui

namespace {

choc::value::Value parseOrNull(const std::string& json) {
    try {
        return choc::json::parse(json);
    } catch (...) {
        return {};
    }
}

double argNumber(const choc::value::ValueView& args, uint32_t i, double fallback = 0) {
    if (!args.isArray() || i >= args.size()) return fallback;
    auto v = args[i];
    if (v.isInt()) return double(v.getInt64());
    if (v.isFloat()) return v.getFloat64();
    if (v.isBool()) return v.getBool() ? 1.0 : 0.0;
    return fallback;
}

std::string argString(const choc::value::ValueView& args, uint32_t i) {
    if (!args.isArray() || i >= args.size() || !args[i].isString()) return {};
    return std::string(args[i].getString());
}

#if defined(_WIN32)
// choc's window passes WM_SHOWWINDOW on to the WebView2 controller (IsVisible), but Windows sends it
// only when the visibility changes. Send it either way, so a window shown again after detach() is not
// left visible with a controller that was last told to hide (FL Studio: an empty editor on reopen).
void showChild(HWND child, bool visible) {
    ShowWindow(child, visible ? SW_SHOW : SW_HIDE);
    SendMessageW(child, WM_SHOWWINDOW, visible ? TRUE : FALSE, 0);
}
#endif

}  // namespace

struct Editor::Impl {
    EditorController& controller;
    std::unique_ptr<choc::ui::WebView> webview;

    explicit Impl(EditorController& c) : controller(c) {
        choc::ui::WebView::Options options;
        options.acceptsFirstMouseClick = true;
        options.transparentBackground = true;
#if !defined(NDEBUG)
        options.enableDebugMode = true;
#endif
        // WebView2 on Windows starts up asynchronously: until it calls webviewIsReady, bind() and
        // setHTML() fail and do nothing, so the page is set up there. macOS calls it while the WebView
        // is being constructed, so the page loads at the same moment as before.
        options.webviewIsReady = [this](choc::ui::WebView& view) { setUp(view); };
        webview = std::make_unique<choc::ui::WebView>(options);
    }

    void setUp(choc::ui::WebView& w) {
        w.bind("wrGetParams", [this](const choc::value::ValueView&) { return parseOrNull(controller.paramsJson()); });
        w.bind("wrBeginEdit", [this](const choc::value::ValueView& args) {
            controller.beginEdit(uint32_t(argNumber(args, 0)));
            return choc::value::Value();
        });
        w.bind("wrSetParam", [this](const choc::value::ValueView& args) {
            auto text = controller.setParam(uint32_t(argNumber(args, 0)), argNumber(args, 1));
            auto result = choc::value::createObject("");
            result.addMember("text", text);
            return result;
        });
        w.bind("wrEndEdit", [this](const choc::value::ValueView& args) {
            controller.endEdit(uint32_t(argNumber(args, 0)));
            return choc::value::Value();
        });
        w.bind("wrPoll", [this](const choc::value::ValueView&) { return parseOrNull(controller.pollJson()); });
        w.bind("wrGetPresets", [this](const choc::value::ValueView&) { return parseOrNull(controller.presetsJson()); });
        w.bind("wrLoadPreset", [this](const choc::value::ValueView& args) {
            return choc::value::createBool(controller.loadPreset(int(argNumber(args, 0, -1))));
        });
        w.bind("wrInitPreset", [this](const choc::value::ValueView&) {
            return choc::value::createBool(controller.initPreset());
        });
        w.bind("wrSavePreset", [this](const choc::value::ValueView& args) {
            return parseOrNull(controller.savePreset(argString(args, 0), argString(args, 1)));
        });
        w.bind("wrSetMacroName", [this](const choc::value::ValueView& args) {
            controller.setMacroName(int(argNumber(args, 0, -1)), argString(args, 1));
            return choc::value::Value();
        });
        w.bind("wrGetInfo", [this](const choc::value::ValueView&) { return parseOrNull(controller.infoJson()); });
        w.bind("wrNoteOn", [this](const choc::value::ValueView& args) {
            controller.noteOn(int(argNumber(args, 0, -1)), float(argNumber(args, 1, 0.8)));
            return choc::value::Value();
        });
        w.bind("wrNoteOff", [this](const choc::value::ValueView& args) {
            controller.noteOff(int(argNumber(args, 0, -1)));
            return choc::value::Value();
        });
        w.bind("wrAllNotesOff", [this](const choc::value::ValueView&) {
            controller.allNotesOff();
            return choc::value::Value();
        });
        // bindings first, then the page, so the functions exist before its scripts run
        w.setHTML(std::string(reinterpret_cast<const char*>(ui::kIndexHtml), ui::kIndexHtmlSize));
    }

    ~Impl() {
#if defined(__APPLE__)
        if (webview && webview->getViewHandle())
            choc::objc::call<void>((id)webview->getViewHandle(), "removeFromSuperview");
#elif defined(_WIN32)
        if (webview && IsWindow((HWND)webview->getViewHandle())) {
            ShowWindow((HWND)webview->getViewHandle(), SW_HIDE);
            SetParent((HWND)webview->getViewHandle(), nullptr);
        }
#endif
        webview.reset();
    }
};

Editor::Editor(EditorController& controller) : impl(std::make_unique<Impl>(controller)) {}
Editor::~Editor() = default;

bool Editor::ok() const { return impl->webview && impl->webview->loadedOK(); }

bool Editor::attach(void* parent, bool takeFocus, int width, int height) {
    if (!ok() || !parent) return false;
    void* view = impl->webview->getViewHandle();
#if defined(__APPLE__)
    choc::objc::CGRect frame{{0, 0}, {double(width), double(height)}};
    choc::objc::call<void>((id)view, "setFrame:", frame);
    choc::objc::call<void>((id)parent, "addSubview:", (id)view);
    if (takeFocus)
        if (id window = choc::objc::call<id>((id)parent, "window"))
            choc::objc::call<BOOL>(window, "makeFirstResponder:", (id)view);
    return true;
#elif defined(_WIN32)
    HWND child = (HWND)view;
    SetParent(child, (HWND)parent);
    // WS_VISIBLE is left to showChild: setting it in the style skips the WM_SHOWWINDOW WebView2 needs
    SetWindowLongPtr(child, GWL_STYLE, (GetWindowLongPtr(child, GWL_STYLE) & ~(WS_POPUP | WS_VISIBLE)) | WS_CHILD);
    SetWindowPos(child, nullptr, 0, 0, width, height, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    SendMessageW(child, WM_SIZE, SIZE_RESTORED, MAKELPARAM(width, height));  // choc fits WebView2 to it
    showChild(child, true);
    if (takeFocus) SetFocus(child);
    return true;
#else
    (void)view;
    (void)takeFocus;
    return false;
#endif
}

bool Editor::alive() const {
    if (!ok()) return false;
#if defined(_WIN32)
    return IsWindow((HWND)impl->webview->getViewHandle()) != 0;
#else
    return true;
#endif
}

void Editor::detach() {
    if (!ok()) return;
#if defined(_WIN32)
    HWND child = (HWND)impl->webview->getViewHandle();
    if (!IsWindow(child)) return;
    showChild(child, false);
    SetParent(child, nullptr);
    SetWindowLongPtr(child, GWL_STYLE, (GetWindowLongPtr(child, GWL_STYLE) & ~(WS_CHILD | WS_VISIBLE)) | WS_POPUP);
#elif defined(__APPLE__)
    choc::objc::call<void>((id)impl->webview->getViewHandle(), "removeFromSuperview");
#endif
}

double Editor::systemScale() {
#if defined(_WIN32)
    // GetDpiForSystem is Windows 10 1607+; a host that isn't DPI aware gets 96 (Windows scales it).
    using Fn = UINT(WINAPI*)();
    if (auto fn = (Fn)(void*)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForSystem"))
        if (UINT dpi = fn(); dpi >= 96) return dpi / 96.0;
#endif
    return 1.0;
}

void Editor::setVisible(bool visible) {
    if (!ok()) return;
#if defined(__APPLE__)
    choc::objc::call<void>((id)impl->webview->getViewHandle(), "setHidden:", (BOOL)!visible);
#elif defined(_WIN32)
    showChild((HWND)impl->webview->getViewHandle(), visible);
#else
    (void)visible;
#endif
}

}  // namespace wr
