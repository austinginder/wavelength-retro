// The editor window: a WebView running ui/index.html, talking to the plugin through bound
// wt* functions. Everything here runs on the main thread.
#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace wr {

constexpr int kEditorWidth = 1200;
constexpr int kEditorHeight = 760;

// What the page can ask of the plugin. Methods returning std::string return JSON.
struct EditorController {
    virtual ~EditorController() = default;
    virtual std::string paramsJson() = 0;
    virtual void beginEdit(uint32_t id) = 0;
    virtual std::string setParam(uint32_t id, double value) = 0;  // formatted value text
    virtual void endEdit(uint32_t id) = 0;
    virtual std::string pollJson() = 0;
    virtual std::string presetsJson() = 0;
    virtual bool loadPreset(int index) = 0;
    virtual bool initPreset() = 0;
    virtual std::string savePreset(const std::string& name, const std::string& category) = 0;
    virtual void setMacroName(int index, const std::string& name) = 0;
    virtual std::string infoJson() = 0;  // {standalone, name, version}
    // Notes played from the computer keyboard (the standalone app's Caps Lock piano).
    virtual void noteOn(int key, float velocity) = 0;
    virtual void noteOff(int key) = 0;
    virtual void allNotesOff() = 0;
};

class Editor {
public:
    explicit Editor(EditorController& controller);
    ~Editor();
    bool ok() const;
    // NSView* on macOS, HWND on Windows. takeFocus gives the page the keyboard (standalone only: in a
    // DAW the keyboard belongs to the host).
    bool attach(void* parentWindow, bool takeFocus, int width, int height);
    void setVisible(bool visible);
    // Takes the editor out of the host's window but keeps the page running, so the next attach
    // shows it again at once (Windows: closing and recreating WebView2 is slow and fragile in hosts).
    void detach();
    // False once the host has destroyed the window the editor was in, taking ours with it.
    bool alive() const;
    // The display scale a Windows host that never calls set_scale is likely running at.
    static double systemScale();

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

}  // namespace wr
