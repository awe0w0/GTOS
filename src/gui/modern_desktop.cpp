#include <common/boot_log.h>
#include <gui/modern_desktop.h>
#include <i18n/font.h>
using namespace gtos::gui;
extern void printf(char *);
static void Trace(const char *t) {
    printf((char *)t);
}
static void TraceImage(const char *format, const uint32_t *values) {
    char record[320];
    uint32_t at = 0, field = 0;
    for (uint32_t i = 0; format[i] && at + 11 < sizeof(record); ++i) {
        if (format[i] != '?') {
            record[at++] = format[i];
            continue;
        }
        char digits[10];
        uint32_t count = 0, value = values[field++];
        do {
            digits[count++] = '0' + value % 10;
            value /= 10;
        } while (value);
        while (count)
            record[at++] = digits[--count];
    }
    record[at] = 0;
    Trace(record);
}
static const char *windowTitles[] = {"Welcome", "Applications", "System monitor", "Appearance",
                                     "Catch", "Native image", "GTOS Shell", "Native window 1",
                                     "Native window 2", "Native window 3", "Native window 4"};
static bool EqualText(const char *a, const char *b) {
    if (!a || !b)
        return false;
    for (uint32_t i = 0; i < 256; ++i) {
        if (a[i] != b[i])
            return false;
        if (!a[i])
            return true;
    }
    return false;
}
static bool BundledCatch(const gtos::storage::AppInfo *app) {
    // Translation is bound to the shipped package bytes, never merely a name.
    return app && app->length == 824 && app->checksum == 0x733AF7F5u && EqualText(app->id, "catch");
}
ModernDesktop::ModernDesktop(gtos::drivers::Framebuffer *f, gtos::storage::AppStore *s,
                             gtos::storage::SettingsStore *settings, bool live,
                             const NativeImageProvider *source,
                             NativeWindowProvider *windows, unsigned char *largeWindowBacking)
    : fb(*f), paint(*f), wm(f->Width(), f->Height()), imageProvider(source), image(), pendingImage(),
      windowProvider(windows), windowViews(), windowFrames(), largeWindowFrame(largeWindowBacking),
      largeWindowHandle(0), largeWindowGeneration(0), windowHandles(), windowCapture(0),
      windowFocusHandle(0),
      imageTraceBounds(), imageSeenGeneration(0), imageTraceGeneration(0), imageX(0), imageY(0), imageScale(0),
      imageTraceX(0), imageTraceY(0), imageTraceScale(0), imageTraceVisible(false),
      store(s), vm(this), preferences(settings),
      locale(gtos::i18n::SimplifiedChinese), pinyinInput(true), preferencesPersisted(false),
      settingsConfirmed(false), bundledGame(false), liveSession(live), installer(0), installerSize(0), eventRead(0),
      eventWrite(0), overflow(false), keyboardModifiers(0),
      mouseX(f->Width() - 30), mouseY(16), leftDown(false),
      needsDraw(true), lightTheme(false), launcher(false), confirmRemove(false), bootLogView(false),
      dragKind(-1),
      dragX(0), dragY(0), dragWidth(0), dragHeight(0), resizing(false), selected(0), lastFrame(0),
      lastStep(0), lastMonitor(0), noticeAt(0), lastTitleClick(0), bootLogFirst(0), titleClickKind(-1),
      launcherSelected(0), queryLength(0), queryCursor(0), notice(0) {
    for (uint32_t i = 0; i < 256; ++i)
        keys[i] = false;
    uint8_t *p = (uint8_t *)&state;
    for (uint32_t i = 0; i < sizeof(state); ++i)
        p[i] = 0;
    query[0] = 0;
    if (preferences) {
        locale = preferences->Current().locale == gtos::storage::SimplifiedChinese
                     ? gtos::i18n::SimplifiedChinese
                     : gtos::i18n::English;
        lightTheme = preferences->Current().theme == gtos::storage::Light;
        preferencesPersisted = !liveSession && preferences->HasPersistedSettings();
    }
    pinyinInput = locale == gtos::i18n::SimplifiedChinese;
    Clear(0);
    desk.Reset(fb.Height());
    wm.Open(ModernWelcome);
    Trace(locale == gtos::i18n::SimplifiedChinese ? "UI LOCALE zh-CN\n" : "UI LOCALE en\n");
    Trace(lightTheme ? "UI THEME light\n" : "UI THEME dark\n");
}
ModernDesktop::Theme ModernDesktop::Colors() const {
    Theme dark = {0x182338, 0x263550, 0xF6F9FF, 0xABBDD6, 0x354663, 0x80DCCF, 0x0D3238};
    Theme light = {0xF8FAFF, 0xE6EEF8, 0x172C47, 0x49617D, 0xD3DEEA, 0x006D72, 0xFFFFFF};
    return lightTheme ? light : dark;
}
const char *ModernDesktop::Label(const char *english) const {
    return gtos::i18n::Translate(locale, english);
}
const char *ModernDesktop::AppTitle(const gtos::storage::AppInfo *app) const {
    if (!app)
        return Label("Application");
    return locale == gtos::i18n::SimplifiedChinese && BundledCatch(app)
               ? gtos::i18n::Text(locale, gtos::i18n::CatchTitle)
               : app->title;
}
const char *ModernDesktop::GameTitle() const {
    return locale == gtos::i18n::SimplifiedChinese && bundledGame
               ? gtos::i18n::Text(locale, gtos::i18n::CatchTitle)
               : vm.Info().title;
}
void ModernDesktop::CancelComposition() {
    composer.Cancel();
}
void ModernDesktop::SavePreferences() {
    gtos::storage::Settings values = {locale == gtos::i18n::SimplifiedChinese
                                          ? gtos::storage::SimplifiedChinese
                                          : gtos::storage::English,
                                      lightTheme ? gtos::storage::Light : gtos::storage::Dark};
    bool saved = preferences && preferences->Writable() && preferences->Save(values);
    preferencesPersisted = !liveSession && saved && preferences->HasPersistedSettings();
    settingsConfirmed = saved;
    // The settings pane already shows durability and session-only status.
    notice = 0;
    needsDraw = true;
}
void ModernDesktop::ApplyLocale(gtos::i18n::Locale next) {
    if (locale == next)
        return;
    CancelCapture();
    CancelComposition();
    locale = next;
    pinyinInput = next == gtos::i18n::SimplifiedChinese;
    query[0] = 0;
    queryLength = 0;
    queryCursor = 0;
    launcherSelected = 0;
    SavePreferences();
    Trace("UI LANGUAGE CHANGED\n");
    Trace(locale == gtos::i18n::SimplifiedChinese ? "UI LOCALE zh-CN\n" : "UI LOCALE en\n");
}
void ModernDesktop::ApplyTheme(bool light) {
    if (lightTheme == light)
        return;
    lightTheme = light;
    SavePreferences();
    Trace("UI THEME CHANGED\n");
    Trace(lightTheme ? "UI THEME light\n" : "UI THEME dark\n");
}
void ModernDesktop::ToggleInput() {
    if (locale != gtos::i18n::SimplifiedChinese)
        return;
    CancelComposition();
    pinyinInput = !pinyinInput;
    if (locale != gtos::i18n::SimplifiedChinese)
        pinyinInput = false;
    Notice("Keyboard input changed");
}
bool ModernDesktop::AppendQuery(const char *text) {
    char next[sizeof(query)];
    for (uint32_t i = 0; i < queryCursor; ++i)
        next[i] = query[i];
    next[queryCursor] = 0;
    if (!gtos::i18n::Append(next, sizeof(next), text) ||
        !gtos::i18n::Append(next, sizeof(next), query + queryCursor)) {
        Notice("Search is full");
        return false;
    }
    queryCursor += gtos::i18n::ByteLength(text);
    gtos::i18n::Copy(query, sizeof(query), next);
    queryLength = gtos::i18n::ByteLength(query, sizeof(query));
    launcherSelected = 0;
    return true;
}
ModernRect ModernDesktop::CandidatePanel() const {
    int32_t y = (int32_t)fb.Height() - ModernWindowManager::Bottom - 368 - 144;
    if (y < ModernWindowManager::Top + 4)
        y = ModernWindowManager::Top + 4;
    ModernRect r = {wm.DockItem(-1).x - 6, y, 510, 138};
    return r;
}
ModernRect ModernDesktop::CandidateBox(uint32_t index) const {
    ModernRect r = CandidatePanel();
    ModernRect box = {r.x + 12 + (int32_t)(index % 3) * 162, r.y + 37 + (int32_t)(index / 3) * 26,
                      154, 24};
    return box;
}
void ModernDesktop::SetInstaller(const uint8_t *d, uint32_t n) {
    installer = d;
    installerSize = n;
}
void ModernDesktop::Notice(const char *t) {
    notice = t ? t : "Unknown status";
    noticeAt = state.ticks;
    needsDraw = true;
}
void ModernDesktop::Queue(uint8_t t, uint8_t c) {
    uint32_t next = (eventWrite + 1) % 128;
    if (next == eventRead) {
        overflow = true;
        return;
    }
    events[eventWrite].type = t;
    events[eventWrite].code = c;
    events[eventWrite].modifiers = keyboardModifiers;
    events[eventWrite].x = mouseX;
    events[eventWrite].y = mouseY;
    asm volatile("" ::: "memory");
    eventWrite = next;
}
void ModernDesktop::OnKeyDown(char c) {
    Queue(1, (uint8_t)c);
}
void ModernDesktop::OnKeyUp(char c) {
    Queue(2, (uint8_t)c);
}
void ModernDesktop::OnKeyModifiers(uint8_t modifiers) {
    keyboardModifiers = modifiers;
}
void ModernDesktop::OnMouseDown(uint8_t b) {
    if (b == 1 || b == 2)
        Queue(b == 1 ? 3 : 6, b);
}
void ModernDesktop::OnMouseUp(uint8_t b) {
    if (b == 1)
        Queue(4, b);
}
void ModernDesktop::OnMouseMove(int8_t x, int8_t y) {
    int32_t nx = mouseX + x, ny = mouseY + y;
    if (nx < 0)
        nx = 0;
    if (ny < 0)
        ny = 0;
    if (nx >= (int32_t)fb.Width())
        nx = fb.Width() - 1;
    if (ny >= (int32_t)fb.Height())
        ny = fb.Height() - 1;
    mouseX = nx;
    mouseY = ny;
    Queue(5, 0);
}
void ModernDesktop::CancelCapture() {
    desk.moving = -1;
    desk.menu = false;
    leftDown = false;
    dragKind = -1;
    resizing = false;
    // A native capture belongs to the same physical press: dropping the desktop
    // state must drop it too, or a stale window keeps taking the pointer.
    windowCapture = 0;
}
void ModernDesktop::Open(ModernWindowKind k) {
    if (k == ModernImage && !image.generation) {
        Notice("Native image unavailable");
        return;
    }
    CancelCapture();
    CancelComposition();
    wm.Open(k);
    // Opening changes focus: the window that just lost it must be reset now, not
    // on some later update.
    SyncNativeFocus();
    launcher = false;
    notice = 0;
    needsDraw = true;
    if (k == ModernMonitor) {
        bootLogView = false;
        Trace("UI HARDWARE\n");
    }
    if (k == ModernApplications)
        Trace("UI APPS\n");
}
void ModernDesktop::Close(ModernWindowKind k) {
    CancelComposition();
    // A native window is never destroyed by the desktop: the request only moves
    // it to closing and keeps the last frame until the application closes or
    // exits, and the next Update removes the binding.
    if (k >= ModernNative0 && k < ModernWindowCount) {
        uint32_t slot = (uint32_t)(k - ModernNative0);
        if (windowProvider && windowViews[slot].handle) {
            windowProvider->RequestWindowClose(windowViews[slot].handle);
            if (windowCapture == windowViews[slot].handle) windowCapture = 0;
            Notice("Close requested");
        }
        dragKind = -1;
        leftDown = false;
        return;
    }
    if (k == ModernMonitor)
        bootLogView = false;
    if (k == ModernGame) {
        vm.Stop();
        Trace("APP CLOSE OK\n");
    }
    wm.Close(k);
    // Closing changes focus too.
    SyncNativeFocus();
    if (k == ModernImage) {
        const uint32_t values[] = {image.generation};
        TraceImage("GTOS NATIVE IMAGE CLOSED V1 generation=?\n", values);
    }
    dragKind = -1;
    leftDown = false;
    notice = 0;
    needsDraw = true;
}
// Bind the four native slots to whatever the provider currently holds. Runs on
// the deferred desktop path only: the bank never calls into the GUI.
//
// The provider writes straight into this slot's fixed frame cache, so no whole
// frame is ever a local or a temporary here.
void ModernDesktop::SyncNativeWindows() {
    if (!windowProvider) return;
    bool changed = false;
    for (uint32_t slot = 0; slot < ModernNativeCount; ++slot) {
        NativeWindowView view;
        const uint32_t previous = windowHandles[slot];
        const NativeWindowView old = windowViews[slot];
        // A stale cached frame is not evidence that the object still exists.
        if (!windowProvider->CopySlot(slot, view, windowFrames[slot], &windowViews[slot])) {
            view.handle = 0;
            view.lifecycle = NativeWindowDead;
            view.frameGeneration = 0;
            view.width = view.height = 0;
            view.large = false;
        }
        const bool gone = !view.handle || view.lifecycle == NativeWindowDead;
        if (gone) {
            if (previous) {
                ForgetNativeWindow(slot);
                wm.Close((ModernWindowKind)(ModernNative0 + slot));
                changed = true;
            }
            windowViews[slot] = view;
            continue;
        }
        windowViews[slot] = view;
        bool frameOnly = false;
        if (view.large && largeWindowFrame && view.frameGeneration &&
            (view.handle != largeWindowHandle || view.frameGeneration != largeWindowGeneration)) {
            const unsigned retained = view.handle == largeWindowHandle ? largeWindowGeneration : 0;
            NativeFrameDamage damage = {0, 0, view.width, view.height};
            if (view.width <= GTOS_WINDOW_LARGE_WIDTH && view.height <= GTOS_WINDOW_LARGE_HEIGHT &&
                windowProvider->CopyLargeFrame(view.handle, view.frameGeneration, largeWindowFrame,
                                               view.width * view.height * 4, retained, &damage)) {
                if (view.handle != largeWindowHandle) Trace("UI CHROMIUM FRAME\n");
                largeWindowHandle = view.handle;
                largeWindowGeneration = view.frameGeneration;
                frameOnly = previous == view.handle && old.large && old.width == view.width &&
                            old.height == view.height && old.lifecycle == view.lifecycle &&
                            wm.Focused() == (int32_t)(ModernNative0 + slot);
                if (frameOnly) {
                    // Several publications can arrive within one display tick.
                    if (!largeFrameDirty) largeDamage = damage;
                    else {
                        if (damage.left < largeDamage.left) largeDamage.left = damage.left;
                        if (damage.top < largeDamage.top) largeDamage.top = damage.top;
                        if (damage.right > largeDamage.right) largeDamage.right = damage.right;
                        if (damage.bottom > largeDamage.bottom) largeDamage.bottom = damage.bottom;
                    }
                    largeFrameDirty = true;
                } else changed = true;
            }
        }
        if (!view.frameGeneration) {
            // The provider supplies empty pixels when the object changes.
            windowFrames[slot].generation = 0;
            windowFrames[slot].width = windowFrames[slot].height = 0;
        }
        if (previous != view.handle) {
            // A new object takes over the slot. Retire only the OLD binding; the
            // frame and view just copied above belong to the new object and must
            // survive this update. The old window's drag/resize/capture and its
            // WM entry are dropped first so none of it can act on the new owner.
            if (previous) RetireNativeSlot(slot);
            windowHandles[slot] = view.handle;
            const auto kind = (ModernWindowKind)(ModernNative0 + slot);
            wm.Open(kind);
            if (view.large) {
                int zoom = browserEnabled && fb.Width() >= view.width * 2U + 16 &&
                           fb.Height() >= view.height * 2U + 148 ? 2 : 1;
                int width = view.width * zoom + 16, height = view.height * zoom + 56;
                wm.Resize(kind, width, height);
                if (browserEnabled)
                    wm.Move(kind, ((int)fb.Width()-width)/2, ((int)fb.Height()-height)/2);
            }
            changed = true;
        } else if ((!frameOnly && view.frameGeneration != old.frameGeneration) ||
                   view.lifecycle != old.lifecycle) {
            changed = true;
        }
    }
    if (changed) needsDraw = true;
    SyncNativeFocus();
}

