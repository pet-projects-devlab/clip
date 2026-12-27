#include "file_fixture.hpp"
#include "file_view.hpp"
#include "picture_view.hpp"
#include "pictures.hpp"
#include "preview.hpp"
#include "window_fixture.hpp"

#include <QClipboard>
#include <QMimeData>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextList>
#include <QTextTable>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

// Waits until the preview shows this entry.
void showEntry(WindowTest& test, const QString& title, const QString& kind)
{
    test.select(title);
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    CHECK(test.label("previewTitle") == kind);
}

PreviewView* view(const WindowTest& test) { return test.child<PreviewView>("previewText"); }
QString shownText(const WindowTest& test) { return view(test)->toPlainText(); }

QList<QTextCharFormat> formatsOf(const QTextDocument* document)
{
    QList<QTextCharFormat> result;
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        for (auto part = block.begin(); !part.atEnd(); ++part)
            result << part.fragment().charFormat();
    }
    return result;
}

const Clock someDay = [] { return QDateTime(QDate(2026, 12, 27), QTime(15, 0)); };
const qint64 thatAfternoon = QDateTime(QDate(2026, 12, 27), QTime(14, 32)).toMSecsSinceEpoch();

} // namespace

TEST_CASE("Text and link preview")
{
    WindowTest test;
    test.clock = someDay;
    const QString lines = QString::fromUtf8("первая 😀\nвторая\n  третья");
    prepare(test.file, [&](HistoryStore& store) {
        NewEntry copy = textCopy(lines, thatAfternoon);
        copy.program = Program{"mail", "Почта"};
        REQUIRE(store.add(copy));
        REQUIRE(store.add(textCopy("https://example.com/a", thatAfternoon)));
    });
    test.open();
    showEntry(test, QString::fromUtf8("первая 😀 вторая третья"), "Текст");
    CHECK(shownText(test) == lines);
    CHECK(test.label("previewDetails") == u"Сегодня, 14:32 · Почта · 24 символа");
    CHECK_FALSE(test.child("previewNote")->isVisible());
    showEntry(test, "https://example.com/a", "Ссылка");
    CHECK(shownText(test) == u"https://example.com/a");
    CHECK(test.label("previewDetails") == u"Сегодня, 14:32 · Источник неизвестен · 21 символ");
}

