#include <gui/modern_desktop.h>
using namespace gtos::gui;
using namespace gtos::i18n;
extern void printf(char *);

namespace {
char *Decimal(char *out, uint32_t value) {
    if (value >= 10) out = Decimal(out, value / 10);
    *out++ = '0' + value % 10;
    *out = 0;
    return out;
}
}

void Workspace::Fetch(uint32_t id, uint32_t offset, uint32_t tick) {
    if (!host || waiting) return;
    char *p = request;
    *p++ = 'G';
    *p++ = '1';
    *p++ = ' ';
    p = Decimal(p, ++serial);
    *p++ = ' ';
    p = Decimal(p, id);
    *p++ = ' ';
    p = Decimal(p, offset);
    *p++ = '\n';
    *p = 0;
    received = sent = 0;
    pendingSince = tick;
    requested = id;
    requestedPage = offset;
    waiting = true;
    failed = false;
    reading = false;
}

bool Workspace::Receive(uint8_t byte) {
    if (!waiting) return false;
    // Skip stale input until the reply prefix. Every request has a fresh serial.
    if (received < 4 && byte != "GFS1"[received]) {
        received = byte == 'G' ? 1 : 0;
        packet[0] = 'G';
        return false;
    }
    packet[received++] = byte;
    if (received < sizeof(Header)) return false;
    Header reply;
    auto *p = reinterpret_cast<uint8_t *>(&reply);
    for (unsigned i = 0; i < sizeof(reply); ++i) p[i] = packet[i];
    if (reply.serial != serial || reply.length > Capacity) {
        received = 0;
        return false;
    }
    if (received != sizeof(reply) + reply.length) return false;
    waiting = false;
    failed = true;
    const uint8_t *payload = packet + sizeof(reply);
    if (reply.type == 1 && reply.length % sizeof(Entry) == 0 &&
        reply.length <= sizeof(rows)) {
        unsigned n = reply.length / sizeof(Entry);
        for (unsigned i = 0; i < n; ++i) {
            const char *name = (const char *)payload + i * sizeof(Entry) + 12;
            if (!name[0] || !Validate(name, sizeof(rows[i].name))) return true;
        }
        auto *dst = reinterpret_cast<uint8_t *>(rows);
        for (unsigned i = 0; i < reply.length; ++i) dst[i] = payload[i];
        if (directory != requested) {
            if (requested == parent) folder[0] = 0;
            else Copy(folder, sizeof(folder), directoryName);
        }
        directory = requested;
        selected = 0;
        page = requestedPage;
        parent = reply.parent;
        more = reply.more;
        count = n;
        online = true;
        failed = false;
        printf((char *)(directory ? "UI HOST DIRECTORY\n" : "UI HOST VOLUMES\n"));
    } else if (reply.type == 2 && reply.length < Capacity) {
        for (unsigned i = 0; i < reply.length; ++i) preview[i] = (char)payload[i];
        preview[reply.length] = 0;
        if (!Validate(preview, reply.length + 1)) return true;
        failed = false;
        reading = true;
        previewOffset = 0;
        printf((char *)"UI HOST PREVIEW\n");
    }
    return true;
}

void Workspace::Calculate(char key) {
    if (key == 'c' || key == 'C' || mathError) {
        operation = 0;
        operand = number = 0;
        replace = true;
        mathError = false;
    }
    if (key >= '0' && key <= '9') {
        if (replace) number = 0;
        replace = false;
        if (number > 99999999) mathError = true;
        else number = number * 10 + key - '0';
        return;
    }
    if (key == '\b') {
        number /= 10;
        return;
    }
    if (key == '\n') key = '=';
    if (key != '+' && key != '-' && key != '*' && key != '/' && key != '=') return;
    if (operation && !replace) {
        int64_t value = operand;
        if (operation == '+') value += number;
        if (operation == '-') value -= number;
        if (operation == '*') value *= number;
        if (operation == '/') {
            if (!number) mathError = true;
            else value = operand / number;
        }
        if (value > 999999999 || value < -999999999) mathError = true;
        if (mathError) return;
        number = (int32_t)value;
    }
    operand = number;
    operation = key == '=' ? 0 : key;
    replace = true;
}

const char *ModernDesktop::ToolName(uint32_t tool) const {
    static const char *names[] = {"Chromium", "Files", "Notes", "Calculator"};
    return Label(names[tool]);
}

