#include <common/boot_log.h>
#include <gui/modern_desktop.h>
using namespace gtos::gui;
static const char *titles[] = {"Welcome", "Applications", "System monitor", "Appearance",
                               "Catch", "Native image", "GTOS Shell", "Files", "Notes", "Calculator",
                               "Native window 1", "Native window 2",
                               "Native window 3", "Native window 4"};
static const char *dockTitles[] = {"Home", "Apps", "Monitor", "Settings", "Catch"};
static const uint32_t gamePalette[] = {0x101923, 0x182633, 0x243744, 0x354D5A, 0x517080, 0x809BA9,
                                       0xBCD1D5, 0xEAF1ED, 0xEEDF83, 0x81CB9B, 0x86C5D5, 0xB7B1DA,
                                       0xEDAA79, 0xDD8290, 0xCF9CBB, 0xFFFFFF};
namespace {
uint32_t Gradient(uint32_t a, uint32_t b, int32_t at, int32_t length) {
    uint32_t color = 0;
    for (int shift = 0; shift <= 16; shift += 8)
        color |= (((a >> shift & 255) * (length - at) + (b >> shift & 255) * at) / length) << shift;
    return color;
}

// A scanline sky and lake, with three folded ridges. Coordinates are in
// thousandths of the display so the peaks stay in frame on widescreen modes.
void Landscape(gtos::drivers::Framebuffer &fb, bool day) {
    const int32_t w = fb.Width(), h = fb.Height(), horizon = h * 68 / 100;
    const uint32_t zenith = day ? 0x70BCEF : 0x14234B, dusk = day ? 0xD6F0FC : 0x5866A0;
    const uint32_t shore = day ? 0xFFF1CF : 0xF4AF9D;
    for (int32_t y = 0; y < horizon; ++y) {
        int32_t split = horizon * 2 / 3;
        fb.Rect(0, y, w, 1, y < split ? Gradient(zenith, dusk, y, split)
                                      : Gradient(dusk, shore, y - split, horizon - split));
    }
    const int32_t cx = w * 81 / 100, cy = h * 19 / 100, radius = h / 21;
    if (!day) {
        for (int32_t i = 0; i < 92; ++i) {
            int32_t x = (i * 733 + 113) % 997 * w / 997;
            int32_t y = (i * i * 71 + 83) % 991 * h / 2600;
            fb.Blend(x, y, 0xFEFBDF, 4 + i % 10);
            if (i % 9 == 0) {
                fb.Blend(x - 1, y, 0xD2EBFF, 4);
                fb.Blend(x + 1, y, 0xD2EBFF, 4);
                fb.Blend(x, y - 1, 0xD2EBFF, 6);
                fb.Blend(x, y + 1, 0xD2EBFF, 6);
            }
        }
    }
    for (int32_t y = -radius; y <= radius; ++y) {
        int32_t dx = 0;
        while ((dx + 1) * (dx + 1) + y * y <= radius * radius)
            ++dx;
        fb.Rect(cx - dx, cy + y, 2 * dx + 1, 1, day ? 0xFFF2BC : 0xFFF1DB);
    }
    static const int32_t ridges[][17] = {
        {413, 326, 451, 373, 460, 506, 442, 416, 492, 536, 471, 503, 395, 457, 352, 416, 362},
        {420, 468, 428, 497, 536, 519, 585, 510, 569, 598, 573, 509, 553, 492, 535, 459, 492},
        {498, 546, 572, 612, 600, 636, 661, 680, 680, 669, 644, 651, 616, 607, 579, 558, 511}};
    const uint32_t ridge[] = {day ? 0x88B5D1u : 0x535D91u, day ? 0x568EA6u : 0x334772u,
                              day ? 0x266E79u : 0x1B3357u};
    for (int32_t i = 0; i < 3; ++i) {
        for (int32_t j = 0; j < 16; ++j) {
            int32_t x0 = w * j / 16, x1 = w * (j + 1) / 16;
            int32_t y0 = h * ridges[i][j] / 1000, y1 = h * ridges[i][j + 1] / 1000;
            for (int32_t x = x0; x < x1; ++x) {
                int32_t top = y0 + (y1 - y0) * (x - x0) / (x1 - x0);
                fb.Rect(x, top, 1, horizon - top, ridge[i]);
                if (i == 0 && y1 < y0)
                    fb.Rect(x, top, 1, (x1 - x) * (y0 - y1) / (x1 - x0),
                            day ? 0xACCADB : 0x777BA6);
            }
        }
    }
    for (int32_t y = horizon; y < h; ++y)
        fb.Rect(0, y, w, 1, Gradient(day ? 0x98DDDF : 0x657FA2, day ? 0x327F99 : 0x102541,
                                     y - horizon, h - horizon));
    for (int32_t i = 0; i < 45; ++i) {
        int32_t y = horizon + i * h / 180;
        fb.Rect(cx + (i * 31 % 45 - 22) * radius / 28, y, radius * (1 + i * 13 % 9) / 7,
                1, day ? 0xD1ECEA : 0x95ACCA);
    }
    // Near banks and fir silhouettes frame the water, leaving the centre still.
    uint32_t ink = day ? 0x154F60 : 0x0E1F39;
    for (int32_t side = 0; side < 2; ++side) {
        for (int32_t y = h * 72 / 100; y < h; ++y) {
            int32_t reach = (y - h * 72 / 100) * w / h;
            fb.Rect(side ? w - reach : 0, y, reach, 1, ink);
        }
        for (int32_t i = 0; i < 24; ++i) {
            int32_t x = i * w / 120, base = h * (720 + i * 9) / 1000;
            int32_t size = h * (30 + (i * 41 + side * 67) % 106) * (26 - i) / 26000;
            for (int32_t y = 0; y < size; ++y) {
                int32_t span = y / 6 + y % (size / 4 + 1) / 4;
                fb.Rect((side ? w - x : x) - span, base - size + y, 2 * span + 1, 1, ink);
            }
        }
    }
}

uint32_t IconColor(int32_t kind) {
    static const uint32_t colors[] = {0x3D7BF4, 0x7961DF, 0x098579, 0x4363A1, 0xBD5A28,
                                      0xA44C98, 0x36435E, 0xD59229, 0x15897D, 0x7861D2};
    return kind == 24 ? 0x2675E8 : colors[kind <= ModernCalculator ? kind : ModernApplications];
}
} // namespace