// Drop only the routing state that belonged to one slot's previous handle. The
// cached frame is deliberately left alone: a caller that has just written a new
// frame for the same slot must not lose it.
void ModernDesktop::RetireNativeSlot(uint32_t slot) {
    const uint32_t previous = windowHandles[slot];
    if (!previous) return;
    if (windowCapture == previous) {
        windowCapture = 0;
        leftDown = false;
    }
    if (windowFocusHandle == previous) windowFocusHandle = 0;
    // A drag or resize that started on the old object must not continue on the
    // new one in the same slot.
    if (dragKind == (int32_t)(ModernNative0 + slot)) {
        dragKind = -1;
        resizing = false;
    }
    // Close the old WM entry so Open below starts from a clean window state.
    wm.Close((ModernWindowKind)(ModernNative0 + slot));
}

// Drop the binding AND the cached frame; used when the object is really gone.
void ModernDesktop::ForgetNativeWindow(uint32_t slot) {
    RetireNativeSlot(slot);
    if (windowHandles[slot] == largeWindowHandle) {
        largeWindowHandle = largeWindowGeneration = 0;
        largeFrameDirty = false;
    }
    windowHandles[slot] = 0;
    windowViews[slot] = NativeWindowView();
    windowFrames[slot].generation = windowFrames[slot].width = windowFrames[slot].height = 0;
    for (uint32_t i = 0; i < NativeImageMaximumBytes; ++i) windowFrames[slot].rgba[i] = 0;
}