void ModernDesktop::NewDocument(const char *initial) {
    for (unsigned i = 0; i < Workspace::Documents; ++i) {
        auto &doc = desk.saved.docs[i];
        if (doc.name[0]) continue;
        // Names can be changed in Notes, so a reused slot may need a new suffix.
        for (unsigned n = 1; ; ++n) {
            Copy(doc.name, sizeof(doc.name), "Note-");
            Copy(Decimal(doc.name + 5, n), sizeof(doc.name) - 16, ".txt");
            bool taken = false;
            for (const auto &other : desk.saved.docs)
                if (&other != &doc && ByteLength(other.name) == ByteLength(doc.name) &&
                    ContainsAsciiFold(other.name, doc.name)) taken = true;
            if (!taken) break;
        }
        Copy(doc.text, sizeof(doc.text), initial);
        desk.active = i;
        desk.Changed(state.ticks);
        desk.full = false;
        ActivateTool(Workspace::Notes);
        printf((char *)"UI NEW DOCUMENT\n");
        return;
    }
    desk.full = true;
    desk.local = true;
    Open(ModernFiles);
}

void ModernDesktop::ActivateTool(uint32_t tool) {
    if (!tool) {
        LaunchBrowser();
        return;
    }
    if (tool == Workspace::Files) {
        desk.erase = false;
        if (!desk.host) desk.local = true;
        else if (!desk.online) desk.Fetch(0, 0, state.ticks);
        printf((char *)"UI FILE MANAGER\n");
    }
    if (tool == Workspace::Notes) {
        auto &doc = desk.saved.docs[desk.active];
        if (!doc.name[0]) {
            NewDocument();
            return;
        }
        desk.cursor = ByteLength(doc.text);
        desk.rename = false;
        desk.erase = false;
    }
    Open((ModernWindowKind)(ModernFiles + tool - 1));
}

void ModernDesktop::DocumentKey(uint8_t key, uint8_t modifiers) {
    auto &doc = desk.saved.docs[desk.active];
    if (key == 27) {
        if (composer.Active()) CancelComposition();
        else if (desk.rename || desk.erase) desk.rename = desk.erase = false;
        else Close(ModernNotes);
        return;
    }
    if (desk.erase) {
        if (key == '\n') {
            doc.name[0] = doc.text[0] = 0;
            desk.Changed(state.ticks);
            desk.full = desk.erase = false;
            desk.local = true;
            Close(ModernNotes);
            ActivateTool(Workspace::Files);
        }
        return;
    }
    if (modifiers & gtos::drivers::KeyControl) {
        if (key == 'n') NewDocument();
        if (key == 's') desk.changedAt = state.ticks - 100;
        return;
    }
    if (key == 96) {
        desk.composing = !desk.composing;
        CancelComposition();
        return;
    }
    char input[PinyinComposer::CommitCapacity] = {};
    if (desk.composing) {
        auto result = composer.Feed(key, input, sizeof(input));
        if (result == PinyinComposer::Committed) key = 0;
        else if (result != PinyinComposer::PassedThrough) return;
    }
    if (desk.rename && key == '\n') {
        if (!desk.draft[0]) return;
        for (const auto &other : desk.saved.docs)
            if (&other != &doc && ByteLength(other.name) == ByteLength(desk.draft) &&
                ContainsAsciiFold(other.name, desk.draft)) return;
        Copy(doc.name, sizeof(doc.name), desk.draft);
        desk.rename = false;
        desk.Changed(state.ticks);
        return;
    }
    if ((key >= 32 && key < 127) || key == '\n') input[0] = key;
    if (desk.rename) {
        if (key == '\b') Backspace(desk.draft, sizeof(desk.draft));
        else if (key != '/' && key != '\\' && key != ':') Append(desk.draft, sizeof(desk.draft), input);
        return;
    }
    unsigned length = ByteLength(doc.text);
    unsigned &at = desk.cursor;
    if (key == 0x81 || key == '\b') {
        if (!at) return;
        unsigned end = at--;
        while (at && (doc.text[at] & 0xc0) == 0x80) --at;
        if (key != '\b') return;
        for (unsigned j = end; j <= length; ++j) doc.text[at + j - end] = doc.text[j];
    } else if (key == 0x82) {
        if (at < length) at += Decode(doc.text + at, length - at).bytes;
        return;
    } else if (key == gtos::drivers::KeyHome || key == gtos::drivers::KeyEnd) {
        at = key == gtos::drivers::KeyHome ? 0 : length;
        return;
    } else {
        unsigned n = ByteLength(input);
        if (!n || n + length >= sizeof(doc.text)) return;
        for (int j = (int)length; j >= (int)at; --j) doc.text[j + n] = doc.text[j];
        for (unsigned j = 0; j < n; ++j) doc.text[at++] = input[j];
    }
    desk.Changed(state.ticks);
}