void ModernDesktop::Button(int32_t x, int32_t y, int32_t w, const char *t, bool primary,
                           bool danger) {
    Theme c = Colors();
    bool hover = ModernRect{x, y, w, 34}.Contains(mouseX, mouseY);
    uint32_t fill = danger ? (lightTheme ? 0xB93850 : 0x953B50) : (primary ? c.accent : c.raised);
    paint.Rounded(x, y, w, 34, 9, hover ? Gradient(fill, c.text, 1, 8) : fill);
    paint.Text(x + (w - paint.TextWidth(t)) / 2, y + 8, t,
               danger ? 0xFFFFFF : (primary ? c.accentText : c.text));
}
void ModernDesktop::Draw() {
    Theme c = Colors();
    imageScale = 0;
    fb.ResetClip();
    int32_t width = fb.Width(), height = fb.Height();
    if (!desk.saved.wallpaper)
        Landscape(fb, lightTheme);
    else {
        bool sea = desk.saved.wallpaper == 1;
        for (int y = 0; y < height; ++y)
            fb.Rect(0, y, width, 1, Gradient(sea ? 0x103657 : 0x472956,
                                           sea ? 0x77D8C1 : 0xFFAE82, y, height));
        const uint32_t waves[] = {0x298A96, 0x17697C, 0x174D68, 0x11364E};
        const uint32_t hills[] = {0xC86B78, 0x98496A, 0x623768, 0x372653};
        int radius = height / 13;
        for (int row = -radius; row <= radius; ++row) {
            int dx = 0;
            while ((dx+1)*(dx+1) + row*row <= radius*radius) ++dx;
            fb.Rect(width*3/4-dx, height/4+row, 2*dx+1, 1, sea ? 0xB6F4DE : 0xFFDDAC);
        }
        for (int row = 0; row < 4; ++row)
            for (int x = 0; x < width; ++x) {
                int t = ((x * 1240 / width + row * 311) % 1400) - 700;
                int arc = (t*t / 1000 - 245) * (row & 1 ? -1 : 1);
                int top = height * (500 + 106*row + arc/2) / 1000;
                fb.Rect(x, top, 1, height-top, sea ? waves[row] : hills[row]);
            }
    }
    DrawWorkspace();
    fb.Rect(0, 0, width, ModernWindowManager::Top, lightTheme ? 0xEEF6FF : 0x101B30);
    paint.Icon(15, 6, 0, c.accent);
    paint.Text(42, 6, "GTOS", c.text);
    fb.Rect(94, 8, 1, 14, c.line);
    paint.Text(108, 6, Label("Workspace"), c.muted);
    const char *input = pinyinInput ? Label("Pinyin") : "EN";
    const uint32_t minutes = state.ticks / 6000;
    int32_t at = width - 32 - paint.TextWidth(Label("min"));
    paint.Text(at, 6, Label("min"), c.muted);
    at -= 6;
    for (uint32_t n = minutes; ; n /= 10) {
        at -= 9;
        if (n < 10)
            break;
    }
    paint.Number(at, 6, minutes, c.text);
    at -= 6 + paint.TextWidth(Label("Up"));
    paint.Text(at, 6, Label("Up"), c.muted);
    fb.Rect(at - 16, 8, 1, 14, c.line);
    paint.Text(at - 32 - paint.TextWidth(input), 6, input, c.text);
    for (uint32_t z = 0; z < ModernWindowCount; ++z) {
        ModernWindowKind k = wm.At(z);
        if (wm.Window(k).open && !wm.Window(k).minimized)
            DrawWindow(k);
    }
    fb.ResetClip();
    int32_t dy = height - ModernWindowManager::Bottom;
    ModernRect menu = wm.DockItem(-1);
    paint.Rounded(menu.x - 6, dy + 1, 590, 46, 12, c.panel);
    bool highlighted = launcher || menu.Contains(mouseX, mouseY);
    paint.Rounded(menu.x, menu.y, menu.w, menu.h, 9, highlighted ? c.raised : c.accent);
    paint.Icon(menu.x + 11, menu.y + 8, ModernApplications, highlighted ? c.text : c.accentText);
    fb.Rect(menu.x + 46, dy + 13, 1, 22, c.line);
    for (int32_t i = 0; i < ModernWindowManager::DockCount; ++i) {
        ModernRect cell = wm.DockItem(i);
        bool focused = wm.Focused() == i && !launcher;
        if (focused || cell.Contains(mouseX, mouseY))
            paint.Rounded(cell.x, cell.y, cell.w, cell.h, 8, c.raised);
        paint.Rounded(cell.x + 5, cell.y + 4, 26, 26, 7, IconColor(i));
        paint.Icon(cell.x + 9, cell.y + 8, i, 0xFFFFFF);
        paint.Text(cell.x + 38, cell.y + 8, Label(dockTitles[i]), focused ? c.text : c.muted);
        if (wm.Window((ModernWindowKind)i).open)
            paint.Rounded(cell.x + 42, dy + 42, 18, 3, 1,
                          wm.Window((ModernWindowKind)i).minimized ? c.muted : c.accent);
    }
    if (notice && state.ticks - noticeAt < 450) {
        int32_t nw = paint.TextWidth(Label(notice)) + 26;
        if (nw > width - 32)
            nw = width - 32;
        paint.Rounded((width - nw) / 2, dy - 35, nw, 27, 7, c.raised);
        fb.SetClip((width - nw) / 2 + 8, dy - 34, nw - 16, 25);
        paint.Text((width - nw) / 2 + 13, dy - 30, Label(notice), c.text);
        fb.ResetClip();
    }
    if (launcher) {
        DrawLauncher();
        if (composer.Active())
            DrawComposition();
    }
    if (desk.moving >= 0 && (mouseX != desk.startX || mouseY != desk.startY))
        DrawShortcut(desk.moving, mouseX-46, mouseY-28);
    if (desk.menu) {
        const char *actions[] = {"New file", "Files", "Wallpaper", "Arrange icons"};
        paint.Rounded(desk.menuX, desk.menuY, 180, 136, 10, c.panel);
        for (int i = 0; i < 4; ++i) {
            int y = desk.menuY + i * 34;
            if (ModernRect{desk.menuX,y,180,34}.Contains(mouseX,mouseY))
                paint.Rounded(desk.menuX + 4, y + 2, 172, 30, 7, c.raised);
            paint.Text(desk.menuX + 18, y + 8, Label(actions[i]), c.text);
        }
    }
    if (wm.Focused() == ModernNotes && !launcher && composer.Active()) DrawComposition();
    if (confirmRemove)
        DrawModal();
    DrawPointer();
    fb.Present();
    ReportNativeImagePresented();
}
void ModernDesktop::DrawPointer() {
    int32_t mx = mouseX, my = mouseY;
    for (int32_t y = 0; y < 17; ++y)
        for (int32_t x = 0; x <= y / 2; ++x)
            fb.Pixel(mx + x, my + y, (x == 0 || x == y / 2 || y == 16) ? 0x081119 : 0xFAFCFE);
    fb.Rect(mx + 5, my + 13, 3, 7, 0x081119);
    fb.Rect(mx + 6, my + 13, 1, 6, 0xFAFCFE);
}
void ModernDesktop::DrawResizeGrip(const ModernRect &r) {
    const uint32_t color = Colors().muted;
    for (int32_t i = 0; i < 3; ++i)
        fb.Rect(r.x + r.w - 6 - i * 4, r.y + r.h - 5 - i * 4, 2, 2, color);
}
bool ModernDesktop::DrawLargeFrame() {
    // Only a new client frame is pending. A move, focus change or desktop
    // overlay must repaint the whole scene in stacking order instead.
    const int32_t slot = NativeSlotFor(largeWindowHandle);
    if (slot < 0 || wm.Focused() != (int32_t)ModernNative0 + slot || launcher ||
        confirmRemove || notice || desk.menu || desk.moving >= 0) return false;
    const ModernWindow &window = wm.Window((ModernWindowKind)(ModernNative0 + slot));
    const NativeWindowView &view = windowViews[slot];
    if (!window.open || window.minimized || !view.large || !view.frameGeneration ||
        view.frameGeneration != largeWindowGeneration ||
        !windowProvider->ContainsWindow(view.handle)) return false;
    const ModernRect content = NativeContentRect(window.bounds, view);
    if (!content.w || !content.h) return false;
    // BlitRgba samples floor(destination * sourceSize / displaySize).
    // Invert both half-open edges with ceil, keeping the full blit origin.
    const auto edge = [](unsigned coordinate, unsigned source, unsigned display) {
        return (int32_t)((coordinate * display + source - 1) / source);
    };
    const int32_t left = edge(largeDamage.left, view.width, content.w);
    const int32_t top = edge(largeDamage.top, view.height, content.h);
    const int32_t right = edge(largeDamage.right, view.width, content.w);
    const int32_t bottom = edge(largeDamage.bottom, view.height, content.h);
    if (left == right || top == bottom) return true;
    fb.SetClip(content.x + left, content.y + top, right - left, bottom - top);
    // Blend translucent pixels against the panel in the same pass. An opaque
    // browser frame needs no preliminary fill of the damaged rectangle.
    const uint32_t panel = Colors().panel;
    fb.BlitRgba(content.x, content.y, content.w, content.h, largeWindowFrame,
                view.width, view.height, &panel);
    if (!window.maximized) DrawResizeGrip(window.bounds);
    DrawPointer();
    fb.ResetClip();
    fb.Present();
    return true;
}
void ModernDesktop::DrawWindow(ModernWindowKind k) {
    Theme c = Colors();
    const ModernWindow &window = wm.Window(k);
    ModernRect r = window.bounds;
    bool focus = wm.Focused() == k && !launcher;
    fb.ResetClip();
    if (!window.maximized)
        paint.Rounded(r.x + 3, r.y + 5, r.w, r.h, 11, lightTheme ? 0x557A91 : 0x08121B);
    paint.Rounded(r.x, r.y, r.w, r.h, window.maximized ? 0 : 11, c.panel);
    fb.Rect(r.x, r.y + 38, r.w, 1, c.line);
    paint.Icon(r.x + 14, r.y + 11, k, focus ? c.accent : c.muted);
    paint.Text(r.x + 42, r.y + 11, k == ModernGame ? GameTitle() :
               k >= ModernNative0 && windowViews[k - ModernNative0].large ? "Chromium" : Label(titles[k]),
               focus ? c.text : c.muted);
    int32_t bx = r.x + r.w - 98;
    if (focus && mouseY >= r.y && mouseY < r.y + ModernWindowManager::Title &&
        mouseX >= bx - 14 && mouseX < r.x + r.w) {
        int32_t control = (mouseX - bx + 14) / 36;
        if (control > 2) control = 2;
        paint.Rounded(bx - 10 + 36 * control, r.y + 6, 30, 26, 7,
                      control == 2 ? 0xC73D54 : c.raised);
    }
    fb.Rect(bx, r.y + 21, 11, 2, c.muted);
    paint.Outline(bx + 36, r.y + 14, 10, 10, c.muted);
    for (int32_t i = 0; i < 10; ++i) {
        fb.Pixel(bx + 71 + i, r.y + 14 + i, c.muted);
        fb.Pixel(bx + 80 - i, r.y + 14 + i, c.muted);
    }
    fb.SetClip(r.x + 1, r.y + 39, r.w - 2, r.h - 40);
    if (k == ModernWelcome)
        DrawWelcome(r);
    else if (k == ModernApplications)
        DrawApplications(r);
    else if (k == ModernMonitor)
        DrawMonitor(r);
    else if (k == ModernSettings)
        DrawSettings(r);
    else if (k == ModernGame)
        DrawGame(r);
    else if (k == ModernImage)
        DrawNativeImage(r);
    else if (k == ModernTerminal)
        DrawShell(r);
    else if (k >= ModernFiles && k <= ModernCalculator)
        DrawWorkspaceApp(k, r);
    else if (k >= ModernNative0 && k < ModernWindowCount)
        DrawNativeSlot(r, (uint32_t)(k - ModernNative0));
    fb.ResetClip();
    if (focus) {
        fb.Rect(r.x + 11, r.y, 40, 2, c.accent);
        if (!window.maximized) DrawResizeGrip(r);
    }
}
void ModernDesktop::DrawWelcome(const ModernRect &r) {
    Theme c = Colors();
    const int32_t center = r.x + r.w / 2, top = wm.WelcomeItem(0).y;
    const char *heading = Label("Welcome to GTOS");
    paint.Text(center - paint.TextWidth(heading, 2) / 2, top - 66, heading, c.text, 2);
    for (int32_t i = 0; i < 4; ++i) {
        ModernRect item = wm.WelcomeItem(i);
        ModernWindowKind kind = wm.WelcomeTarget(i);
        bool hover = wm.Focused() == ModernWelcome && !launcher && item.Contains(mouseX, mouseY);
        if (hover)
            paint.Rounded(item.x, item.y, item.w, item.h, 11, c.raised);
        const int32_t mid = item.x + item.w / 2;
        paint.Rounded(mid - 25, item.y + 7, 50, 50, 12, IconColor(kind));
        paint.Icon(mid - 18, item.y + 14, kind, 0xFFFFFF, 2);
        const char *name = kind == ModernTerminal ? titles[kind] : Label(dockTitles[kind]);
        paint.Text(mid - paint.TextWidth(name) / 2, item.y + 66, name, hover ? c.accent : c.text);
    }
    if (liveSession || !state.memoryOK) {
        const char *status = Label(!state.memoryOK ? "Memory needs attention"
                                                   : "LIVE SESSION: apps and settings stay in RAM.");
        paint.Text(center - paint.TextWidth(status) / 2, top + 99, status, c.muted);
    }
}
void ModernDesktop::DrawApplications(const ModernRect &r) {
    Theme c = Colors();
    int32_t x = r.x + 22;
    paint.Text(x, r.y + 53, Label("Your applications"), c.text);
    Button(r.x + r.w - 142, r.y + 44, 120, Label(liveSession ? "Reload RAM" : "Reload disk"));
    for (int i = 0; i < Workspace::Tools; ++i) {
        int start = x + (r.w - 44) * i / 4, w = (r.w - 44) / 4 - 5;
        int kind = i ? ModernFiles + i - 1 : 24;
        paint.Rounded(start, r.y + 82, w, 42, 8, c.raised);
        paint.Icon(start + 8, r.y + 94, kind, !i && !browserEnabled ? c.muted : IconColor(kind));
        paint.Text(start + 32, r.y + 94, !i && !browserEnabled ? Label("Unavailable") : ToolName(i),
                   !i && !browserEnabled ? c.muted : c.text);
    }
    uint32_t count = store ? store->Count() : 0, visible = (r.h - 224) / 42;
    if (!visible)
        visible = 1;
    uint32_t first = selected >= visible ? selected - visible + 1 : 0;
    if (!count) {
        paint.Rounded(x, r.y + 134, r.w - 44, r.h - 242, 8, c.raised);
        paint.Icon(x + 19, r.y + 135, 4, c.accent, 2);
        paint.Text(x + 72, r.y + 129, Label("Start with a little play"), c.text);
        paint.Text(x + 72, r.y + 154, Label("Install the Catch package from your boot media."),
                   c.muted);
    } else
        for (uint32_t row = 0; row < visible; ++row) {
            uint32_t i = first + row;
            const gtos::storage::AppInfo *a = store->Get(i);
            if (!a)
                break;
            int32_t y = r.y + 136 + row * 42;
            paint.Rounded(x, y, r.w - 44, 38, 5, i == selected ? c.raised : c.panel);
            if (i == selected)
                fb.Rect(x, y + 7, 3, 24, c.accent);
            paint.Icon(x + 13, y + 11, 4, c.accent);
            fb.SetClip(x + 46, y + 2, r.w - 216, 35);
            paint.Text(x + 46, y + 4, AppTitle(a), c.text);
            paint.Text(x + 46, y + 21, a->id, c.muted);
            fb.SetClip(r.x + 1, r.y + 39, r.w - 2, r.h - 40);
            paint.Number(r.x + r.w - 136, y + 12, a->length, c.muted);
            paint.Text(r.x + r.w - 84, y + 12, Label("bytes"), c.muted);
        }
    if (count > visible) {
        paint.Text(r.x + r.w - 124, r.y + r.h - 90, Label("More: Up / Down"), c.muted);
    }
    int32_t by = r.y + r.h - 68;
    Button(x, by, 126, Label("Open  /  Enter"), true);
    Button(r.x + 158, by, 146, Label("Install package"));
    Button(r.x + r.w - 140, by, 120, Label("Remove"), false, true);
    paint.Text(x, r.y + r.h - 24, Label("I Install  U Remove  R Reload  Up / Down Select"), c.muted);
}
uint32_t ModernDesktop::BootLogRows() const {
    int32_t available = wm.Window(ModernMonitor).bounds.h - 174;
    uint32_t rows = available > 20 ? (uint32_t)available / 20 : 1;
    return rows > 30 ? 30 : rows;
}
void ModernDesktop::DrawBootLog(const ModernRect &r) {
    Theme c = Colors();
    int32_t x = r.x + 24, y = r.y + 56;
    uint32_t total = gtos::common::BootLog::Lines(), rows = BootLogRows();
    uint32_t last = total > rows ? total - rows : 0;
    if (bootLogFirst > last)
        bootLogFirst = last;
    // Fixed controls use the catalog; kernel log lines retain their original text.
    paint.Text(x, y, Label("BOOT LOG / IN RAM"), c.accent);
    paint.Text(r.x + r.w - 144, y, Label("Lines"), c.muted);
    paint.Number(r.x + r.w - 88, y, total, c.text);
    paint.Text(x, y + 24, Label("RAM logs; no log disk writes. Reboot clears."), c.muted);
    paint.Rounded(x, r.y + 106, r.w - 48, r.h - 174, 5, c.raised);
    char line[96];
    for (uint32_t row = 0; row < rows && bootLogFirst + row < total; ++row) {
        if (!gtos::common::BootLog::ReadLine(bootLogFirst + row, line, sizeof(line)))
            break;
        uint32_t length = 0;
        while (length + 1 < sizeof(line) && line[length])
            ++length;
        bool shortened = false;
        while (length && paint.TextWidth(line) > r.w - 112) {
            line[--length] = 0;
            shortened = true;
        }
        if (shortened && length >= 3) {
            line[length - 3] = '.';
            line[length - 2] = '.';
            line[length - 1] = '.';
        }
        int32_t ly = r.y + 108 + (int32_t)row * 20;
        paint.Number(x + 8, ly, bootLogFirst + row + 1, c.muted);
        fb.SetClip(x + 54, ly, r.w - 106, 20);
        paint.Text(x + 54, ly, line, c.text);
        fb.SetClip(r.x + 1, r.y + 39, r.w - 2, r.h - 40);
    }
    int32_t statusY = r.y + r.h - 58;
    paint.Text(x, statusY, Label("Bytes"), c.muted);
    paint.Number(x + 48, statusY, gtos::common::BootLog::Bytes(), c.text);
    paint.Text(x + 130, statusY, Label("Dropped"), c.muted);
    paint.Number(x + 206, statusY, gtos::common::BootLog::Dropped(), c.text);
    paint.Text(r.x + r.w - 144, statusY, Label("Line"), c.muted);
    paint.Number(r.x + r.w - 88, statusY, total ? bootLogFirst + 1 : 0, c.text);
    paint.Text(x, r.y + r.h - 29, Label("Up/Down scroll  B/Esc monitor"), c.muted);
}
void ModernDesktop::DrawMonitor(const ModernRect &r) {
    if (bootLogView) {
        DrawBootLog(r);
        return;
    }
    Theme c = Colors();
    int32_t x = r.x + 24, y = r.y + 56;
    paint.Text(x, y, Label("Hardware & kernel"), c.text);
    paint.Text(r.x + r.w - 144, y, Label("B Boot log"), c.accent);
    int32_t half = (r.w - 60) / 2;
    paint.Rounded(x, y + 32, half, 84, 8, c.raised);
    paint.Rounded(x + half + 12, y + 32, half, 84, 8, c.raised);
    paint.Text(x + 14, y + 42, Label("PHYSICAL MEMORY"), c.muted);
    paint.Number(x + 14, y + 65, state.ramMiB, c.text, 2);
    paint.Text(x + 109, y + 81, "MiB", c.muted);
    paint.Text(x + half + 26, y + 42, Label("PROCESSORS"), c.muted);
    paint.Number(x + half + 26, y + 65, state.logicalCPUs, c.text, 2);
    paint.Text(x + half + 68, y + 81, Label("detected"), c.muted);
    paint.Text(x + half + 80 + paint.TextWidth(Label("detected")), y + 81, state.vendor, c.muted);
    int32_t row = y + 132;
    paint.Text(x, row, Label("Free physical pages"), c.muted);
    paint.Number(x + 192, row, state.freePages, c.text);
    paint.Text(x, row + 23, Label("Heap used / KiB"), c.muted);
    paint.Number(x + 192, row + 23, state.heapUsedKiB, c.text);
    paint.Text(x + 244, row + 23, "/", c.muted);
    paint.Number(x + 260, row + 23, state.heapKiB, c.text);
    uint32_t used =
        state.heapKiB ? (state.heapUsedKiB > state.heapKiB ? state.heapKiB : state.heapUsedKiB) : 0;
    fb.Rect(x, row + 45, r.w - 48, 5, c.raised);
    if (state.heapKiB) {
        uint64_t remaining = (uint64_t)(r.w - 48) * used;
        uint32_t length = 0;
        while (remaining >= state.heapKiB) {
            remaining -= state.heapKiB;
            ++length;
        }
        fb.Rect(x, row + 45, length, 5, c.accent);
    }
    paint.Text(x, row + 60, Label("Kernel workers"), c.muted);
    paint.Number(x + 192, row + 60, state.workerCPUs, c.text);
    paint.Text(x + 226, row + 60, Label("Busy / failed"), c.muted);
    paint.Number(x + 404, row + 60, state.busyWorkers, c.accent);
    paint.Text(x + 432, row + 60, "/", c.muted);
    paint.Number(x + 447, row + 60, state.workerFailures, state.workerFailures ? 0xF29B9B : c.text);
    paint.Text(x, row + 80, Label("Scheduling CPUs"), c.muted);
    paint.Number(x + 192, row + 80, state.onlineCPUs, c.text);
    paint.Text(x + 226, row + 80, Label("Parked APs"), c.muted);
    paint.Number(x + 404, row + 80, state.parkedAPs, c.accent);
    paint.Text(x, row + 100, Label("Tasks / switches"), c.muted);
    paint.Number(x + 192, row + 100, state.taskCount, c.text);
    paint.Text(x + 223, row + 100, "/", c.muted);
    paint.Number(x + 240, row + 100, state.contextSwitches, c.text);
    paint.Text(x, row + 120, Label(liveSession ? "Live RAM / KiB" : "App disk / MiB"), c.muted);
    paint.Number(x + 192, row + 120, liveSession ? 261 / 2 : state.diskSectors / 2048, c.text);
    paint.Text(x + 240, row + 120,
               store && store->Mounted() ? Label("Mounted") : Label("Unavailable"),
               store && store->Mounted() ? c.accent : 0xEAA2A2);
    paint.Text(x, row + 140, Label("Completed jobs"), c.muted);
    paint.Number(x + 192, row + 140, state.completedJobs, c.text);
    paint.Text(x + 338, row + 140, state.workPoolOK ? Label("Workers OK") : Label("Check workers"),
               state.workPoolOK ? c.accent : c.muted);
    fb.Rect(x, r.y + r.h - 50, r.w - 48, 1, c.line);
    paint.Text(x, r.y + r.h - 35, state.memoryOK ? Label("Heap OK") : Label("Heap FAIL"),
               state.memoryOK ? c.accent : 0xF29B9B);
    paint.Text(x + 105, r.y + r.h - 35,
               state.schedulerOK ? Label("Scheduler OK") : Label("Scheduler FAIL"),
               state.schedulerOK ? c.accent : 0xF29B9B);
    paint.Text(x + 262, r.y + r.h - 35,
               state.pagingEnabled
                   ? (state.writeProtectEnabled ? Label("Paging + WP") : Label("Paging on"))
                   : Label("Paging off"),
               c.muted);
}
void ModernDesktop::DrawSettings(const ModernRect &r) {
    Theme c = Colors();
    int32_t x = r.x + 24;
    paint.Text(x, r.y + 58, Label("Choose an appearance. Changes apply immediately."), c.text);
    paint.Text(x, r.y + 90, Label("Display language"), c.muted);
    Button(x, r.y + 114, 196, gtos::i18n::Text(locale, gtos::i18n::EnglishName),
           locale == gtos::i18n::English);
    Button(x + 210, r.y + 114, 196, gtos::i18n::Text(locale, gtos::i18n::SimplifiedChineseName),
           locale == gtos::i18n::SimplifiedChinese);
    paint.Text(x, r.y + 164, Label("Appearance"), c.muted);
    uint32_t backgrounds[] = {0x5866A0, 0x98DDDF}, surfaces[] = {0x182338, 0xF8FAFF};
    for (uint32_t i = 0; i < 2; ++i) {
        int32_t px = x + i * 210;
        paint.Rounded(px, r.y + 188, 196, 70, 8, backgrounds[i]);
        paint.Rounded(px + 16, r.y + 200, 122, 45, 5, surfaces[i]);
        fb.Rect(px + 27, r.y + 213, 66, 4, i ? 0x006D72 : 0x80DCCF);
        fb.Rect(px + 27, r.y + 224, 85, 3, i ? 0xBBC9D0 : 0x516877);
        if (lightTheme == (i == 1))
            paint.Outline(px - 2, r.y + 186, 200, 74, c.accent);
        paint.Text(px, r.y + 266, Label(i ? "Light" : "Dark"), c.text);
    }
    paint.Text(x, r.y + 284, Label("Wallpaper"), c.muted);
    const char *scenes[] = {"Mountains", "Ocean", "Sunset"};
    for (unsigned i = 0; i < 3; ++i)
        Button(x + 136*i, r.y + 308, 130, Label(scenes[i]), desk.saved.wallpaper == i);
    const char *status = liveSession ? "Live settings stay in RAM until reboot" :
        preferencesPersisted
            ? (settingsConfirmed ? "Settings saved" : "Settings loaded")
            : (preferences && preferences->Writable() ? "Using default settings"
                                                      : "Changes apply to this session only");
    paint.Text(x, r.y + r.h - 30, Label(status), c.muted);
}
void ModernDesktop::DrawGame(const ModernRect &r) {
    Theme c = Colors();
    paint.Text(r.x + 24, r.y + 54, Label("Arrows / A D move    R restart    Esc close"), c.muted);
    Button(r.x + r.w - 114, r.y + 48, 90, Label("Restart"));
    int32_t scale = (r.w - 48) / 272, sy = (r.h - 124) / 128;
    if (sy < scale)
        scale = sy;
    if (scale < 1)
        scale = 1;
    if (scale > 4)
        scale = 4;
    int32_t gx = r.x + (r.w - 272 * scale) / 2, gy = r.y + 89 + (r.h - 124 - 128 * scale) / 2;
    paint.Outline(gx - 2, gy - 2, 272 * scale + 4, 128 * scale + 4, c.line);
    for (int32_t y = 0; y < 128; ++y) {
        for (int32_t x = 0; x < 272;) {
            uint8_t color = game[y * 272 + x];
            int32_t end = x + 1;
            while (end < 272 && game[y * 272 + end] == color)
                ++end;
            fb.Rect(gx + x * scale, gy + y * scale, (end - x) * scale, scale,
                    gamePalette[color & 15]);
            x = end;
        }
    }
    paint.Text(r.x + 24, r.y + r.h - 27,
               Label("External bytecode app  /  scaled framebuffer  /  one VM host"), c.muted);
    if (!vm.Running()) {
        paint.Rounded(gx + 14, gy + 24, 272 * scale - 28, 90, 8, c.panel);
        paint.Text(gx + 30, gy + 38, Label("Application stopped"), 0xECA0A0);
        paint.Text(gx + 30, gy + 62, Label(vm.Fault()), c.text);
        paint.Text(gx + 30, gy + 88, Label("Press R to restart or Esc to close"), c.muted);
    }
}
void ModernDesktop::DrawNativeImage(const ModernRect &r) {
    if (!image.generation || !image.width || image.width > 32 ||
        !image.height || image.height > 32)
        return;
    Theme c = Colors();
    paint.Text(r.x + 24, r.y + 54, Label("Image from native application"), c.muted);
    const int32_t availableWidth = r.w - 48, availableHeight = r.h - 124;
    int32_t scale = availableWidth / (int32_t)image.width;
    const int32_t verticalScale = availableHeight / (int32_t)image.height;
    if (verticalScale < scale)
        scale = verticalScale;
    if (scale > 6)
        scale = 6;
    if (scale <= 0)
        return;
    const int32_t width = image.width * scale, height = image.height * scale;
    imageX = r.x + (r.w - width) / 2;
    imageY = r.y + 82 + (availableHeight - height) / 2;
    imageScale = scale;
    paint.Outline(imageX - 2, imageY - 2, width + 4, height + 4, c.line);
    // Source-space checker tiles expose alpha. Source RGB is premultiplied8;
    // Framebuffer::Blend uses alpha4, so retain all eight alpha bits here.
    for (uint32_t y = 0; y < image.height; ++y)
        for (uint32_t x = 0; x < image.width; ++x) {
            const uint32_t background = ((x / 4 + y / 4) & 1) ? 0xA7B5C2 : 0xDDE5EC;
            const uint8_t *pixel = image.rgba + (y * image.width + x) * 4;
            const uint32_t inverseAlpha = 255 - pixel[3];
            uint32_t color = 0;
            for (uint32_t channel = 0; channel < 3; ++channel) {
                const uint32_t shift = 16 - channel * 8;
                const uint32_t result = pixel[channel] +
                    (((background >> shift) & 255) * inverseAlpha + 127) / 255;
                color |= result << shift;
            }
            fb.Rect(imageX + x * scale, imageY + y * scale, scale, scale, color);
        }
    paint.Text(r.x + 24, r.y + r.h - 27, Label("5 reopens this image / Esc closes"), c.muted);
}
// One client-content rectangle rule shared by drawing and input inversion, so the
// two cannot drift. Dimensions come from the CREATE size in the view, not from
// whether a frame was published.
ModernRect ModernDesktop::NativeContentRect(const ModernRect &r,
                                            const NativeWindowView &view) const {
    ModernRect out = {0, 0, 0, 0};
    if (!view.width || !view.height) return out;
    if (view.large) {
        const int32_t availableWidth = r.w - 16, availableHeight = r.h - 56;
        if (availableWidth <= 0 || availableHeight <= 0) return out;
        int32_t width = view.width, height = view.height;
        if (browserEnabled && availableWidth > width && availableHeight > height) {
            height = height * availableWidth / width;
            width = availableWidth;
        }
        if (width > availableWidth) {
            height = height * availableWidth / width;
            width = availableWidth;
        }
        if (height > availableHeight) {
            width = width * availableHeight / height;
            height = availableHeight;
        }
        out.x = r.x + (r.w - width) / 2;
        out.y = r.y + 44 + (availableHeight - height) / 2;
        out.w = width;
        out.h = height;
        return out;
    }
    const int32_t availableWidth = r.w - 48, availableHeight = r.h - 124;
    int32_t scale = availableWidth / (int32_t)view.width;
    const int32_t verticalScale = availableHeight / (int32_t)view.height;
    if (verticalScale < scale) scale = verticalScale;
    if (scale > 6) scale = 6;
    if (scale <= 0) return out;
    const int32_t width = (int32_t)view.width * scale, height = (int32_t)view.height * scale;
    out.x = r.x + (r.w - width) / 2;
    out.y = r.y + 82 + (availableHeight - height) / 2;
    out.w = width;
    out.h = height;
    return out;
}
void ModernDesktop::DrawNativeSlot(const ModernRect &r, uint32_t slot) {
    if (slot >= ModernNativeCount) return;
    const NativeWindowView &view = windowViews[slot];
    if (!view.handle || view.lifecycle == NativeWindowDead) return;
    // A cached view is not proof the object is still alive: ask the provider.
    if (windowProvider && !windowProvider->ContainsWindow(view.handle)) return;
    Theme c = Colors();
    if (!view.large)
        paint.Text(r.x + 24, r.y + 54, Label("Native application window"), c.muted);
    const ModernRect content = NativeContentRect(r, view);
    if (!content.w || !content.h) {
        paint.Text(r.x + 24, r.y + 82, Label("Window too small to present"), c.muted);
        return;
    }
    paint.Outline(content.x - 2, content.y - 2, content.w + 4, content.h + 4, c.line);
    const NativeImageSnapshot &frame = windowFrames[slot];
    // An unpublished window keeps its rectangle but paints no pixels.
    const bool cached = view.large
        ? largeWindowFrame && largeWindowHandle == view.handle &&
          largeWindowGeneration == view.frameGeneration
        : frame.width && frame.height;
    if (!view.frameGeneration || !cached) {
        fb.Rect(content.x, content.y, content.w, content.h, c.panel);
        paint.Text(content.x + 12, content.y + 12, Label("Waiting for the first frame"), c.muted);
        return;
    }
    if (view.large) {
        fb.BlitRgba(content.x, content.y, content.w, content.h,
                    largeWindowFrame, view.width, view.height);
        return;
    }
    const int32_t scale = content.w / (int32_t)view.width;
    for (uint32_t y = 0; y < view.height; ++y)
        for (uint32_t x = 0; x < view.width; ++x) {
            const uint32_t background = ((x / 4 + y / 4) & 1) ? 0xA7B5C2 : 0xDDE5EC;
            const uint8_t *pixel = frame.rgba + (y * view.width + x) * 4;
            const uint32_t inverseAlpha = 255 - pixel[3];
            uint32_t color = 0;
            for (uint32_t channel = 0; channel < 3; ++channel) {
                const uint32_t shift = 16 - channel * 8;
                const uint32_t result = pixel[channel] +
                    (((background >> shift) & 255) * inverseAlpha + 127) / 255;
                color |= result << shift;
            }
            fb.Rect(content.x + x * scale, content.y + y * scale, scale, scale, color);
        }
    paint.Text(r.x + 24, r.y + r.h - 27, Label("Esc closes this window"), c.muted);
}
void ModernDesktop::DrawShell(const ModernRect &r) {
    const Theme c = Colors();
    const int32_t left = r.x + 13;
    const int32_t top = r.y + 50;
    const uint32_t skip = commandShell.Line(0)[0] ? 0 : 1;
    uint32_t lines = commandShell.LineCount() - skip;
    const uint32_t capacity = (r.h - 86) / 19;
    if (lines > capacity) lines = capacity;
    for (uint32_t row = 0; row < lines; ++row)
        paint.Text(left, top + row * 19, commandShell.Line(skip + lines - row - 1), c.text);
    const int32_t promptY = top + lines * 19 + 6;
    fb.Rect(left, promptY - 6, r.w - 26, 1, c.line);
    paint.Text(left, promptY, ">", c.accent);
    const char* input = commandShell.Input();
    char prefix[CommandShell::InputBytes];
    const uint32_t cursor = commandShell.Cursor();
    for (uint32_t i = 0; i < cursor; ++i) prefix[i] = input[i];
    prefix[cursor] = 0;
    uint32_t first = 0;
    while (first < cursor && paint.TextWidth(prefix + first) > r.w - 64) ++first;
    paint.Text(left + 20, promptY, input + first, c.text);
    fb.Rect(left + 20 + paint.TextWidth(prefix + first), promptY, 1, 17, c.accent);
}