// Compare the focus that has actually been handled with the current one. Called
// after every real focus change and before each routed event, so an A->B->A
// batch cannot hide the moment A lost focus.
void ModernDesktop::SyncNativeFocus() {
    if (!windowProvider) return;
    const int32_t focused = wm.Focused();
    uint32_t focusedHandle = 0;
    if (focused >= (int32_t)ModernNative0 && focused < (int32_t)ModernWindowCount)
        focusedHandle = windowHandles[(uint32_t)(focused - (int32_t)ModernNative0)];
    if (windowFocusHandle == focusedHandle) return;
    const uint32_t lost = windowFocusHandle;
    windowFocusHandle = focusedHandle;
    if (!lost) return;
    // The old window may have seen a press it will never see released.
    windowProvider->ResetWindowInput(lost);
    // A capture belongs to the press that is now meaningless, so the physical
    // press state is released together with the capture.
    if (windowCapture == lost) {
        windowCapture = 0;
        leftDown = false;
    }
}
int32_t ModernDesktop::NativeSlotFor(uint32_t handle) const {
    if (!handle) return -1;
    for (uint32_t slot = 0; slot < ModernNativeCount; ++slot)
        if (windowHandles[slot] == handle) return (int32_t)slot;
    return -1;
}
// One place that turns a RouteInput result into capture state. Returns true when
// the event was accepted by the application.
bool ModernDesktop::ApplyRouteResult(int routed, uint32_t handle, bool newDown) {
    if (routed < 0) {
        // The application refused this event, so a capture held for THAT handle
        // is no longer valid. A refusal for an unrelated window must not disturb
        // the capture another window still holds.
        if (handle && windowCapture == handle) {
            windowCapture = 0;
            leftDown = false;
        }
        return false;
    }
    // A reset means the application dropped its state; any capture is invalid.
    if (routed == 1) windowCapture = 0;
    // The new down is already queued, so the capture is established after it.
    if (newDown) windowCapture = handle;
    return true;
}

