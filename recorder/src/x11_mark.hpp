#pragma once

#include "clipboard_source.hpp"

#include <QDeadlineTimer>
#include <QElapsedTimer>

#include <memory>

struct xcb_connection_t;

namespace clip::recorder {

// The password mark of X11 programs in a Wayland session. Up to version 6.5 KWin does not pass it on, because its name
// is not a MIME type. Nothing but the mark is ever asked for.
class X11Mark {
public:
    X11Mark();
    ~X11Mark();

    // Whether an X11 program has copied just now. To be asked at each change on Wayland, which follows at once.
    bool hasNewCopy();
    quint64 copies(); // of X11 programs until now
    quint64 repeats(); // of the copies of Wayland programs, by KWin

    enum class State { None, Offered, NoAnswer };
    State state(); // of what X11 programs find on the clipboard, which stays when a Wayland program copies
    Content read(qint64 maxBytes, QDeadlineTimer deadline);

private:
    void connect();
    void takeEvents();
    void take(const void* event);
    bool isCompositor(uint32_t owner);
    State ask();
    // Whether there was an answer in time; its property is none if the program refuses.
    bool request(uint32_t target, QDeadlineTimer deadline);

    std::unique_ptr<xcb_connection_t, void (*)(xcb_connection_t*)> m_x;
    uint8_t m_ownerEvent = 0;
    uint32_t m_window = 0;
    uint32_t m_clipboard = 0;
    uint32_t m_targets = 0;
    uint32_t m_mark = 0;
    uint32_t m_property = 0;
    uint32_t m_managerCheck = 0;

    bool m_isNew = false; // the last copy, and it has not been asked yet
    State m_state = State::None;
    QElapsedTimer m_sinceCopy;
    quint64 m_copies = 0;
    quint64 m_repeats = 0;
    uint32_t m_requested = 0;
    bool m_hasAnswer = false;
    uint32_t m_answer = 0; // the property
};

} // namespace clip::recorder