TEST_CASE("Picture and file details")
{
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) {
        NewEntry picture = pictureCopy(QByteArray(412'000, 'x'), {1600, 1200});
        picture.program = Program{"browser", "Браузер"};
        REQUIRE(store.add(picture));
        NewEntry files;
        for (int i = 1; i <= 250; ++i)
            files.files << FileDetails{"file:///home/u/" + QByteArray("Документы").toPercentEncoding() + "/f" + QByteArray::number(i) + "%20x.txt", false, i * 1'000, {}};
        files.files[1] = FileDetails{"smb://server/share/folder", true, {}, {}};
        files.files[2] = FileDetails{"file:///%FF<b>.txt", {}, {}, {}};
        REQUIRE(store.add(files));
    });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    CHECK_FALSE(view(test)->isVisible());
    CHECK(test.child<MarkedText>("fileName")->text() == u"250 файлов");
    const auto* files = test.child<FileList>("fileList");
    const auto shown = [&](int row, int role = Qt::DisplayRole) { return files->model()->index(row, 0).data(role).toString(); };
    CHECK(shown(0) == u"f1 x.txt");
    CHECK(shown(0, FileList::DetailsRole) == u"/home/u/Документы · 1 КБ");
    CHECK(shown(1) == u"folder");
    CHECK(shown(1, FileList::DetailsRole) == u"smb://server/share");
    CHECK(shown(2) == QString(QChar::ReplacementCharacter) + "<b>.txt");
    CHECK(shown(2, FileList::DetailsRole) == u"/");
    CHECK(shown(199) == u"f200 x.txt");
    CHECK(files->model()->rowCount() == 200);
    CHECK(test.label("moreFiles").startsWith(u"И ещё 50"));

    showEntry(test, "", "Картинка");
    CHECK_FALSE(view(test)->isVisible());
    CHECK(test.label("pictureDimensions") == u"1600 × 1200");
    CHECK(test.label("pictureFormat") == u"PNG");
    CHECK(test.label("pictureData") == u"412 КБ");
    CHECK(test.label("pictureProgram") == u"Браузер");
}

TEST_CASE("Preview follows the selection")
{
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) {
        for (int i = 0; i < 12; ++i) {
            const QByteArray number = QByteArray::number(i);
            const NewEntry copies[] = {textCopy("plain " + number), textCopy("https://example.com/" + number), pictureCopy(pngOf({100 + i, 20}), {100 + i, 20}),
                                       fileCopy({{"file:///nowhere/file" + number, false, i, i}})};
            REQUIRE(store.add(copies[i % 4]));
        }
    });
    test.open();
    // Heading and content always belong together.
    bool isTorn = false;
    int pictures = 0;
    const auto look = [&] {
        const QString kind = test.label("previewTitle"), content = shownText(test);
        const auto* picture = test.child<PictureView>("picture");
        if (!content.isEmpty())
            isTorn = isTorn || (kind == u"Ссылка") != content.startsWith("https") ;
        if (test.child("fileName")->isVisible())
            isTorn = isTorn || kind != u"Файл" || !test.child<MarkedText>("fileName")->text().startsWith("file");
        if (kind != u"Картинка") {
            isTorn = isTorn || picture->hasPicture();
        } else if (picture->hasPicture()) {
            ++pictures;
            isTorn = isTorn || test.label("pictureDimensions").section(' ', 0, 0).toInt() != picture->picture().width();
        }
    };
    for (int step = 0; step < 10; ++step) {
        test.press(Qt::Key_Down);
        for (int wait = 0; wait < (step % 3) * 20; ++wait) {
            QTest::qWait(3);
            look();
        }
    }
    REQUIRE(eventually([&] { look(); return test.window->isPreviewUpToDate(); }));
    CHECK_FALSE(isTorn);
    CHECK(pictures > 0);
    CHECK(test.selected() == u"https://example.com/1");
    CHECK(shownText(test) == u"https://example.com/1");
}

TEST_CASE("Entry that is gone when it is read")
{
    WindowTest test;
    qint64 goes = 0;
    prepare(test.file, [&](HistoryStore& store) {
        REQUIRE(store.add(textCopy("a")));
        goes = valueOf(store.add(textCopy("b")));
        REQUIRE(store.add(textCopy("c")));
    });
    test.open();
    test.service->occupy([&](HistoryStore* store) { REQUIRE(store->remove({goes})); });
    test.select("b");
    CHECK(eventually([&] { return test.titles() == QStringList{"c", "a"}; }));
    CHECK(eventually([&] { return test.window->isPreviewUpToDate() && shownText(test) == u"a"; }));
    CHECK(test.selected() == u"a");
}

TEST_CASE("Formatting is shown")
{
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) {
        REQUIRE(store.add(formattedCopy("Порядок",
            "<h2>Порядок оплаты</h2><p>в <b>два этапа</b> и <i>срок</i></p><ol><li>аванс</li><li>остаток</li></ol>"
            "<table border=1><tr><th>Этап</th><th>Сумма</th></tr><tr><td>Аванс</td><td>30 000</td></tr><tr><td colspan=2>Всего</td></tr></table>")));
    });
    test.open();
    showEntry(test, "Порядок", "Текст с оформлением");
    const QTextDocument* document = view(test)->document();
    const QTextBlock heading = document->findBlockByNumber(0);
    CHECK(heading.text() == u"Порядок оплаты");
    CHECK(heading.blockFormat().headingLevel() == 2);
    CHECK(QFontInfo(heading.begin().fragment().charFormat().font()).pixelSize() > 1.2 * QFontInfo(document->defaultFont()).pixelSize());
    const auto formatAt = [&](const QString& word) { return document->find(word).charFormat(); };
    CHECK(formatAt("два этапа").fontWeight() == QFont::Bold);
    CHECK(formatAt("срок").fontItalic());
    CHECK(formatAt("аванс").fontWeight() == QFont::Normal);
    const QTextBlock second = document->find("остаток").block();
    REQUIRE(second.textList());
    CHECK(second.textList()->itemText(second) == u"2.");
    const QTextTable* table = document->find("30 000").currentTable();
    REQUIRE(table);
    CHECK(table->rows() == 3);
    CHECK(document->find("Всего").currentTable()->cellAt(document->find("Всего")).columnSpan() == 2);
    CHECK(table->columns() == 2);
    // Its lines are really drawn: above, between and below the three rows.
    QTest::qWait(50);
    const QImage image = view(test)->viewport()->grab().toImage();
    int lines = 0;
    for (int y = 0; y < image.height(); ++y) {
        int run = 0, longest = 0;
        for (int x = 0; x < image.width(); ++x) {
            run = image.pixelColor(x, y) == coloursOf(false).mute ? run + 1 : 0;
            longest = std::max(longest, run);
        }
        lines += longest > 60 ? 1 : 0;
    }
    CHECK(lines == 4);
}

