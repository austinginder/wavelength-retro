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
        webview = std::make_unique<choc::ui::WebView>(options);
        if (!webview->loadedOK()) return;

        auto& w = *webview;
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
#endif
        webview.reset();
    }
};

Editor::Editor(EditorController& controller) : impl(std::make_unique<Impl>(controller)) {}
Editor::~Editor() = default;

bool Editor::ok() const { return impl->webview && impl->webview->loadedOK(); }

bool Editor::attach(void* parent, bool takeFocus) {
    if (!ok() || !parent) return false;
    void* view = impl->webview->getViewHandle();
#if defined(__APPLE__)
    choc::objc::CGRect frame{{0, 0}, {double(kEditorWidth), double(kEditorHeight)}};
    choc::objc::call<void>((id)view, "setFrame:", frame);
    choc::objc::call<void>((id)parent, "addSubview:", (id)view);
    if (takeFocus)
        if (id window = choc::objc::call<id>((id)parent, "window"))
            choc::objc::call<BOOL>(window, "makeFirstResponder:", (id)view);
    return true;
#elif defined(_WIN32)
    HWND child = (HWND)view;
    SetParent(child, (HWND)parent);
    SetWindowLongPtr(child, GWL_STYLE, (GetWindowLongPtr(child, GWL_STYLE) & ~WS_POPUP) | WS_CHILD | WS_VISIBLE);
    SetWindowPos(child, nullptr, 0, 0, kEditorWidth, kEditorHeight, SWP_NOZORDER | SWP_SHOWWINDOW);
    if (takeFocus) SetFocus(child);
    return true;
#else
    (void)view;
    (void)takeFocus;
    return false;
#endif
}

void Editor::setVisible(bool visible) {
    if (!ok()) return;
#if defined(__APPLE__)
    choc::objc::call<void>((id)impl->webview->getViewHandle(), "setHidden:", (BOOL)!visible);
#elif defined(_WIN32)
    ShowWindow((HWND)impl->webview->getViewHandle(), visible ? SW_SHOW : SW_HIDE);
#else
    (void)visible;
#endif
}

}  // namespace wr
