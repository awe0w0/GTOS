#ifndef GTOS_GUI_MODERN_DESKTOP_H
#define GTOS_GUI_MODERN_DESKTOP_H
#include <gui/workspace.h>
#include <gui/native_image.h>
#include <gui/native_window.h>
#include <gui/modern_painter.h>
#include <gui/command_shell.h>
#include <gui/shell.h>
#include <i18n/catalog.h>
#include <i18n/pinyin.h>
#include <storage/settings.h>
namespace gtos {
namespace gui {
static_assert(drivers::KeyShift == GTOS_INPUT_MODIFIER_SHIFT &&
              drivers::KeyControl == GTOS_INPUT_MODIFIER_CONTROL &&
              drivers::KeyAlt == GTOS_INPUT_MODIFIER_ALT &&
              drivers::KeyCapsLock == GTOS_INPUT_MODIFIER_CAPS_LOCK,
              "Keyboard and native window modifier bits must agree");
static_assert(drivers::KeyF5 == GTOS_INPUT_KEY_F5 &&
              drivers::KeyHome == GTOS_INPUT_KEY_HOME &&
              drivers::KeyEnd == GTOS_INPUT_KEY_END &&
              drivers::KeyPageUp == GTOS_INPUT_KEY_PAGE_UP &&
              drivers::KeyPageDown == GTOS_INPUT_KEY_PAGE_DOWN,
              "Keyboard and native window key codes must agree");

class ModernDesktop : public drivers::KeyboardEventHandler,
                      public drivers::MouseEventHandler,
                      public apps::Host {
    struct Input {
        uint8_t type, code, modifiers;
        int16_t x, y;
    };
    struct Theme {
        uint32_t panel, raised, text, muted, line, accent, accentText;
    };
    drivers::Framebuffer &fb;
    ModernPainter paint;
    ModernWindowManager wm;
    CommandShell commandShell;
    Workspace desk;
    const char *ToolName(uint32_t tool) const;
    void ActivateTool(uint32_t tool);
    void NewDocument(const char *initial = "");
    void DocumentKey(uint8_t key, uint8_t modifiers);
    void WorkspaceClick(ModernWindowKind kind, int32_t x, int32_t y);
    void DrawWorkspace();
    void DrawWorkspaceApp(ModernWindowKind kind, const ModernRect &r);
    void DrawShortcut(uint32_t index, int32_t x, int32_t y);
    void DrawDocument(const char *text, int x, int y, int w, int h, bool edit);
    bool browserEnabled = false, browserRequest = false, browserBusy = false, browserFailed = false;
    void LaunchBrowser();
    const NativeImageProvider *imageProvider;
    NativeImageSnapshot image, pendingImage;
    // Persistent native windows: additive to the image path above.
    NativeWindowProvider *windowProvider;
    NativeWindowView windowViews[4];
    NativeImageSnapshot windowFrames[4];
    unsigned char* largeWindowFrame;
    uint32_t largeWindowHandle, largeWindowGeneration;
    bool largeFrameDirty = false;
    NativeFrameDamage largeDamage;
    uint32_t windowHandles[4];
    uint32_t windowCapture;
    uint32_t windowFocusHandle;
    void SyncNativeWindows();
    void SyncNativeFocus();
    void RetireNativeSlot(uint32_t slot);
    void ForgetNativeWindow(uint32_t slot);
    bool ApplyRouteResult(int routed, uint32_t handle, bool newDown);
    void DrawNativeSlot(const ModernRect &r, uint32_t slot);
    ModernRect NativeContentRect(const ModernRect &r, const NativeWindowView &view) const;
    int32_t NativeSlotFor(uint32_t handle) const;
    bool RouteKeyNative(uint8_t code, bool down, uint8_t modifiers);
    ModernRect imageTraceBounds;
    uint32_t imageSeenGeneration, imageTraceGeneration;
    int32_t imageX, imageY, imageScale, imageTraceX, imageTraceY, imageTraceScale;
    bool imageTraceVisible;
    storage::AppStore *store;
    apps::VirtualMachine vm;
    storage::SettingsStore *preferences;
    i18n::Locale locale;
    i18n::PinyinComposer composer;
    bool pinyinInput, preferencesPersisted, settingsConfirmed, bundledGame;
    const bool liveSession;
    SystemSnapshot state;
    const uint8_t *installer;
    uint32_t installerSize;
    uint8_t package[apps::PackageLimit],
        game[apps::VirtualMachine::Width * apps::VirtualMachine::Height];
    Input events[128];
    volatile uint32_t eventRead, eventWrite;
    volatile bool overflow;
    volatile uint8_t keyboardModifiers;
    volatile int32_t mouseX, mouseY;
    bool keys[256], leftDown, needsDraw, lightTheme, launcher, confirmRemove, bootLogView;
    int32_t dragKind, dragX, dragY, dragWidth, dragHeight;
    bool resizing;
    uint32_t selected, lastFrame, lastStep, lastMonitor, noticeAt, lastTitleClick, bootLogFirst;
    int32_t titleClickKind, launcherSelected;
    char query[128];
    uint32_t queryLength, queryCursor;
    const char *notice;
    Theme Colors() const;
    const char *Label(const char *english) const;
    const char *AppTitle(const storage::AppInfo *app) const;
    const char *GameTitle() const;
    void ApplyLocale(i18n::Locale next);
    void ApplyTheme(bool light);
    void SavePreferences();
    void CancelComposition();
    void ToggleInput();
    bool AppendQuery(const char *text);
    ModernRect CandidatePanel() const;
    ModernRect CandidateBox(uint32_t index) const;
    void DrawComposition();
    void Queue(uint8_t type, uint8_t code);
    void CancelCapture();
    void Key(uint8_t code, bool down, uint8_t modifiers);
    void Pointer(const Input &input);
    void Open(ModernWindowKind kind);
    void Close(ModernWindowKind kind);
    void ReloadDisk();
    void Install();
    void Remove();
    void Launch();
    void Notice(const char *text);
    enum { LauncherCapacity = 5 + Workspace::Tools + storage::AppStore::MaxApps, LauncherTool = 0xF0, LauncherShell = 0xFF };
    uint32_t LauncherItems(uint8_t *out) const;
    void LauncherActivate(uint8_t item);
    void Draw();
    bool DrawLargeFrame();
    void DrawPointer();
    void DrawResizeGrip(const ModernRect &r);
    void DrawWindow(ModernWindowKind kind);
    void DrawWelcome(const ModernRect &r);
    void DrawApplications(const ModernRect &r);
    void DrawMonitor(const ModernRect &r);
    void DrawBootLog(const ModernRect &r);
    uint32_t BootLogRows() const;
    void DrawSettings(const ModernRect &r);
    void DrawGame(const ModernRect &r);
    void DrawNativeImage(const ModernRect &r);
    void DrawShell(const ModernRect &r);
    void ReportNativeImagePresented();
    void DrawLauncher();
    void DrawModal();
    void Button(int32_t x, int32_t y, int32_t w, const char *text, bool primary = false,
                bool danger = false);
    uint32_t HeldKeys() const;

  public:
    ModernDesktop(drivers::Framebuffer *framebuffer, storage::AppStore *store,
                  storage::SettingsStore *settings = 0, bool live = false,
                  const NativeImageProvider *imageProvider = 0,
                  NativeWindowProvider *windowProvider = 0,
                  unsigned char *largeWindowBacking = 0);
    void SetInstaller(const uint8_t *data, uint32_t length);
    bool AttachShellDisk(storage::ReadableDisk &disk) { return commandShell.AttachDisk(disk); }
    void Update(const SystemSnapshot &snapshot);
    Workspace &Files() { return desk; }
    void WorkspaceChanged() { needsDraw = true; }
    void BrowserReady(bool failed = false) {
        browserEnabled = true;
        browserBusy = false;
        browserFailed = failed;
    }
    bool TakeBrowserRequest() {
        bool requested = browserRequest;
        browserRequest = false;
        return requested;
    }
    virtual void OnKeyDown(char c);
    virtual void OnKeyUp(char c);
    void OnKeyModifiers(uint8_t modifiers) override;
    virtual void OnMouseMove(int8_t x, int8_t y);
    virtual void OnMouseDown(uint8_t button);
    virtual void OnMouseUp(uint8_t button);
    virtual void Clear(uint8_t color);
    virtual void Rect(int32_t x, int32_t y, int32_t w, int32_t h, uint8_t color);
    virtual void Text(int32_t x, int32_t y, const char *text, uint8_t color);
    virtual void Number(int32_t x, int32_t y, int32_t value, uint8_t color);
    // Read-only state supports deterministic window/input regression tests.
    const ModernWindowManager &Windows() const { return wm; }
    const CommandShell &Shell() const { return commandShell; }
    bool LauncherOpen() const { return launcher; }
    bool BootLogVisible() const { return bootLogView && wm.Focused() == ModernMonitor; }
    uint32_t BootLogFirstLine() const { return bootLogFirst; }
    bool RemovalPending() const { return confirmRemove; }
    bool LightTheme() const { return lightTheme; }
    i18n::Locale CurrentLocale() const { return locale; }
    bool PinyinInput() const { return pinyinInput; }
    const char *SearchQuery() const { return query; }
    uint32_t SearchCursor() const { return queryCursor; }
    const i18n::PinyinComposer &Composition() const { return composer; }
    const char *ActiveApplicationID() const {
        return wm.Window(ModernGame).open ? vm.Info().id : 0;
    }
};
} // namespace gui
} // namespace gtos
#endif