TEST_CASE("Own colours are left out")
{
    const bool dark = GENERATE(false, true);
    WindowTest test;
    test.scheme.set(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
    prepare(test.file, [&](HistoryStore& store) {
        REQUIRE(store.add(formattedCopy("black", "<body bgcolor=white><div style='background:#ffffff'><p style='color:#000000;background:#ffffff;font-family:Courier;font-size:90px'>black <font color=red>red</font></p></div></body>")));
        REQUIRE(store.add(formattedCopy("white", "<table bgcolor=black><tr><td bgcolor=black><span style='color:white;background-color:black'>white <a href=x>link</a></span></td></tr></table>")));
    });
    test.open();
    const Colours& colours = coloursOf(dark);
    for (const QString& title : {QString("black"), QString("white")}) {
        showEntry(test, title, "Текст с оформлением");
        const QTextDocument* document = view(test)->document();
        for (const QTextCharFormat& format : formatsOf(document)) {
            CHECK_FALSE(format.hasProperty(QTextFormat::ForegroundBrush));
            CHECK_FALSE(format.hasProperty(QTextFormat::BackgroundBrush));
            CHECK(QFontInfo(format.font()).pixelSize() <= 2 * QFontInfo(document->defaultFont()).pixelSize());
        }
        // What is really seen: nothing but text and background, and what lies between them at the edges of letters.
        QTest::qWait(50);
        const QImage image = view(test)->viewport()->grab().toImage();
        CHECK(view(test)->palette().color(QPalette::Text) == colours.ink);
        int back = 0, ink = 0, other = 0;
        const auto between = [](int value, int a, int b) { return value >= std::min(a, b) - 2 && value <= std::max(a, b) + 2; };
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                const QColor pixel = image.pixelColor(x, y);
                back += pixel == colours.field ? 1 : 0;
                ink += pixel == colours.ink ? 1 : 0;
                other += between(pixel.red(), colours.field.red(), colours.ink.red()) && between(pixel.green(), colours.field.green(), colours.ink.green())
                        && between(pixel.blue(), colours.field.blue(), colours.ink.blue()) ? 0 : 1;
            }
        }
        CHECK(back > image.width() * image.height() * 9 / 10);
        CHECK(ink > 10);
        CHECK(other == 0);
    }
}

TEST_CASE("Entry without text to show")
{
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) {
        NewEntry copy;
        copy.formats = {{"text/rtf", "{\\rtf1 x}"}};
        REQUIRE(store.add(copy));
    });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    CHECK(test.child("previewNote")->isVisible());
    CHECK(test.label("previewNote") == u"Это содержимое нельзя показать, но можно скопировать.");
    CHECK_FALSE(view(test)->isVisible());
}