void ModernDesktop::WorkspaceClick(ModernWindowKind kind, int x, int y) {
    const auto &r = wm.Window(kind).bounds;
    if (kind == ModernCalculator) {
        int w = (r.w - 36) / 4, h = (r.h - 152) / 4;
        if (x >= 18 && x < 18 + 4*w && y >= 126 && y < 126 + 4*h)
            desk.Calculate("789/456*123-0=+C"[(y-126)/h * 4 + (x-18)/w]);
        return;
    }
    if (kind == ModernNotes) {
        if (y < 48 || y >= 82) return;
        CancelComposition();
        if (desk.erase || desk.rename) {
            if (x > 210) return;
            DocumentKey(x < 120 ? '\n' : 27, 0);
        } else if (x < 104) NewDocument();
        else if (x < 212) {
            desk.rename = true;
            Copy(desk.draft, sizeof(desk.draft), desk.saved.docs[desk.active].name);
        } else if (x < 306) desk.erase = true;
        else if (x >= r.w - 94) DocumentKey(96, 0);
        return;
    }
    if (x < 140) {
        if (y >= 52 && y < 86) NewDocument();
        else if (y >= 104 && y < 138) desk.local = true;
        else if (y >= 144 && y < 178 && !desk.waiting) {
            desk.local = false;
            desk.Fetch(0, 0, state.ticks);
        }
        return;
    }
    if (desk.local) {
        unsigned rows = (r.h - 124) / 29;
        if (y < 90 || y >= 90 + (int)rows * 29) return;
        unsigned i = (y - 90) / 29 + (x >= 150 + (r.w - 168) / 2 ? rows : 0);
        if (i < Workspace::Documents && desk.saved.docs[i].name[0]) {
            desk.active = i;
            ActivateTool(Workspace::Notes);
        }
        return;
    }
    if (desk.waiting || !desk.host) return;
    if (y >= 52 && y < 86) {
        if (x < 238) {
            if (desk.reading) desk.reading = false;
            else desk.Fetch(desk.parent, 0, state.ticks);
        } else if (desk.reading) {
            if (x >= r.w - 140) NewDocument(desk.preview);
        }
        else if (x >= r.w - 62 && desk.more)
            desk.Fetch(desk.directory, desk.page + Workspace::PageSize, state.ticks);
        else if (x >= r.w - 124 && x < r.w - 62 && desk.page)
            desk.Fetch(desk.directory, desk.page - Workspace::PageSize, state.ticks);
    } else if (!desk.reading && y >= 98 && (unsigned)(y-98)/32 < desk.count) {
        desk.selected = (y-98)/32;
        auto &entry = desk.rows[desk.selected];
        Copy(desk.directoryName, sizeof(desk.directoryName), entry.name);
        desk.Fetch(entry.id, 0, state.ticks);
    }
}

void ModernDesktop::DrawShortcut(uint32_t i, int x, int y) {
    const uint32_t colors[] = {0x2876E0, 0xBF7610, 0x18877D, 0x7954C0};
    bool doc = i >= Workspace::Tools;
    int kind = doc ? ModernNotes : i ? ModernFiles + (int)i - 1 : 24;
    const char *title = doc ? desk.saved.docs[i - Workspace::Tools].name : ToolName(i);
    if (ModernRect{x,y,92,78}.Contains(mouseX,mouseY))
        paint.Rounded(x,y,92,78,10,0x3A557A);
    paint.Rounded(x+22,y+3,48,48,12,doc ? 0x446185 : colors[i]);
    paint.Icon(x+28,y+9,kind,0xFFFFFF,2);
    fb.SetClip(x, y+53, 92, 24);
    int left = paint.TextWidth(title);
    left = x + (left < 92 ? (92-left)/2 : 1);
    paint.Text(left+1,y+56,title,0x101F34);
    paint.Text(left,y+55,title,0xFFFFFF);
    fb.ResetClip();
}