static int32_t NativeCoordinate(int32_t offset, uint32_t pixels, int32_t extent, bool large) {
    if (!pixels || !extent) return 0;
    if (!large) {
        const int32_t scale = extent / (int32_t)pixels;
        return scale > 0 ? offset / scale : 0;
    }
    const int32_t mapped = offset * (int32_t)pixels / extent;
    return offset < 0 && !mapped ? -1 : mapped;
}
bool ModernDesktop::RouteKeyNative(uint8_t code, bool down, uint8_t modifiers) {
    if (!windowProvider) return false;
    // A key is routed only to the focus that is current right now; a focus change
    // since the last event is handled first so the old window can be reset.
    SyncNativeFocus();
    const int32_t focused = wm.Focused();
    if (focused < (int32_t)ModernNative0 || focused >= (int32_t)ModernWindowCount) return false;
    uint32_t slot = (uint32_t)(focused - (int32_t)ModernNative0);
    if (!windowHandles[slot]) return false;
    // The browser receives Escape for page and toolbar actions. Keep desktop
    // shortcuts reserved when a small native window has focus.
    const bool large = windowViews[slot].large;
    if (!large && (code == 27 || code == '`' || code == '5' || code == 'l' ||
                   code == 'b' || code == 'h' || (code >= '1' && code <= '4')))
        return false;
    GtosInputEvent event;
    event.type = down ? GTOS_INPUT_KEY_DOWN : GTOS_INPUT_KEY_UP;
    event.code = code;
    event.x = large ? modifiers : 0;
    event.y = 0;
    // A key never establishes a capture; a reset still invalidates any existing
    // one, and the event itself is already queued.
    return ApplyRouteResult(windowProvider->RouteInput(windowHandles[slot], event),
                            windowHandles[slot], false);
}
void ModernDesktop::ReloadDisk() {
    CancelCapture();
    CancelComposition();
    // Mount replaces the directory cache. Copy the selection before it does so.
    char previous[24] = {};
    const gtos::storage::AppInfo *app = store && store->Mounted() ? store->Get(selected) : 0;
    if (app)
        for (uint32_t i = 0; i < sizeof(previous); ++i)
            previous[i] = app->id[i];
    selected = 0;
    if (!store) {
        Notice("No application store");
        Trace("APP DISK RELOAD FAILED\n");
        return;
    }
    // Read only: no format, payload write, commit, or durability acknowledgement.
    if (!store->Mount()) {
        Notice(store->StatusText());
        Trace("APP DISK RELOAD FAILED\n");
        return;
    }
    for (uint32_t i = 0; i < store->Count(); ++i)
        if (EqualText(previous, store->Get(i)->id))
            selected = i;
    Notice(liveSession ? "Live RAM apps reloaded" : "App disk reloaded");
    Trace("APP DISK RELOAD OK\n");
}
void ModernDesktop::Install() {
    CancelCapture();
    CancelComposition();
    wm.Open(ModernApplications);
    if (!store) {
        Notice("No application store");
        Trace("APP INSTALL FAILED\n");
        return;
    }
    if (!installer) {
        Notice("No package on boot media");
        Trace("APP INSTALL FAILED\n");
        return;
    }
    if (store->Install(installer, installerSize)) {
        selected = 0;
        gtos::apps::PackageInfo info;
        if (gtos::apps::ValidatePackage(installer, installerSize, &info) == gtos::apps::PackageOK) {
            for (uint32_t i = 0; i < store->Count(); ++i) {
                const char *a = store->Get(i)->id;
                uint32_t n = 0;
                while (a[n] && a[n] == info.id[n])
                    ++n;
                if (a[n] == info.id[n]) {
                    selected = i;
                    break;
                }
            }
        }
        Notice(liveSession ? "Installed in RAM for this session. Enter to play."
                           : "Installed on disk. Select the app and press Enter to play.");
        Trace("APP INSTALL OK\n");
    } else {
        Notice(store->StatusText());
        Trace("APP INSTALL FAILED\n");
    }
}
void ModernDesktop::Remove() {
    const gtos::storage::AppInfo *a = store ? store->Get(selected) : 0;
    if (!a) {
        Notice("Select an installed application first");
        return;
    }
    if (store->Uninstall(a->id)) {
        selected = 0;
        Notice(liveSession ? "Application removed from live RAM" : "Application removed from disk");
        Trace("APP REMOVE OK\n");
    } else
        Notice(store->StatusText());
    confirmRemove = false;
}
void ModernDesktop::Launch() {
    const gtos::storage::AppInfo *a = store ? store->Get(selected) : 0;
    if (!a) {
        Open(ModernApplications);
        Notice("Install the included Catch package to begin");
        return;
    }
    uint32_t length = 0;
    if (!store->Read(a->id, package, sizeof(package), &length)) {
        Notice(store->StatusText());
        return;
    }
    if (!vm.Load(package, length)) {
        Notice(vm.Fault());
        return;
    }
    bundledGame = BundledCatch(a);
    Clear(0);
    Open(ModernGame);
    for (uint32_t i = 0; i < 256; ++i)
        keys[i] = false;
    Notice("Arrow keys move. R restarts. Esc closes.");
    Trace("APP LAUNCH OK\n");
}
uint32_t ModernDesktop::HeldKeys() const {
    if (wm.Focused() != ModernGame || launcher || confirmRemove)
        return 0;
    return (keys[0x81] || keys['a'] ? gtos::apps::VirtualMachine::Left : 0) |
           (keys[0x82] || keys['d'] ? gtos::apps::VirtualMachine::Right : 0) |
           (keys[0x83] || keys['w'] ? gtos::apps::VirtualMachine::Up : 0) |
           (keys[0x84] || keys['s'] ? gtos::apps::VirtualMachine::Down : 0) |
           (keys[' '] ? gtos::apps::VirtualMachine::Action : 0);
}
uint32_t ModernDesktop::LauncherItems(uint8_t *out) const {
    uint32_t count = 0;
    static const char *aliases[] = {"Home", "Apps", "Monitor", "Settings"};
    for (uint32_t i = 0; i < 4; ++i)
        if (gtos::i18n::ContainsAsciiFold(Label(windowTitles[i]), query) ||
            gtos::i18n::ContainsAsciiFold(windowTitles[i], query) ||
            gtos::i18n::ContainsAsciiFold(Label(aliases[i]), query) ||
            gtos::i18n::ContainsAsciiFold(aliases[i], query))
            out[count++] = i;
    if (gtos::i18n::ContainsAsciiFold(windowTitles[ModernTerminal], query))
        out[count++] = LauncherShell;
    static const char *names[] = {"Chromium", "Files", "Notes", "Calculator"};
    for (uint32_t i = browserEnabled ? 0 : 1; i < Workspace::Tools; ++i)
        if ((i == Workspace::Browser && gtos::i18n::ContainsAsciiFold("Chrome", query)) ||
            gtos::i18n::ContainsAsciiFold(ToolName(i), query) ||
            gtos::i18n::ContainsAsciiFold(names[i], query))
            out[count++] = LauncherTool + i;
    if (store)
        for (uint32_t i = 0; i < store->Count(); ++i)
            if (gtos::i18n::ContainsAsciiFold(AppTitle(store->Get(i)), query) ||
                gtos::i18n::ContainsAsciiFold(store->Get(i)->title, query))
                out[count++] = i + 4;
    return count;
}
void ModernDesktop::LauncherActivate(uint8_t item) {
    CancelComposition();
    launcher = false;
    if (item < 4)
        Open((ModernWindowKind)item);
    else if (item == LauncherShell)
        Open(ModernTerminal);
    else if (item >= LauncherTool)
        ActivateTool(item - LauncherTool);
    else {
        selected = item - 4;
        Launch();
    }
}
void ModernDesktop::LaunchBrowser() {
    for (uint32_t i = 0; i < ModernNativeCount; ++i)
        if (windowHandles[i] && windowViews[i].large) {
            Open((ModernWindowKind)(ModernNative0 + i));
            return;
        }
    if (!browserEnabled || browserBusy) return;
    browserFailed = false;
    browserRequest = browserBusy = true;
    Trace("UI CHROMIUM LAUNCH\n");
}

