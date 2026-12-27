// Offers a clipboard content without having the keyboard focus, for the tests: also programs that do not answer, that
// never end, or that copy in a loop. Prints "offered" for each offer and the name of each format that is asked for.
#include <KSystemClipboard>

#include <QBuffer>
#include <QGuiApplication>
#include <QImage>
#include <QMimeData>
#include <QTimer>

#include <xcb/xcb.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <list>
#include <memory>
#include <optional>
#include <thread>

#include <poll.h>

namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr auto dripTime = 500ms;
constexpr qsizetype chunkSize = 256 * 1024;

enum class Way { Normal, Silent, Drip, Endless };

struct Piece {
    QByteArray name;
    QByteArray data;
    Way way = Way::Normal;
};

struct Options {
    QList<Piece> pieces;
    bool primary = false;
    bool loop = false;
    int rapidCount = 1;
    std::chrono::milliseconds rapidTime{0};
    std::optional<std::chrono::milliseconds> life;
};

void say(const QByteArray& line)
{
    std::printf("%s\n", line.constData());
    std::fflush(stdout);
}

[[noreturn]] void refuse(const QString& why)
{
    std::fprintf(stderr, "clip-offer: %s\n", qUtf8Printable(why));
    std::exit(64);
}

QByteArray picture(const QString& size)
{
    const QStringList sides = size.split('x');
    QImage image(sides.value(0).toInt(), sides.value(1).toInt(), QImage::Format_RGB32);
    if (image.isNull())
        refuse("no picture of size " + size);
    image.fill(Qt::darkCyan);
    QByteArray data;
    QBuffer buffer(&data);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return data;
}