void ModernDesktop::DrawWorkspace() {
    for (int i = browserEnabled ? 0 : 1; i < Workspace::Tools + Workspace::Documents; ++i) {
        if (i >= Workspace::Tools && !desk.saved.docs[i - Workspace::Tools].name[0]) continue;
        auto p = desk.saved.icons[i];
        DrawShortcut(i, p.x, p.y);
    }
    if (browserFailed || (browserBusy && !largeWindowHandle)) {
        paint.Rounded(fb.Width()/2 - 140, 42, 280, 34, 10, Colors().panel);
        paint.Text(fb.Width()/2 - 118, 50, Label(browserFailed ? "Browser unavailable" :
                                                 "Starting Chromium..."), Colors().text);
    }
}

void ModernDesktop::DrawDocument(const char *text, int x, int y, int w, int h, bool edit) {
    unsigned length = ByteLength(text);
    // First measure wrapping, then show the rows around the insertion point.
    int first = 0;
    for (int pass = 0; pass < 2; ++pass) {
        int line = 0, dx = 0;
        for (unsigned at = 0; at <= length;) {
            auto cp = Decode(text + at, length - at);
            char glyph[5] = {};
            for (unsigned j = 0; j < cp.bytes; ++j) glyph[j] = text[at+j];
            int width = paint.TextWidth(glyph);
            if (dx + width > w) {
                dx = 0;
                ++line;
            }
            if (edit && at == desk.cursor) {
                if (!pass) first = line + 1 > h/22 ? line + 1 - h/22 : 0;
                else fb.Rect(x + dx, y + (line-first)*22, 2, 19, Colors().accent);
            }
            if (!cp.bytes) break;
            if (cp.codepoint == '\n') {
                dx = 0;
                ++line;
            } else {
                if (pass && line >= first && line - first < h/22)
                    paint.Text(x + dx, y + (line-first)*22, glyph, Colors().text);
                dx += width;
            }
            at += cp.bytes;
        }
    }
}