void ModernDesktop::Key(uint8_t k, bool down, uint8_t modifiers) {
    const uint8_t typed = k;
    const int32_t focused = wm.Focused();
    const bool browserFocus = !launcher && !confirmRemove &&
        focused >= (int32_t)ModernNative0 && focused < (int32_t)ModernWindowCount &&
        windowViews[focused - (int32_t)ModernNative0].large;
    if (browserFocus) {
        RouteKeyNative(k, down, modifiers);
        return;
    }
    if (k >= 'A' && k <= 'Z')
        k += 32;
    bool repeat = down && keys[k];
    keys[k] = down;
    if (!down) {
        // A release must reach the focused native window even though every other
        // desktop path below is press-only.
        RouteKeyNative(k, false, modifiers);
        return;
    }
    needsDraw = true;
    if (confirmRemove) {
        if (!repeat && (k == 'y' || k == '\n'))
            Remove();
        else if (k == 27 || k == 'n') {
            confirmRemove = false;
            Notice("Removal canceled");
        }
        return;
    }
    if (launcher) {
        if (k == '`') {
            if (!repeat)
                ToggleInput();
            return;
        }
        if (k == 0x81 || k == 0x82)
            CancelComposition();
        if (pinyinInput && locale == gtos::i18n::SimplifiedChinese) {
            char committed[gtos::i18n::PinyinComposer::CommitCapacity];
            uint32_t capacity = sizeof(query) - queryLength;
            if (capacity > sizeof(committed))
                capacity = sizeof(committed);
            gtos::i18n::PinyinComposer::FeedResult result = composer.Feed(k, committed, capacity);
            if (result == gtos::i18n::PinyinComposer::Committed) {
                AppendQuery(committed);
                return;
            }
            if (result == gtos::i18n::PinyinComposer::Rejected) {
                Notice("No matching candidate");
                return;
            }
            if (result != gtos::i18n::PinyinComposer::PassedThrough)
                return;
        }
        uint8_t items[LauncherCapacity];
        uint32_t count = LauncherItems(items);
        if (k == 27) {
            launcher = false;
            CancelComposition();
            return;
        }
        if (k == 0x83 && launcherSelected > 0)
            --launcherSelected;
        else if (k == 0x84 && launcherSelected + 1 < (int32_t)count)
            ++launcherSelected;
        else if (k == '\n' && !repeat) {
            if (count)
                LauncherActivate(items[launcherSelected]);
        } else if (k == 0x81 || (k == '\b' && queryCursor)) {
            CancelComposition();
            uint32_t pos = 0, previous = 0;
            while (pos < queryCursor) {
                previous = pos;
                pos += gtos::i18n::Decode(query + pos, queryLength - pos).bytes;
            }
            if (k == '\b') {
                uint32_t removed = queryCursor - previous;
                for (uint32_t i = queryCursor; i <= queryLength; ++i)
                    query[i - removed] = query[i];
                queryLength -= removed;
                launcherSelected = 0;
            }
            queryCursor = previous;
        } else if (k == 0x82 && queryCursor < queryLength) {
            CancelComposition();
            queryCursor += gtos::i18n::Decode(query + queryCursor, queryLength - queryCursor).bytes;
        } else if (k >= 32 && k < 127) {
            char text[2] = {(char)k, 0};
            AppendQuery(text);
        }
        return;
    }
    // Keep launcher/game/modal handling ahead of Monitor-only log controls.
    // Arrow repeats scroll, while B/Esc must remain one action per press.
    if (wm.Focused() == ModernMonitor && bootLogView) {
        if (k == 'b' || k == 27) {
            if (!repeat) {
                bootLogView = false;
                Trace("UI BOOT LOG CLOSE\n");
            }
            return;
        }
        if (k == 0x83 || k == 0x84) {
            uint32_t total = gtos::common::BootLog::Lines(), rows = BootLogRows();
            uint32_t last = total > rows ? total - rows : 0;
            if (bootLogFirst > last)
                bootLogFirst = last;
            if (k == 0x83 && bootLogFirst)
                --bootLogFirst;
            else if (k == 0x84 && bootLogFirst < last)
                ++bootLogFirst;
            // Reading/scrolling never appends to the ring it is inspecting.
            return;
        }
    }
    if (desk.menu && k == 27) {
        desk.menu = false;
        return;
    }
    if (focused == ModernNotes && k != '\t') {
        DocumentKey(typed, modifiers);
        return;
    }
    if (focused == ModernCalculator && k != '\t' && k != 27 && k != '[' && k != ']') {
        desk.Calculate(k);
        return;
    }
    if (focused == ModernFiles && !desk.local && !desk.waiting) {
        if (desk.reading && (k == 0x83 || k == 0x84)) {
            unsigned &at = desk.previewOffset;
            unsigned size = gtos::i18n::ByteLength(desk.preview);
            for (int n = 0; n < 16; ++n) {
                if (k == 0x83 && at) {
                    --at;
                    while (at && (desk.preview[at] & 0xc0) == 0x80) --at;
                } else if (k == 0x84 && at < size) {
                    unsigned next = at + gtos::i18n::Decode(desk.preview + at, size - at).bytes;
                    if (next < size) at = next;
                }
            }
            return;
        }
        if (!desk.reading && (k == 0x83 || k == 0x84 || k == '\n' ||
                             k == gtos::drivers::KeyPageUp || k == gtos::drivers::KeyPageDown)) {
            if (k == 0x83 && desk.selected) --desk.selected;
            if (k == 0x84 && desk.selected + 1 < desk.count) ++desk.selected;
            if (k == '\n' && desk.selected < desk.count)
                WorkspaceClick(ModernFiles,180,98+32*desk.selected);
            if (k == gtos::drivers::KeyPageDown && desk.more)
                desk.Fetch(desk.directory, desk.page + Workspace::PageSize, state.ticks);
            if (k == gtos::drivers::KeyPageUp && desk.page)
                desk.Fetch(desk.directory, desk.page - Workspace::PageSize, state.ticks);
            return;
        }
        if (k == '\b' || (k == 27 && desk.reading)) {
            if (desk.reading) desk.reading = false;
            else desk.Fetch(desk.parent, 0, state.ticks);
            return;
        }
        if (k == gtos::drivers::KeyF5) {
            desk.Fetch(desk.directory, desk.page, state.ticks);
            return;
        }
    }
    if (focused == ModernTerminal && k != '\t') {
        if (k == 27) Close(ModernTerminal);
        else commandShell.Key(typed);
        return;
    }
    if (repeat)
        return;
    if (k == 'b' && wm.Focused() == ModernMonitor) {
        CancelCapture();
        bootLogView = true;
        bootLogFirst = 0;
        Trace("UI BOOT LOG OPEN\n");
        return;
    }
    if (k == '\t') {
        CancelComposition();
        CancelCapture();
        wm.Cycle();
        SyncNativeFocus();
        return;
    }
    if (k == '[' && wm.Focused() >= 0) {
        CancelCapture();
        wm.Minimize((ModernWindowKind)wm.Focused());
        // Minimizing changes focus immediately, not on some later update.
        SyncNativeFocus();
        return;
    }
    if (k == ']' && wm.Focused() >= 0) {
        CancelCapture();
        wm.ToggleMaximize((ModernWindowKind)wm.Focused());
        SyncNativeFocus();
        return;
    }
    // Keys go to the focused window. A native window receives everything the
    // desktop has not reserved; the reserved set keeps its meaning above.
    if (RouteKeyNative(k, down, modifiers)) return;
    if (k == 27 && wm.Focused() >= 0) {
        Close((ModernWindowKind)wm.Focused());
        return;
    }
    if (k == '5') {
        Open(ModernImage);
        return;
    }
    if (wm.Focused() == ModernGame) {
        if (k == 'r') {
            Clear(0);
            vm.Reset();
            Trace("APP RESTART OK\n");
        }
        return;
    }
    if (k == 'l') {
        CancelComposition();
        CancelCapture();
        launcher = true;
        queryLength = 0;
        queryCursor = 0;
        query[0] = 0;
        launcherSelected = 0;
        return;
    }
    if (k == 'b' && browserEnabled)
        LaunchBrowser();
    else if (k == 'f')
        ActivateTool(Workspace::Files);
    else if (k == 'k')
        ActivateTool(Workspace::Calculator);
    else if (k == 'n')
        NewDocument();
    else if (k == 'w') {
        desk.saved.wallpaper = (desk.saved.wallpaper + 1) % 3;
        desk.Changed(state.ticks);
        Trace("UI WALLPAPER\n");
    } else if (k == '1' || k == 'h')
        Open(ModernWelcome);
    else if (k == '2' || k == 'm')
        Open(ModernMonitor);
    else if (k == '3')
        Open(ModernApplications);
    else if (k == '4')
        Open(ModernSettings);
    else if (k == 's')
        Open(ModernTerminal);
    else if (k == 'r' && wm.Focused() == ModernApplications)
        ReloadDisk();
    else if (k == 'i')
        Install();
    else if (k == 't' && wm.Focused() == ModernSettings) {
        ApplyTheme(!lightTheme);
    } else if (k == 'c' && wm.Focused() == ModernSettings) {
        ApplyLocale(locale == gtos::i18n::English ? gtos::i18n::SimplifiedChinese
                                                  : gtos::i18n::English);
    } else if ((k == 'u') && wm.Focused() == ModernApplications) {
        if (store && store->Get(selected)) {
            CancelCapture();
            confirmRemove = true;
        } else
            Notice("No installed application to remove");
    } else if (k == '\n' || k == 'g') {
        Launch();
    } else if (k == 0x84 && wm.Focused() == ModernApplications && store &&
               selected + 1 < store->Count())
        ++selected;
    else if (k == 0x83 && wm.Focused() == ModernApplications && selected > 0)
        --selected;
}
void ModernDesktop::Pointer(const Input &e) {
    const int32_t x = e.x, y = e.y;
    needsDraw = true;
    if (e.type == 6) {
        if (!windowCapture && !launcher && !confirmRemove && wm.Hit(x,y) < 0 &&
            wm.WorkArea().Contains(x,y)) {
            CancelCapture();
            desk.menu = true;
            desk.menuX = x + 184 > (int)fb.Width() ? (int)fb.Width() - 184 : x;
            desk.menuY = y + 196 > (int)fb.Height() ? (int)fb.Height() - 196 : y;
        }
        return;
    }
    if (desk.menu && e.type == 3) {
        desk.menu = false;
        if (ModernRect{desk.menuX,desk.menuY,180,136}.Contains(x,y)) {
            int row = (y - desk.menuY) / 34;
            if (row == 0) NewDocument();
            if (row == 1) ActivateTool(Workspace::Files);
            if (row == 2) Open(ModernSettings);
            if (row == 3) {
                for (int i = 0; i < Workspace::Tools + Workspace::Documents; ++i) {
                    int rows = ((int)fb.Height() - 104) / 90;
                    desk.saved.icons[i] = {12 + i / rows * 100, 45 + i % rows * 90};
                }
                desk.Changed(state.ticks);
            }
        }
        return;
    }
    if (desk.moving >= 0 && e.type == 4) {
        int i = desk.moving;
        CancelCapture();
        if (x - desk.startX > 4 || desk.startX - x > 4 ||
            y - desk.startY > 4 || desk.startY - y > 4) {
            if (wm.Hit(x,y) < 0 && wm.WorkArea().Contains(x,y)) {
                int px = x - 46, py = y - 28;
                if (px > (int)fb.Width() - 92) px = (int)fb.Width() - 92;
                if (py > (int)fb.Height() - 132) py = (int)fb.Height() - 132;
                desk.saved.icons[i] = {px < 0 ? 0 : px, py < 32 ? 32 : py};
                desk.Changed(state.ticks);
                Trace("UI SHORTCUT MOVED\n");
            }
        } else if (i < Workspace::Tools) ActivateTool(i);
        else {
            desk.active = i - Workspace::Tools;
            ActivateTool(Workspace::Notes);
        }
        return;
    }
    // A native capture outranks hit testing: move/up go to the original handle
    // even when the pointer left the window or Hit would be -1.
    if (windowCapture && windowProvider) {
        if (e.type == 4 || e.type == 5) {
            int32_t slot = NativeSlotFor(windowCapture);
            if (slot >= 0) {
                const uint32_t captured = windowCapture;
                GtosInputEvent event;
                event.type = e.type == 4 ? GTOS_INPUT_POINTER_UP : GTOS_INPUT_POINTER_MOVE;
                const ModernRect r = wm.Window((ModernWindowKind)(ModernNative0 + slot)).bounds;
                const ModernRect content = NativeContentRect(r, windowViews[slot]);
                const auto& view = windowViews[slot];
                event.code = e.type == 4 ? 1 : 0;
                if (view.large)
                    event.code |= (unsigned)e.modifiers << GTOS_INPUT_POINTER_MODIFIER_SHIFT;
                event.x = NativeCoordinate(x - content.x, view.width, content.w, view.large);
                event.y = NativeCoordinate(y - content.y, view.height, content.h, view.large);
                // A reset or a refusal drops the capture; the event itself stays
                // queued when the application accepted it.
                ApplyRouteResult(windowProvider->RouteInput(captured, event), captured, false);
            } else {
                // The bound object is gone: there is nothing left to capture for.
                windowCapture = 0;
            }
            if (e.type == 4) {
                windowCapture = 0;
                leftDown = false;
            }
            return;
        }
    }
    if (e.type == 4) {
        leftDown = false;
        dragKind = -1;
        resizing = false;
        return;
    }
    if (e.type == 5) {
        if (launcher || confirmRemove) {
            CancelCapture();
            return;
        }
        if (leftDown && dragKind >= 0) {
            titleClickKind = -1;
            if (resizing)
                wm.Resize((ModernWindowKind)dragKind, dragWidth + x - dragX,
                          dragHeight + y - dragY);
            else
                wm.Move((ModernWindowKind)dragKind, x - dragX, y - dragY);
        }
        // Hover never changes focus; it only reports a position to the window
        // under the pointer when that point is inside its client content.
        if (!leftDown && windowProvider) {
            int32_t hitSlot = wm.Hit(x, y);
            if (hitSlot >= (int32_t)ModernNative0 && hitSlot < (int32_t)ModernWindowCount) {
                uint32_t slot = (uint32_t)(hitSlot - (int32_t)ModernNative0);
                const ModernRect content = NativeContentRect(
                    wm.Window((ModernWindowKind)hitSlot).bounds, windowViews[slot]);
                if (windowViews[slot].handle && content.Contains(x, y)) {
                    const auto& view = windowViews[slot];
                    GtosInputEvent event;
                    event.type = GTOS_INPUT_POINTER_MOVE;
                    event.code = view.large
                        ? (unsigned)e.modifiers << GTOS_INPUT_POINTER_MODIFIER_SHIFT : 0;
                    event.x = NativeCoordinate(x - content.x, view.width, content.w, view.large);
                    event.y = NativeCoordinate(y - content.y, view.height, content.h, view.large);
                    // Hover never creates a capture, but a reset still invalidates
                    // any capture held from an earlier press.
                    ApplyRouteResult(windowProvider->RouteInput(windowViews[slot].handle, event),
                                     windowViews[slot].handle, false);
                }
            }
        }
        return;
    }
    if (e.type != 3)
        return;
    CancelCapture();
    leftDown = true;
    if (confirmRemove) {
        int32_t mx = ((int32_t)fb.Width() - 430) / 2, my = ((int32_t)fb.Height() - 190) / 2;
        ModernRect cancel = {mx + 150, my + 132, 114, 34}, remove = {mx + 278, my + 132, 126, 34};
        if (cancel.Contains(x, y)) {
            confirmRemove = false;
            Notice("Removal canceled");
        } else if (remove.Contains(x, y))
            Remove();
        return;
    }
    if (y >= (int32_t)fb.Height() - ModernWindowManager::Bottom) {
        if (wm.DockItem(-1).Contains(x, y)) {
            CancelCapture();
            CancelComposition();
            launcher = !launcher;
            queryLength = 0;
            queryCursor = 0;
            query[0] = 0;
            launcherSelected = 0;
            return;
        }
        for (int32_t index = 0; index < ModernWindowManager::DockCount; ++index) {
            if (!wm.DockItem(index).Contains(x, y))
                continue;
            CancelComposition();
            launcher = false;
            ModernWindowKind k = (ModernWindowKind)index;
            const ModernWindow &w = wm.Window(k);
            if (k == ModernGame && !w.open) {
                Launch();
                return;
            }
            if (w.open && !w.minimized && wm.Focused() == k) {
                wm.Minimize(k);
                SyncNativeFocus();
            } else {
                Open(k);
            }
            return;
        }
        return;
    }
    if (launcher) {
        if (composer.Active()) {
            for (uint32_t i = 0; i < composer.CandidateCount(); ++i) {
                if (CandidateBox(i).Contains(x, y)) {
                    char committed[gtos::i18n::PinyinComposer::CommitCapacity];
                    uint32_t capacity = sizeof(query) - queryLength;
                    if (capacity > sizeof(committed))
                        capacity = sizeof(committed);
                    if (composer.Select(i, committed, capacity) ==
                        gtos::i18n::PinyinComposer::Committed)
                        AppendQuery(committed);
                    else
                        Notice("Search is full");
                    return;
                }
            }
            if (CandidatePanel().Contains(x, y))
                return;
        }
        int32_t ly = fb.Height() - ModernWindowManager::Bottom - 368;
        ModernRect menu = {wm.DockItem(-1).x - 6, ly, 330, 354};
        ModernRect inputToggle = {menu.x + 268, ly + 18, 42, 27};
        if (inputToggle.Contains(x, y)) {
            ToggleInput();
            return;
        }
        if (!menu.Contains(x, y)) {
            CancelComposition();
            launcher = false;
            return;
        }
        if (y >= ly + 62 && y < ly + 314) {
            uint8_t items[LauncherCapacity];
            uint32_t n = LauncherItems(items);
            int32_t first = launcherSelected >= 6 ? launcherSelected - 5 : 0;
            int32_t row = (y - ly - 62) / 42 + first;
            if (row >= 0 && row < (int32_t)n) {
                launcherSelected = row;
                LauncherActivate(items[row]);
            }
        }
        return;
    }
    int32_t hit = wm.Hit(x, y);
    if (hit < 0) {
        for (int i = Workspace::Tools + Workspace::Documents - 1; i >= 0; --i) {
            if ((!i && !browserEnabled) || (i >= Workspace::Tools &&
                !desk.saved.docs[i - Workspace::Tools].name[0])) continue;
            auto p = desk.saved.icons[i];
            if (ModernRect{p.x,p.y,92,78}.Contains(x,y)) {
                desk.moving = i;
                desk.startX = x;
                desk.startY = y;
                break;
            }
        }
        return;
    }
    ModernWindowKind k = (ModernWindowKind)hit;
    wm.Focus(k);
    // The focus changed on this press: give the window that just lost it its
    // reset before this event is routed anywhere.
    SyncNativeFocus();
    ModernRect r = wm.Window(k).bounds;
    // A press inside a native client area is delivered and becomes a capture, so
    // the matching release still arrives after the pointer leaves the window.
    if (k >= ModernNative0 && k < ModernWindowCount && windowProvider) {
        uint32_t slot = (uint32_t)(k - ModernNative0);
        const ModernRect content = NativeContentRect(r, windowViews[slot]);
        if (windowViews[slot].handle && content.Contains(x, y)) {
            const auto& view = windowViews[slot];
            GtosInputEvent event;
            event.type = GTOS_INPUT_POINTER_DOWN;
            event.code = 1;
            if (view.large)
                event.code |= (unsigned)e.modifiers << GTOS_INPUT_POINTER_MODIFIER_SHIFT;
            event.x = NativeCoordinate(x - content.x, view.width, content.w, view.large);
            event.y = NativeCoordinate(y - content.y, view.height, content.h, view.large);
            // A reset clears the old capture first; this down is already queued,
            // so the new capture is established after it.
            if (ApplyRouteResult(windowProvider->RouteInput(windowViews[slot].handle, event),
                                 windowViews[slot].handle, true))
                leftDown = true;
            return;
        }
    }
    if (y < r.y + ModernWindowManager::Title) {
        if (x >= r.x + r.w - 40) {
            Close(k);
            return;
        }
        if (x >= r.x + r.w - 76) {
            wm.ToggleMaximize(k);
            SyncNativeFocus();
            Trace("UI WINDOW MAXIMIZE\n");
            return;
        }
        if (x >= r.x + r.w - 112) {
            wm.Minimize(k);
            SyncNativeFocus();
            Trace("UI WINDOW MINIMIZE\n");
            return;
        }
        if (titleClickKind == k && state.ticks - lastTitleClick < 30) {
            wm.ToggleMaximize(k);
            SyncNativeFocus();
            titleClickKind = -1;
            return;
        }
        titleClickKind = k;
        lastTitleClick = state.ticks;
        dragKind = k;
        dragX = x - r.x;
        dragY = y - r.y;
        resizing = false;
        return;
    }
    if (!wm.Window(k).maximized && x >= r.x + r.w - 20 && y >= r.y + r.h - 20) {
        dragKind = k;
        dragX = x;
        dragY = y;
        dragWidth = r.w;
        dragHeight = r.h;
        resizing = true;
        return;
    }
    if (k == ModernWelcome) {
        for (int32_t i = 0; i < 4; ++i)
            if (wm.WelcomeItem(i).Contains(x, y)) {
                Open(wm.WelcomeTarget(i));
                return;
            }
    } else if (k == ModernApplications) {
        int32_t by = r.y + r.h - 68;
        ModernRect reload = {r.x + r.w - 142, r.y + 44, 120, 34};
        if (y >= r.y + 82 && y < r.y + 124 && x >= r.x + 22 && x < r.x + r.w - 22) {
            int index = (x - r.x - 22) * 4 / (r.w - 44);
            if (index || browserEnabled) {
                desk.moving = index;
                desk.startX = x;
                desk.startY = y;
            }
        } else if (reload.Contains(x, y))
            ReloadDisk();
        else if (y >= by && y < by + 34) {
            if (x >= r.x + 22 && x < r.x + 148)
                Launch();
            else if (x >= r.x + 158 && x < r.x + 304)
                Install();
            else if (x >= r.x + r.w - 140 && x < r.x + r.w - 20) {
                if (store && store->Get(selected)) {
                    CancelCapture();
                    confirmRemove = true;
                }
            }
        } else if (y >= r.y + 136 && y < r.y + r.h - 88 && x >= r.x + 20 && x < r.x + r.w - 20) {
            uint32_t visible = (r.h - 224) / 42;
            uint32_t first = selected >= visible ? selected - visible + 1 : 0;
            uint32_t i = first + (y - r.y - 136) / 42;
            if (store && i < store->Count())
                selected = i;
        }
    } else if (k == ModernSettings) {
        ModernRect english = {r.x + 24, r.y + 114, 196, 34};
        ModernRect chinese = {r.x + 234, r.y + 114, 196, 34};
        ModernRect dark = {r.x + 24, r.y + 188, 196, 70};
        ModernRect light = {r.x + 234, r.y + 188, 196, 70};
        if (english.Contains(x, y))
            ApplyLocale(gtos::i18n::English);
        else if (chinese.Contains(x, y))
            ApplyLocale(gtos::i18n::SimplifiedChinese);
        else if (dark.Contains(x, y) || light.Contains(x, y))
            ApplyTheme(light.Contains(x, y));
        else if (ModernRect{r.x + 24,r.y + 308,408,38}.Contains(x,y)) {
            desk.saved.wallpaper = (x - r.x - 24) / 136;
            desk.Changed(state.ticks);
            Trace("UI WALLPAPER\n");
        }
    } else if (k >= ModernFiles && k <= ModernCalculator) {
        WorkspaceClick(k, x - r.x, y - r.y);
    } else if (k == ModernGame) {
        ModernRect restart = {r.x + r.w - 114, r.y + 48, 90, 34};
        if (restart.Contains(x, y)) {
            Clear(0);
            vm.Reset();
            Trace("APP RESTART OK\n");
        }
    }
}
void ModernDesktop::Update(const SystemSnapshot &s) {
    if (s.ticks / 6000 != state.ticks / 6000 || s.memoryOK != state.memoryOK)
        needsDraw = true;
    state = s;
    // Native windows are synchronised on this deferred path only.
    SyncNativeWindows();
    // The provider serializes the copy; no user address is retained. Fixed
    // candidate storage keeps large snapshots off the kernel stack and rejects
    // bad frames without discarding the desktop's last valid image.
    if (imageProvider && imageProvider->CopyLatest(imageSeenGeneration, pendingImage) &&
        pendingImage.generation && pendingImage.generation != imageSeenGeneration) {
        imageSeenGeneration = pendingImage.generation;
        bool valid = pendingImage.width && pendingImage.width <= 32 &&
                     pendingImage.height && pendingImage.height <= 32;
        if (valid)
            for (uint32_t at = 0; at < pendingImage.width * pendingImage.height * 4; at += 4)
                if (pendingImage.rgba[at] > pendingImage.rgba[at + 3] ||
                    pendingImage.rgba[at + 1] > pendingImage.rgba[at + 3] ||
                    pendingImage.rgba[at + 2] > pendingImage.rgba[at + 3]) {
                    valid = false;
                    break;
                }
        if (valid) {
            image = pendingImage;
            Open(ModernImage);
        } else
            Notice("Native image unavailable");
    }
    while (eventRead != eventWrite) {
#ifndef GTOS_DESKTOP_HOST_TEST
        uint32_t flags;
        asm volatile("pushf; pop %0; cli" : "=r"(flags)::"memory");
#endif
        Input e = events[eventRead];
        eventRead = (eventRead + 1) % 128;
#ifndef GTOS_DESKTOP_HOST_TEST
        asm volatile("push %0; popf" ::"r"(flags) : "memory", "cc");
#endif
        if (e.type <= 2)
            Key(e.code, e.type == 1, e.modifiers);
        else
            Pointer(e);
    }
    if (overflow) {
        CancelComposition();
        overflow = false;
        CancelCapture();
        leftDown = false;
        dragKind = -1;
        for (uint32_t i = 0; i < 256; ++i)
            keys[i] = false;
        // The IRQ ring lost raw events, so every native window may have missed a
        // release: give each one the same reset the application needs.
        if (windowProvider) {
            for (uint32_t slot = 0; slot < ModernNativeCount; ++slot)
                if (windowHandles[slot]) windowProvider->ResetWindowInput(windowHandles[slot]);
            windowCapture = 0;
        }
        Notice("Input queue recovered; press the key again");
    }
    const ModernWindow &gameWindow = wm.Window(ModernGame);
    if (gameWindow.open && !gameWindow.minimized && state.ticks - lastStep >= 5) {
        lastStep = state.ticks;
        vm.Step(HeldKeys(), state.ticks);
        needsDraw = true;
    }
    if (notice && state.ticks - noticeAt >= 450) {
        notice = 0;
        needsDraw = true;
    }
    const ModernWindow &monitor = wm.Window(ModernMonitor);
    if (monitor.open && !monitor.minimized && state.ticks - lastMonitor >= 50) {
        lastMonitor = state.ticks;
        needsDraw = true;
    }
    if ((needsDraw || largeFrameDirty) && (state.ticks - lastFrame >= 2 || lastFrame == 0)) {
        if (needsDraw || !DrawLargeFrame()) Draw();
        lastFrame = state.ticks;
        needsDraw = largeFrameDirty = false;
    }
}
void ModernDesktop::Clear(uint8_t c) {
    for (uint32_t i = 0; i < sizeof(game); ++i)
        game[i] = c & 15;
}
void ModernDesktop::Rect(int32_t x, int32_t y, int32_t w, int32_t h, uint8_t c) {
    if (w <= 0 || h <= 0)
        return;
    int64_t rr = (int64_t)x + w, bb = (int64_t)y + h;
    int32_t r = rr > 272 ? 272 : (rr < 0 ? 0 : (int32_t)rr),
            b = bb > 128 ? 128 : (bb < 0 ? 0 : (int32_t)bb);
    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    for (int32_t j = y; j < b; ++j)
        for (int32_t i = x; i < r; ++i)
            game[j * 272 + i] = c & 15;
}
void ModernDesktop::Text(int32_t x, int32_t y, const char *text, uint8_t color) {
    if (!text)
        return;
    bool localized = false;
    if (bundledGame && locale == gtos::i18n::SimplifiedChinese) {
        if (EqualText(text, vm.Info().title)) {
            text = gtos::i18n::Text(locale, gtos::i18n::CatchTitle);
            y = 1;
            localized = true;
        } else if (EqualText(text, vm.Info().summary)) {
            text = gtos::i18n::Text(locale, gtos::i18n::CatchSummary);
            y = 109;
            localized = true;
        }
    }
    int64_t px = x;
    uint32_t offset = 0;
    for (uint32_t count = 0; count < 96 && offset < gtos::i18n::MaxTextBytes && text[offset];
         ++count) {
        gtos::i18n::DecodeResult cp =
            gtos::i18n::Decode(text + offset, gtos::i18n::MaxTextBytes - offset);
        if (!cp.bytes)
            break;
        offset += cp.bytes;
        if (px >= 272)
            break;
        if (cp.codepoint < 128) {
            if (px >= -5 && y >= -18 && y < 128) {
                const uint8_t *glyph = ModernGameGlyph((char)cp.codepoint);
                if (glyph)
                    for (int32_t row = 0; row < 7; ++row)
                        for (int32_t col = 0; col < 5; ++col)
                            if (glyph[row] & (1 << (4 - col)))
                                Rect((int32_t)px + col, y + row + (localized ? 6 : 0), 1, 1, color);
            }
            px += 6;
        } else {
            gtos::i18n::Glyph glyph = {};
            if (!gtos::i18n::LookupGlyph(cp.codepoint, 1, glyph))
                gtos::i18n::LookupGlyph(0xFFFD, 1, glyph);
            if (px >= -(int64_t)glyph.width && y >= -(int32_t)glyph.height && y < 128) {
                for (uint32_t row = 0; row < glyph.height; ++row)
                    for (uint32_t col = 0; col < glyph.width; ++col) {
                        uint32_t at = row * glyph.width + col;
                        uint8_t alpha =
                            at & 1 ? glyph.pixels[at / 2] & 15 : glyph.pixels[at / 2] >> 4;
                        if (alpha >= 7)
                            Rect((int32_t)px + col, y + row, 1, 1, color);
                    }
            }
            px += glyph.advance;
        }
    }
}
void ModernDesktop::Number(int32_t x, int32_t y, int32_t v, uint8_t c) {
    char out[13], rev[10];
    uint32_t n = 0, k = 0, u = v < 0 ? 0u - (uint32_t)v : (uint32_t)v;
    do {
        rev[n++] = '0' + u % 10;
        u /= 10;
    } while (u);
    if (v < 0)
        out[k++] = '-';
    while (n)
        out[k++] = rev[--n];
    out[k] = 0;
    Text(x, y, out, c);
}