Options optionsFrom(QStringList arguments)
{
    Options options;
    const auto value = [&] {
        if (arguments.isEmpty())
            refuse("a value is missing");
        return arguments.takeFirst();
    };
    const auto last = [&]() -> Piece& {
        if (options.pieces.isEmpty())
            refuse("this option belongs behind a format");
        return options.pieces.last();
    };
    while (!arguments.isEmpty()) {
        const QString option = arguments.takeFirst();
        if (option == "--text") {
            options.pieces << Piece{"text/plain;charset=utf-8", value().toUtf8()};
        } else if (option == "--html") {
            options.pieces << Piece{"text/html", value().toUtf8()};
        } else if (option == "--rtf") {
            options.pieces << Piece{"text/rtf", value().toUtf8()};
        } else if (option == "--png") {
            options.pieces << Piece{"image/png", picture(value())};
        } else if (option == "--files") {
            QByteArray addresses;
            while (!arguments.isEmpty() && !arguments.first().startsWith("--"))
                addresses += value().toUtf8() + "\r\n";
            options.pieces << Piece{"text/uri-list", addresses};
        } else if (option == "--format") { // the value may have bytes as \xNN
            const QString pair = value();
            QByteArray data = pair.section('=', 1).toUtf8();
            for (qsizetype at = 0; (at = data.indexOf("\\x", at)) >= 0; ++at)
                data.replace(at, 4, QByteArray::fromHex(data.mid(at + 2, 2)));
            options.pieces << Piece{pair.section('=', 0, 0).toUtf8(), data};
        } else if (option == "--mark") {
            options.pieces << Piece{"x-kde-passwordManagerHint", value().toUtf8()};
        } else if (option == "--size") { // of the format before it, in MB; pictures stay valid
            last().data = last().data.leftJustified(value().toInt() * 1024 * 1024, ' ');
        } else if (option == "--silent") { // offered, but there is no answer
            const QByteArray name = value().toUtf8();
            const auto piece = std::ranges::find(options.pieces, name, &Piece::name);
            if (piece != options.pieces.end())
                piece->way = Way::Silent;
            else
                options.pieces << Piece{name, {}, Way::Silent};
        } else if (option == "--drip") { // the format before it: a byte every half second, without end
            last().way = Way::Drip;
        } else if (option == "--endless") { // the format before it: as fast as it is taken, without end
            last().way = Way::Endless;
        } else if (option == "--loop") { // each request leads to a new content, numbered as with --rapid, and at most as many
            options.loop = true;
        } else if (option == "--rapid") { // so many contents after each other, with "text 1", "text 2", ...
            options.rapidCount = value().toInt();
            options.rapidTime = std::chrono::milliseconds(value().toInt());
        } else if (option == "--primary") { // what is selected with the mouse
            options.primary = true;
        } else if (option == "--seconds") {
            options.life = std::chrono::milliseconds(static_cast<int>(value().toDouble() * 1'000));
        } else {
            refuse("unknown option " + option);
        }
    }
    if (options.pieces.isEmpty())
        refuse("nothing to offer");
    return options;
}

// The contents, one after another.
class Contents {
public:
    explicit Contents(const Options& options) : m_options(options) {}
    QList<Piece> next()
    {
        ++m_number;
        QList<Piece> pieces = m_options.pieces;
        if (m_options.loop || m_options.rapidCount > 1)
            pieces.first().data += ' ' + QByteArray::number(m_number);
        return pieces;
    }
    int number() const { return m_number; }

private:
    const Options& m_options;
    int m_number = 0;
};

// Answers the requests itself, because Qt cannot stay silent.
class X11Offer {
public:
    explicit X11Offer(const Options& options) : m_options(options), m_contents(options), m_x(xcb_connect(nullptr, nullptr))
    {
        if (xcb_connection_has_error(m_x))
            refuse("no X display");
        const xcb_screen_t* screen = xcb_setup_roots_iterator(xcb_get_setup(m_x)).data;
        m_window = xcb_generate_id(m_x);
        xcb_create_window(m_x, XCB_COPY_FROM_PARENT, m_window, screen->root, 0, 0, 1, 1, 0, XCB_WINDOW_CLASS_INPUT_ONLY,
                          XCB_COPY_FROM_PARENT, 0, nullptr);
        m_selection = options.primary ? xcb_atom_t(XCB_ATOM_PRIMARY) : atom("CLIPBOARD");
        m_targets = atom("TARGETS");
        m_incremental = atom("INCR");
        m_utf8Text = atom("text/plain;charset=utf-8");
        m_utf8String = atom("UTF8_STRING");
    }
    ~X11Offer() { xcb_disconnect(m_x); }

    int run()
    {
        const auto start = Clock::now();
        offer();
        auto nextOffer = start + m_options.rapidTime;
        while (true) {
            while (xcb_generic_event_t* event = xcb_poll_for_event(m_x)) {
                const std::unique_ptr<xcb_generic_event_t, decltype(&std::free)> owned(event, &std::free);
                if (!handle(*event))
                    return 0; // another program has copied
            }
            if (xcb_connection_has_error(m_x))
                return 0;
            const auto now = Clock::now();
            if (m_options.life && now - start > *m_options.life)
                return 0;
            if (!m_options.loop && m_contents.number() < m_options.rapidCount && now >= nextOffer) {
                offer();
                nextOffer += m_options.rapidTime;
            }
            for (Transfer& transfer : m_transfers) {
                if (transfer.isWaitingToDrip && now >= transfer.nextDrip) {
                    transfer.isWaitingToDrip = false;
                    transfer.nextDrip = now + dripTime;
                    write(transfer, "x");
                }
            }
            xcb_flush(m_x);
            pollfd wait{xcb_get_file_descriptor(m_x), POLLIN, 0};
            ::poll(&wait, 1, 10);
        }
    }

private:
    struct Transfer {
        xcb_window_t window;
        xcb_atom_t property;
        xcb_atom_t type;
        QByteArray rest;
        Way way;
        bool isWaitingToDrip = false;
        Clock::time_point nextDrip = {};
        bool isDone = false;
    };

    xcb_atom_t atom(const QByteArray& name)
    {
        const std::unique_ptr<xcb_intern_atom_reply_t, decltype(&std::free)> reply(
            xcb_intern_atom_reply(m_x, xcb_intern_atom(m_x, 0, static_cast<uint16_t>(name.size()), name.constData()), nullptr), &std::free);
        return reply ? reply->atom : xcb_atom_t(XCB_ATOM_NONE);
    }

    void offer()
    {
        m_pieces = m_contents.next();
        m_atoms.clear();
        for (const Piece& piece : std::as_const(m_pieces))
            m_atoms << atom(piece.name);
        xcb_set_selection_owner(m_x, m_window, m_selection, XCB_CURRENT_TIME);
        xcb_flush(m_x);
        say("offered");
    }

    bool handle(const xcb_generic_event_t& event)
    {
        switch (event.response_type & 0x7f) {
        case XCB_SELECTION_CLEAR:
            return false;
        case XCB_SELECTION_REQUEST:
            answer(reinterpret_cast<const xcb_selection_request_event_t&>(event));
            break;
        case XCB_PROPERTY_NOTIFY: {
            const auto& change = reinterpret_cast<const xcb_property_notify_event_t&>(event);
            if (change.state == XCB_PROPERTY_DELETE)
                goOn(change.window, change.atom);
            break;
        }
        default:
            break;
        }
        return true;
    }

    void answer(const xcb_selection_request_event_t& request)
    {
        xcb_selection_notify_event_t reply{};
        reply.response_type = XCB_SELECTION_NOTIFY;
        reply.time = request.time;
        reply.requestor = request.requestor;
        reply.selection = request.selection;
        reply.target = request.target;
        reply.property = request.property ? request.property : request.target;

        bool newOffer = false;
        const bool isAlias = request.target == m_utf8String && !m_atoms.contains(m_utf8String);
        if (request.target == m_targets) {
            QList<xcb_atom_t> names{m_targets};
            names += m_atoms;
            if (m_atoms.contains(m_utf8Text) && !m_atoms.contains(m_utf8String))
                names << m_utf8String; // as every X11 program does; KWin asks for no other name
            xcb_change_property(m_x, XCB_PROP_MODE_REPLACE, request.requestor, reply.property, XCB_ATOM_ATOM, 32,
                                static_cast<uint32_t>(names.size()), names.constData());
        } else if (const auto index = m_atoms.indexOf(isAlias ? m_utf8Text : request.target); index >= 0) {
            const Piece& piece = m_pieces.at(index);
            say(piece.name);
            if (piece.way == Way::Silent)
                return;
            if (piece.way == Way::Normal && piece.data.size() <= chunkSize) {
                xcb_change_property(m_x, XCB_PROP_MODE_REPLACE, request.requestor, reply.property, request.target, 8,
                                    static_cast<uint32_t>(piece.data.size()), piece.data.constData());
            } else {
                const uint32_t mask = XCB_EVENT_MASK_PROPERTY_CHANGE;
                xcb_change_window_attributes(m_x, request.requestor, XCB_CW_EVENT_MASK, &mask);
                const auto size = static_cast<uint32_t>(piece.data.size());
                xcb_change_property(m_x, XCB_PROP_MODE_REPLACE, request.requestor, reply.property, m_incremental, 32, 1, &size);
                m_transfers.push_back({request.requestor, reply.property, request.target, piece.data, piece.way});
            }
            newOffer = m_options.loop && (m_options.rapidCount == 1 || m_contents.number() < m_options.rapidCount);
        } else {
            reply.property = XCB_ATOM_NONE;
        }
        xcb_send_event(m_x, 0, request.requestor, 0, reinterpret_cast<const char*>(&reply));
        xcb_flush(m_x);
        if (newOffer)
            offer();
    }

    // The reader has taken a part and wants the next one.
    void goOn(xcb_window_t window, xcb_atom_t property)
    {
        for (Transfer& transfer : m_transfers) {
            if (transfer.window != window || transfer.property != property)
                continue;
            if (transfer.way == Way::Drip) {
                transfer.isWaitingToDrip = true;
            } else if (transfer.way == Way::Endless) {
                write(transfer, QByteArray(chunkSize, 'x'));
            } else {
                write(transfer, transfer.rest.left(chunkSize)); // the empty one is the end
                transfer.isDone = transfer.rest.isEmpty();
                transfer.rest = transfer.rest.sliced(std::min(chunkSize, transfer.rest.size()));
            }
        }
        std::erase_if(m_transfers, [](const Transfer& transfer) { return transfer.isDone; });
    }

    void write(const Transfer& transfer, const QByteArray& part)
    {
        xcb_change_property(m_x, XCB_PROP_MODE_REPLACE, transfer.window, transfer.property, transfer.type, 8,
                            static_cast<uint32_t>(part.size()), part.constData());
    }

    const Options& m_options;
    Contents m_contents;
    xcb_connection_t* const m_x;
    xcb_window_t m_window = 0;
    xcb_atom_t m_selection = 0;
    xcb_atom_t m_targets = 0;
    xcb_atom_t m_incremental = 0;
    xcb_atom_t m_utf8Text = 0;
    xcb_atom_t m_utf8String = 0;
    QList<Piece> m_pieces;
    QList<xcb_atom_t> m_atoms;
    std::list<Transfer> m_transfers;
};

// On Wayland Qt answers, so a silent program is one that sleeps.
class SlowData : public QMimeData {
    Q_OBJECT
public:
    explicit SlowData(const QList<Piece>& pieces) : m_pieces(pieces) {}
    QStringList formats() const override
    {
        QStringList names;
        for (const Piece& piece : m_pieces)
            names << QString::fromUtf8(piece.name);
        return names;
    }
    bool hasFormat(const QString& name) const override { return formats().contains(name); }

signals:
    void asked() const;

protected:
    QVariant retrieveData(const QString& name, QMetaType) const override
    {
        auto index = formats().indexOf(name);
        if (index < 0 && name == "text/plain") // KGuiAddons asks for this one when the name with the encoding is wanted
            index = formats().indexOf(QStringLiteral("text/plain;charset=utf-8"));
        if (index < 0)
            return {};
        const Piece& piece = m_pieces.at(index);
        say(piece.name);
        if (piece.way != Way::Normal)
            std::this_thread::sleep_for(60s);
        emit asked();
        return piece.data;
    }

private:
    const QList<Piece> m_pieces;
};

int offerOnWayland(const Options& options)
{
    KSystemClipboard* clipboard = KSystemClipboard::instance();
    const auto mode = options.primary ? QClipboard::Selection : QClipboard::Clipboard;
    Contents contents(options);
    const std::function<void()> offer = [&] {
        auto* data = new SlowData(contents.next());
        if (options.loop)
            QObject::connect(data, &SlowData::asked, qApp, offer, Qt::QueuedConnection);
        clipboard->setMimeData(data, mode);
        say("offered");
    };
    QObject::connect(clipboard, &KSystemClipboard::changed, qApp, [&](QClipboard::Mode changed) {
        if (changed == mode && !qobject_cast<const SlowData*>(clipboard->mimeData(mode)))
            QCoreApplication::quit(); // another program has copied
    });
    QTimer rapid;
    QObject::connect(&rapid, &QTimer::timeout, qApp, [&] {
        if (contents.number() < options.rapidCount)
            offer();
    });
    offer();
    if (options.rapidCount > 1)
        rapid.start(options.rapidTime);
    if (options.life)
        QTimer::singleShot(*options.life, qApp, &QCoreApplication::quit);
    return QGuiApplication::exec();
}

} // namespace

int main(int argc, char** argv)
{
    const QGuiApplication app(argc, argv);
    QGuiApplication::setQuitOnLastWindowClosed(false);
    const Options options = optionsFrom(QCoreApplication::arguments().mid(1));
    return QGuiApplication::platformName() == "wayland" ? offerOnWayland(options) : X11Offer(options).run();
}

#include "clip_offer.moc"