void ModernDesktop::DrawLauncher() {
    Theme c = Colors();
    int32_t x = wm.DockItem(-1).x - 6, y = fb.Height() - ModernWindowManager::Bottom - 368;
    paint.Rounded(x + 3, y + 5, 330, 354, 12, lightTheme ? 0x557A91 : 0x08121B);
    paint.Rounded(x, y, 330, 354, 12, c.panel);
    paint.Rounded(x + 12, y + 13, 306, 37, 10, c.raised);
    char entry[192], beforeCursor[192];
    for (uint32_t i = 0; i < queryCursor; ++i)
        entry[i] = query[i];
    entry[queryCursor] = 0;
    if (composer.Active())
        gtos::i18n::Append(entry, sizeof(entry), composer.Preedit());
    uint32_t caretBytes = gtos::i18n::ByteLength(entry, sizeof(entry));
    gtos::i18n::Append(entry, sizeof(entry), query + queryCursor);
    uint32_t firstText = 0;
    for (;;) {
        uint32_t n = 0;
        for (uint32_t i = firstText; i < caretBytes; ++i)
            beforeCursor[n++] = entry[i];
        beforeCursor[n] = 0;
        if (paint.TextWidth(beforeCursor) <= 224 || firstText >= caretBytes)
            break;
        firstText += gtos::i18n::Decode(entry + firstText, caretBytes - firstText).bytes;
    }
    fb.SetClip(x + 22, y + 18, 238, 27);
    paint.Text(x + 24, y + 23, entry[0] ? entry + firstText : Label("Type to find an app..."),
               entry[0] ? c.text : c.muted);
    fb.Rect(x + 24 + paint.TextWidth(beforeCursor), y + 21, 1, 20, c.accent);
    fb.ResetClip();
    paint.Rounded(x + 268, y + 18, 42, 27, 4, c.panel);
    paint.Text(x + 275, y + 23, pinyinInput ? Label("Pinyin") : "EN",
               pinyinInput ? c.accent : c.muted);
    uint8_t items[LauncherCapacity];
    uint32_t count = LauncherItems(items);
    int32_t first = launcherSelected >= 6 ? launcherSelected - 5 : 0;
    if (!count)
        paint.Text(x + 24, y + 84, Label("No matching applications"), c.muted);
    for (uint32_t row = 0; row < 6; ++row) {
        uint32_t index = first + row;
        if (index >= count)
            break;
        uint8_t item = items[index];
        int32_t ry = y + 62 + row * 42;
        bool active = index == (uint32_t)launcherSelected;
        if (active || ModernRect{x + 10, ry, 310, 38}.Contains(mouseX, mouseY))
            paint.Rounded(x + 10, ry, 310, 38, 9, c.raised);
        if (active)
            paint.Rounded(x + 10, ry + 9, 3, 20, 1, c.accent);
        int32_t kind = item == LauncherShell ? (int32_t)ModernTerminal :
            item >= LauncherTool ? (item == LauncherTool ? 24 : ModernFiles + item - LauncherTool - 1)
                                 : (item < 4 ? item : 4);
        paint.Rounded(x + 20, ry + 6, 26, 26, 7, IconColor(kind));
        paint.Icon(x + 24, ry + 10, kind, 0xFFFFFF);
        const char *title = item < 4 ? Label(titles[item]) :
                            item == LauncherShell ? titles[ModernTerminal] :
                            item >= LauncherTool ? ToolName(item - LauncherTool) : AppTitle(store->Get(item - 4));
        fb.SetClip(x + 57, ry + 4, 251, 31);
        paint.Text(x + 57, ry + 9, title, c.text);
        fb.ResetClip();
    }
    fb.Rect(x + 14, y + 322, 302, 1, c.line);
    paint.Text(x + 20, y + 330, Label(locale == gtos::i18n::SimplifiedChinese
                                         ? "` Switch input mode"
                                         : "Up / Down to choose    Enter to open"), c.muted);
}
void ModernDesktop::DrawComposition() {
    Theme c = Colors();
    ModernRect r = CandidatePanel();
    paint.Rounded(r.x + 4, r.y + 6, r.w, r.h, 8, 0x08131A);
    paint.Rounded(r.x, r.y, r.w, r.h, 8, c.panel);
    fb.SetClip(r.x + 12, r.y + 8, r.w - 196, 25);
    paint.Text(r.x + 14, r.y + 10, composer.Preedit(), c.accent);
    fb.SetClip(r.x + r.w - 174, r.y + 8, 162, 25);
    paint.Text(r.x + r.w - 160, r.y + 10, Label("Pinyin candidates"), c.muted);
    fb.ResetClip();
    uint32_t count = composer.CandidateCount();
    if (!count)
        paint.Text(r.x + 14, r.y + 44, Label("No matching candidate"), c.muted);
    for (uint32_t i = 0; i < count; ++i) {
        ModernRect b = CandidateBox(i);
        paint.Rounded(b.x, b.y, b.w, b.h, 4, c.raised);
        paint.Number(b.x + 5, b.y + 3, i + 1, c.accent);
        fb.SetClip(b.x + 23, b.y + 1, b.w - 27, b.h - 2);
        paint.Text(b.x + 23, b.y + 3, composer.Candidate(i), c.text);
        fb.ResetClip();
    }
    fb.SetClip(r.x + 12, r.y + 115, r.w - 24, 20);
    paint.Text(r.x + 14, r.y + 116, Label("Space / 1-9 select; Enter commits / opens; Esc cancels"),
               c.muted);
    fb.ResetClip();
}
void ModernDesktop::DrawModal() {
    Theme c = Colors();
    int32_t x = ((int32_t)fb.Width() - 430) / 2, y = ((int32_t)fb.Height() - 190) / 2;
    paint.Rounded(x + 5, y + 7, 430, 190, 9, 0x080F15);
    paint.Rounded(x, y, 430, 190, 9, c.panel);
    paint.Text(x + 24, y + 23, Label("Remove this application?"), c.text);
    const gtos::storage::AppInfo *a = store ? store->Get(selected) : 0;
    paint.Text(x + 24, y + 58, AppTitle(a), c.accent);
    paint.Text(x + 24, y + 84,
               Label(liveSession ? "This removes the package from live RAM for this session."
                                 : "This removes the installed package from your app disk."),
               c.muted);
    Button(x + 150, y + 132, 114, Label("Cancel / Esc"));
    Button(x + 278, y + 132, 126, Label("Remove / Enter"), false, true);
}