void ModernDesktop::ReportNativeImagePresented() {
    const ModernWindow &window = wm.Window(ModernImage);
    const bool visible = image.generation && imageScale > 0 && window.open &&
                         !window.minimized && wm.Focused() == ModernImage &&
                         !launcher && !confirmRemove;
    if (!visible) {
        imageTraceVisible = false;
        return;
    }
    const ModernRect &r = window.bounds;
    if (imageTraceVisible && imageTraceGeneration == image.generation &&
        imageTraceX == imageX && imageTraceY == imageY && imageTraceScale == imageScale &&
        imageTraceBounds.x == r.x && imageTraceBounds.y == r.y &&
        imageTraceBounds.w == r.w && imageTraceBounds.h == r.h)
        return;
    imageTraceVisible = true;
    imageTraceGeneration = image.generation;
    imageTraceX = imageX;
    imageTraceY = imageY;
    imageTraceScale = imageScale;
    imageTraceBounds = r;
    const uint32_t values[] = {image.generation, image.width, image.height,
                              (uint32_t)imageX, (uint32_t)imageY, (uint32_t)imageScale,
                              (uint32_t)r.x, (uint32_t)r.y, (uint32_t)r.w, (uint32_t)r.h};
    // Emit only after framebuffer Present, so submission alone is no receipt.
    TraceImage("GTOS NATIVE IMAGE PRESENTED V1 generation=? width=? height=? x=? y=? scale=? window_x=? window_y=? window_w=? window_h=?\n", values);
}
