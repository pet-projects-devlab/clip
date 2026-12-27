#include "offer.hpp"

#include <QClipboard>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QImage>
#include <QMimeData>

using namespace clip::test;

namespace {

const QMimeData& seen(QClipboard::Mode mode = QClipboard::Clipboard)
{
    QTest::qWait(50); // the change of the owner has to arrive
    return *QGuiApplication::clipboard()->mimeData(mode);
}

} // namespace

TEST_CASE("Offered formats and requests are listed")
{
    {
        Offering offer({"--text", "Договор", "--html", "<b>x</b>", "--rtf", "{\\rtf1 x}", "--png", "40x30", "--files", "file:///a",
                        "file:///b", "--format", "own/name=value", "--mark", "secret"});
        const QMimeData& data = seen();
        QStringList names = data.formats();
        names.removeAll("TARGETS"); // Qt adds these two
        names.removeAll("application/x-qt-image");
        CHECK(names == QStringList{"text/plain;charset=utf-8", "text/html", "text/rtf", "image/png", "text/uri-list",
                                            "own/name", "x-kde-passwordManagerHint", "text/plain"}); // the last one is UTF8_STRING
        CHECK(offer.requests().isEmpty()); // looking at the names is no request
        CHECK(data.data("text/plain;charset=utf-8") == "Договор");
        CHECK(data.data("text/html") == "<b>x</b>");
        CHECK(data.data("text/rtf") == "{\\rtf1 x}");
        CHECK(QImage::fromData(data.data("image/png")).size() == QSize(40, 30));
        CHECK(data.data("text/uri-list") == "file:///a\r\nfile:///b\r\n");
        CHECK(data.data("own/name") == "value");
        CHECK(data.data("x-kde-passwordManagerHint") == "secret");
        CHECK(eventually([&] { return offer.requests().size() == 7; }));
        CHECK(offer.requests() == QByteArrayList{"text/plain;charset=utf-8", "text/html", "text/rtf", "image/png",
                                                 "text/uri-list", "own/name", "x-kde-passwordManagerHint"});

        const Offering next({"--text", "next"});
        CHECK(eventually([&] { return offer.hasEnded(); }));
        CHECK(seen().data("text/plain;charset=utf-8") == "next");
    }
    {
        // Larger than one request to the X server can be; still a picture.
        const Offering offer({"--png", "10x10", "--size", "20"});
        const QByteArray picture = seen().data("image/png");
        CHECK(picture.size() == 20 * 1024 * 1024);
        CHECK(QImage::fromData(picture).size() == QSize(10, 10));
    }
    {
        const Offering clipboard({"--text", "clipboard"});
        const Offering primary({"--text", "selected", "--primary"});
        CHECK(seen(QClipboard::Selection).data("text/plain;charset=utf-8") == "selected");
        CHECK(seen().data("text/plain;charset=utf-8") == "clipboard");
    }
    {
        Offering offer({"--text", "text", "--rapid", "5", "20"});
        CHECK(eventually([&] { return offer.offers() == 5; }));
        CHECK(seen().data("text/plain;charset=utf-8") == "text 5");
    }
    {
        Offering offer({"--text", "text", "--loop"});
        CHECK(seen().data("text/plain;charset=utf-8") == "text 1");
        CHECK(eventually([&] { return offer.offers() == 2; }));
        CHECK(seen().data("text/plain;charset=utf-8") == "text 2");
    }
    {
        Offering offer({"--text", "text", "--html", "<b>", "--silent", "text/html", "--seconds", "7"});
        const QMimeData& data = seen();
        CHECK(data.data("text/plain;charset=utf-8") == "text");
        QElapsedTimer clock;
        clock.start();
        CHECK(data.data("text/html") == "");
        CHECK(clock.elapsed() > 4'500);
        CHECK(offer.requests() == QByteArrayList{"text/plain;charset=utf-8", "text/html"});
        CHECK(eventually([&] { return offer.hasEnded(); }));
    }
}

TEST_CASE("Offer from a window")
{
    Offering offer({"--window", "org.example.one", "--window-title", "A title", "--text", "text", "--on-key"});
    QTest::qWait(300);
    CHECK(offer.offers() == 0);
    offer.copy();
    CHECK(seen().data("text/plain;charset=utf-8") == "text");
    offer.copy();
    CHECK(offer.offers() == 2);
    const Offering other({"--text", "other"});
    CHECK(seen().data("text/plain;charset=utf-8") == "other");
    CHECK_FALSE(offer.hasEnded());
    offer.copy();
    CHECK(seen().data("text/plain;charset=utf-8") == "text");
}