void ModernDesktop::DrawWorkspaceApp(ModernWindowKind kind, const ModernRect &r) {
    auto c = Colors();
    int x = r.x, y = r.y, w = r.w, h = r.h;
    if (kind == ModernCalculator) {
        paint.Rounded(x+18,y+52,w-36,62,10,c.raised);
        if (desk.mathError) paint.Text(x+36,y+74,Label("Invalid input"),0xEA816F);
        else {
            if (desk.number < 0) fb.Rect(x+24,y+82,10,2,c.text);
            paint.Number(x+36,y+65,desk.number < 0 ? -desk.number : desk.number,c.text,2);
            char op[] = {desk.operation,0};
            paint.Text(x+w-54,y+70,op,c.accent);
        }
        int dx = (w-36)/4, dy = (h-152)/4;
        for (int i = 0; i < 16; ++i) {
            int px = x+18+i%4*dx, py = y+126+i/4*dy;
            char key[] = {"789/456*123-0=+C"[i],0};
            bool eq = key[0] == '=';
            bool hover = ModernRect{px,py,dx-4,dy-4}.Contains(mouseX,mouseY);
            paint.Rounded(px,py,dx-4,dy-4,8,eq ? c.accent : hover ? c.line : c.raised);
            paint.Text(px+(dx-14)/2,py+(dy-22)/2,key,eq ? c.accentText :
                key[0] < '0' || key[0] > '9' ? c.accent : c.text);
        }
        paint.Text(x+20,y+h-24,Label("Integer mode"),c.muted);
        return;
    }
    const char *status = desk.saveError ? "Save failed" : !desk.stored ? "Session only" :
                         desk.dirty ? "Saving..." : "Saved";
    if (kind == ModernNotes) {
        auto &doc = desk.saved.docs[desk.active];
        if (desk.erase || desk.rename) {
            Button(x+14,y+48,102,Label(desk.erase ? "Delete" : "Save"),true,desk.erase);
            Button(x+122,y+48,88,Label("Cancel / Esc"));
            paint.Text(x+224,y+56,desk.erase ? Label("Delete this file?") : desk.draft,c.text);
        } else {
            Button(x+14,y+48,86,Label("New file"));
            Button(x+106,y+48,102,Label("Rename"));
            Button(x+214,y+48,88,Label("Delete"));
            Button(x+w-90,y+48,74,desk.composing ? Label("Pinyin") : "EN");
        }
        paint.Text(x+24,y+96,doc.name,c.accent);
        fb.Rect(x+22,y+122,w-44,1,c.line);
        DrawDocument(doc.text,x+26,y+137,w-52,h-186,!desk.erase && !desk.rename);
        paint.Text(x+24,y+h-34,Label(status),desk.saveError ? 0xEA816F : c.muted);
        paint.Number(x+w-164,y+h-34,ByteLength(doc.text),c.text);
        paint.Text(x+w-110,y+h-34,"/ 2047 B",c.muted);
        return;
    }
    fb.Rect(x+134,y+40,1,h-42,c.line);
    Button(x+12,y+52,110,Label("New file"),true);
    Button(x+12,y+104,110,Label("Desktop"),desk.local);
    Button(x+12,y+144,110,Label("This PC"),!desk.local);
    paint.Text(x+16,y+192,Label("Read only"),c.muted);
    paint.Text(x+16,y+h-38,Label(status),c.muted);
    if (desk.local) {
        paint.Text(x+158,y+60,Label(desk.full ? "Storage full" : "Desktop files"),c.accent);
        int rows = (h-124)/29, dx = (w-168)/2;
        for (int i = 0; i < Workspace::Documents; ++i) {
            auto &doc = desk.saved.docs[i];
            if (!doc.name[0]) continue;
            int px = x+150+(i/rows)*dx, py = y+90+(i%rows)*29;
            fb.SetClip(px,py,dx-4,28);
            if (ModernRect{px,py,dx-4,28}.Contains(mouseX,mouseY))
                paint.Rounded(px,py,dx-4,28,6,c.raised);
            paint.Icon(px+6,py+5,ModernNotes,c.accent);
            paint.Text(px+34,py+5,doc.name,c.text);
        }
        return;
    }
    Button(x+146,y+52,86,Label("Parent folder"));
    if (desk.reading) Button(x+w-138,y+52,120,Label("Copy text"));
    else {
        if (desk.page) Button(x+w-124,y+52,54,"<");
        if (desk.more) Button(x+w-62,y+52,48,">");
    }
    fb.SetClip(x+245,y+52,w-386,36);
    paint.Text(x+245,y+60,desk.reading ? desk.directoryName : !desk.directory ? Label("Volumes") :
               desk.folder[0] ? desk.folder : Label("Files"),c.text);
    fb.SetClip(x+142,y+92,w-148,h-100);
    if (desk.waiting || desk.failed || !desk.host) {
        paint.Text(x+158,y+118,Label(desk.waiting ? "Reading..." : "Unavailable"),c.muted);
        return;
    }
    if (desk.reading) {
        DrawDocument(desk.preview + desk.previewOffset, x+156,y+102,w-182,h-158,false);
        paint.Text(x+156,y+h-38,Label("Read only preview"),c.muted);
        return;
    }
    if (!desk.count) paint.Text(x+158,y+118,Label("Empty folder"),c.muted);
    for (unsigned i = 0; i < desk.count; ++i) {
        const auto &entry = desk.rows[i];
        int py = y+98+32*i;
        if (i == desk.selected || ModernRect{x+150,py,w-170,31}.Contains(mouseX,mouseY))
            paint.Rounded(x+150,py,w-170,31,6,c.raised);
        paint.Icon(x+160,py+6,entry.directory ? ModernFiles : ModernNotes,
                   entry.directory ? 0xDE9B47 : c.accent);
        fb.SetClip(x+190,py,w-350,32);
        paint.Text(x+190,py+6,entry.name,c.text);
        fb.SetClip(x+142,y+92,w-148,h-100);
        if (!desk.directory || !entry.directory) {
            paint.Number(x+w-148,py+6,entry.kb,c.muted);
            paint.Text(x+w-64,py+6,desk.directory ? "KiB" : "GiB",c.muted);
        } else paint.Text(x+w-50,py+6,">",c.muted);
    }
    paint.Text(x+158,y+h-38,Label("Read only"),c.muted);
}
