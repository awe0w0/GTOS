#ifndef GTOS_GUI_WORKSPACE_H
#define GTOS_GUI_WORKSPACE_H
#include <gui/modern_geometry.h>
#include <i18n/utf8.h>

namespace gtos {
namespace gui {
// The desktop owns its documents. Host entries are read-only, session-scoped
// handles and never become paths supplied to the guest's filesystem.
struct Workspace {
    enum { Documents = 12, Tools = 4, Browser = 0, Files, Notes, Calculator,
           PageSize = 7, Capacity = 2048 };
    struct Document {
        char name[48], text[Capacity];
    };
    struct Position {
        int32_t x, y;
    };
    struct Saved {
        uint32_t version, wallpaper;
        Position icons[Tools + Documents];
        Document docs[Documents];
    } saved;
    struct Entry {
        uint32_t id, kb, directory;
        char name[100];
    };
    struct Header {
        uint32_t magic, serial, parent, more, type, length;
    };
    static_assert(sizeof(Entry) == 112 && sizeof(Header) == 24, "COM2 desktop file protocol");
    Entry rows[PageSize];
    uint8_t packet[sizeof(Header) + Capacity];
    char request[48] = {}, directoryName[100] = {}, preview[Capacity];
    uint32_t received = 0, sent = 0, serial = 0, pendingSince = 0, directory = 0, parent = 0,
             selected = 0, page = 0, count = 0, requested = 0, requestedPage = 0, active = 0, cursor = 0;
    bool host = false, waiting = false, more = false, failed = false, reading = false;
    bool local = false, online = false, dirty = false, stored = false, saveError = false;
    bool rename = false, erase = false, composing = false, menu = false, full = false;
    char draft[48] = {}, folder[100] = {};
    unsigned previewOffset = 0;
    int32_t moving = -1, menuX = 0, menuY = 0, startX = 0, startY = 0;
    int32_t number = 0, operand = 0;
    char operation = 0;
    bool replace = true, mathError = false;
    uint32_t changedAt = 0;

    void Changed(uint32_t tick) {
        dirty = true;
        saveError = false;
        changedAt = tick;
    }
    bool Valid() const {
        if (saved.version != 1 || saved.wallpaper > 2) return false;
        for (const auto &doc : saved.docs)
            if (!i18n::Validate(doc.name, sizeof(doc.name)) ||
                !i18n::Validate(doc.text, sizeof(doc.text))) return false;
        for (const auto &icon : saved.icons)
            if (icon.x < 0 || icon.x > 8192 || icon.y < 0 || icon.y > 8192) return false;
        return true;
    }
    void Reset(int32_t height) {
        volatile uint8_t *data = reinterpret_cast<uint8_t *>(&saved);
        for (uint32_t i = 0; i < sizeof(saved); ++i) data[i] = 0;
        saved.version = 1;
        int32_t perColumn = (height - 104) / 90;
        if (perColumn < 1) perColumn = 1;
        for (int32_t i = 0; i < Tools + Documents; ++i)
            saved.icons[i] = {12 + (i / perColumn) * 100, 45 + (i % perColumn) * 90};
    }
    void Calculate(char key);
    void Fetch(uint32_t id, uint32_t offset, uint32_t tick);
    bool Receive(uint8_t byte);
};
} // namespace gui
} // namespace gtos
#endif
