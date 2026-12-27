#include "helpers.hpp"
#include "kwin.hpp"

#include <QDBusConnectionInterface>

using namespace clip;
using namespace clip::test;

namespace {

// Where a test runs: headless KWin as in Plasma, or the display of the tests with openbox.
struct Desktop {
    explicit Desktop(bool isWayland, const KWin::Options& options = {}) : isWayland(isWayland)
    {
        if (isWayland)
            kwin = std::make_unique<KWin>(options);
    }
    void press(QStringList keys) const
    {
        if (!isWayland)
            keys.prepend("--x11");
        OtherProgram program(CLIP_KEYS, keys);
        const int code = program.wait(20'000);
        INFO(program.errors().toStdString());
        REQUIRE(code == 0);
    }
    const bool isWayland;
    std::unique_ptr<KWin> kwin;
};

// Another program: a window with a field for text.
class Field : public OtherProgram {
public:
    explicit Field(const Desktop& desktop, const QString& id = QStringLiteral("org.example.field"))
        : OtherProgram(thisProgram(), {"--field", id})
    {
        if (desktop.isWayland) {
            waitForOutputOrTime();
            desktop.kwin->activate(id.toUtf8(), 200);
        }
        REQUIRE(eventually([&] { return isActive(); }, 10'000));
    }
    bool isActive() { return last({"active", "inactive"}) == "active"; }
    QString text()
    {
        const QByteArray line = last({"text"});
        return QString::fromUtf8(line.sliced(std::min<qsizetype>(line.size(), 5)));
    }

private:
    void waitForOutputOrTime() { (void)eventually([&] { return isActive(); }, 3'000); }
    QByteArray last(const QByteArrayList& words)
    {
        m_said += output();
        const QByteArrayList lines = m_said.split('\n');
        for (qsizetype i = lines.size() - 2; i >= 0; --i) { // behind the last end of a line may be a half one
            if (words.contains(lines[i].split(' ').first()))
                return lines[i];
        }
        return {};
    }
    QByteArray m_said;
};

} // namespace

TEST_CASE("Test keys arrive")
{
    const bool isWayland = GENERATE(true, false);
    INFO((isWayland ? "KWin" : "X11"));
    const Desktop desktop(isWayland, {.hasShortcuts = true});
    if (isWayland)
        CHECK(eventually([] { return QDBusConnection::sessionBus().interface()->isServiceRegistered("org.kde.kglobalaccel").value(); }));
    Field field(desktop);
    desktop.press({"a", "shift+b", "down:c", "wait:50", "up:c", "1"});
    CHECK(eventually([&] { return field.text() == u"aBc1"; }));
    CHECK(field.text() == u"aBc1");
}