TEST_CASE("Long text shows its beginning")
{
    WindowTest test;
    const QString begin = QString::fromUtf8("😀 ") + QString("слово ").repeated(16'666) + "ab"; // 100,000 characters
    prepare(test.file, [&](HistoryStore& store) {
        REQUIRE(store.add(textCopy("word " + QString(30'000, u'a'))));
        REQUIRE(store.add(formattedCopy("in a table", "<table><tr><td>" + QByteArray("word ").repeated(19'998) + "</td></tr><tr><td>0123456789</td></tr><tr><td>end</td></tr></table>tail")));
        REQUIRE(store.add(textCopy(begin)));
        REQUIRE(store.add(textCopy(begin + "c")));
    });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    CHECK(shownText(test) == begin);
    CHECK(test.label("previewNote") == u"Показано начало. Копируется всё целиком.");
    test.press(Qt::Key_Return);
    CHECK(eventually([&] { return test.child("copied")->isVisible(); }));
    CHECK(QApplication::clipboard()->mimeData()->data("text/plain") == (begin + "c").toUtf8());
    CHECK(test.label("previewDetails").endsWith(u"100\u00a0001 символ"));
    test.press(Qt::Key_Down);
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    CHECK(shownText(test) == begin);
    CHECK_FALSE(test.child("previewNote")->isVisible());

    // Inside a table, whose earlier rows must stay.
    showEntry(test, "in a table", "Текст с оформлением");
    CHECK(shownText(test).contains("word word"));
    CHECK_FALSE(shownText(test).contains("end"));
    CHECK_FALSE(shownText(test).contains("tail"));
    CHECK(test.child("previewNote")->isVisible());

    // A long piece without a space is cut earlier.
    test.press(Qt::Key_Down);
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    CHECK(shownText(test).size() == 5 + 20'000);
    CHECK(test.child("previewNote")->isVisible());
}

TEST_CASE("Partly searchable entry says so")
{
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) { REQUIRE(store.add(textCopy(QString("слово ").repeated(170'000)))); });
    test.open();
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    CHECK(test.label("previewNote") == u"Показано начало. Копируется всё целиком.\nПоиск видит только первый миллион знаков.");
}

TEST_CASE("Matches in the preview")
{
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) {
        REQUIRE(store.add(textCopy("начало\n" + QString("строка\n").repeated(300) + "вот ЁЛКА и ещё елка\n" + QString("конец\n").repeated(100))));
        NewEntry files;
        for (int i = 0; i < 150; ++i)
            files.files << FileDetails{"file:///home/u/f" + QByteArray(i, 'x'), false, 1'000, {}};
        files.files << FileDetails{"file:///home/u/" + QByteArray("Отчёт 1").toPercentEncoding(), false, 1'000, {}};
        REQUIRE(store.add(files));
        QString zero = "a елка";
        zero[1] = QChar(u'\0');
        REQUIRE(store.add(formattedCopy(zero, "<p>שלום <b>е</b>лка 😀</p>")));
    });
    test.open();
    test.searchFor("елка");
    test.view()->setCurrentIndex(test.list().index(1));
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    const auto marked = [&] {
        QStringList result;
        for (const QTextEdit::ExtraSelection& mark : view(test)->extraSelections()) {
            CHECK(mark.format.background().color() == coloursOf(false).mark);
            result << mark.cursor.selectedText();
        }
        return result;
    };
    CHECK(marked() == QStringList{"ЁЛКА", "елка"});
    const QRect place = view(test)->cursorRect(view(test)->extraSelections().first().cursor);
    CHECK(view(test)->viewport()->rect().contains(place));
    CHECK(view(test)->verticalScrollBar()->value() > 0);

    test.press(Qt::Key_Up);
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    CHECK(marked() == QStringList{"елка"}); // across a change of formatting

    // The names of files too, but not what the preview adds to them.
    test.searchFor("отчет 1");
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    const auto* files = test.child<FileList>("fileList");
    CHECK(files->words() == u"отчет 1");
    const QModelIndex found = files->model()->index(150, 0);
    CHECK(files->viewport()->rect().contains(files->visualRect(found)));
    const QImage image = files->viewport()->grab(files->visualRect(found)).toImage();
    int markPixels = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x)
            markPixels += image.pixelColor(x, y) == coloursOf(false).mark;
    }
    CHECK(markPixels > 50);
    test.press(Qt::Key_Escape);
    REQUIRE(test.settled());
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    CHECK(marked().isEmpty());
}
