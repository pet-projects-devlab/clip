#include "file_view.hpp"
#include "file_fixture.hpp"
#include "file_watch.hpp"
#include "helpers.hpp"
#include "pictures.hpp"
#include "recording_window_fixture.hpp"

#include <QScrollBar>

#include <mutex>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

QString marked(const WindowTest& test, const char* name) { return test.child<MarkedText>(name)->text(); }
FileList* list(const WindowTest& test) { return test.child<FileList>("fileList"); }
QString inList(const WindowTest& test, int row, int role = Qt::DisplayRole) { return list(test)->model()->index(row, 0).data(role).toString(); }
[[nodiscard]] bool says(const WindowTest& test, const QString& state)
{
    return eventually([&] { return test.child("fileState")->isVisible() && test.label("fileState") == state; });
}

} // namespace

TEST_CASE("Several files with their states")
{
    const Files files;
    QList<FileDetails> all;
    for (int i = 1; i <= 250; ++i)
        all << files.made(QString("folder/f%1.txt").arg(i));
    files.remove("folder/f2.txt");
    files.write("folder/f3.txt", "longer than before");
    std::mutex mutex;
    QSet<QByteArray> asked;
    WindowTest test;
    test.outside.lookUp = [&](const QByteArray& path) {
        const std::scoped_lock lock(mutex);
        asked << path;
        return statFile(path);
    };
    prepare(test.file, [&](HistoryStore& store) { REQUIRE(store.add(fileCopy(all))); });
    test.open();
    REQUIRE(says(test, "Не найдено: 1; Изменено: 1; Не проверено: 50"));
    CHECK(marked(test, "fileName") == u"250 файлов");
    REQUIRE(list(test)->model()->rowCount() == 200);
    const QString folder = files.path("folder");
    const QString states[] = {"на месте", "не найден", "изменён", "на месте"};
    for (int row = 0; row < 4; ++row) {
        CHECK(inList(test, row) == QString("f%1.txt").arg(row + 1));
        CHECK(inList(test, row, FileList::DetailsRole) == folder + " · 10 Б");
        CHECK(inList(test, row, FileList::StateRole) == states[row]);
        CHECK(inList(test, row, Qt::AccessibleTextRole).contains(states[row]));
    }
    CHECK(test.label("moreFiles") == u"И ещё 50, они не проверяются");
    CHECK(asked.size() == 200);
    CHECK(list(test)->currentIndex().row() == 0);

    // One stop for Tab; the arrows move in it, and Del does not delete the entry.
    list(test)->setFocus();
    test.press(Qt::Key_Down);
    CHECK(list(test)->currentIndex().row() == 1);
    CHECK(test.view()->currentIndex().row() == 0);
    test.press(Qt::Key_Delete);
    CHECK(test.list().rowCount() == 1);
    test.press(Qt::Key_Tab);
    CHECK_FALSE(list(test)->hasFocus());
}

TEST_CASE("File copied again after a change")
{
    const Files files;
    RecordingWindow test;
    prepare(test.file, [&](HistoryStore& store) {
        REQUIRE(store.add(fileCopy({files.made("a.txt")})));
        REQUIRE(store.add(textCopy("newer")));
    });
    files.write("a.txt", "longer than before");
    test.open();
    test.connectRecorder();
    test.select("a.txt");
    const FileDetails now = files.details("a.txt");
    const QString changed = Wording(Language::Russian).fullMoment(QDateTime::fromMSecsSinceEpoch(*now.modifiedMs));
    REQUIRE(says(test, "Файл изменён после копирования: 18 Б, " + changed + ". Вставится новая версия"));
    CHECK(test.label("fileSize") == u"10 Б"); // as it was
    test.copy(fileCopy({now}, QDateTime::currentMSecsSinceEpoch()));
    REQUIRE(says(test, "✓ Файл на месте, после копирования не менялся"));
    CHECK(test.label("fileSize") == u"18 Б");
    CHECK(test.label("fileChanged") == changed);
    CHECK(test.label("fileCopied").startsWith(u"Сегодня"));
    CHECK(test.selected() == u"a.txt");
}

TEST_CASE("Copying a missing file says so")
{
    const Files files;
    WindowTest test;
    const FileDetails one = files.made("one.txt");
    const QList<FileDetails> three{files.made("a.txt"), files.made("b.txt"), files.made("c.txt")};
    for (const char* name : {"one.txt", "a.txt", "c.txt"})
        files.remove(name);
    prepare(test.file, [&](HistoryStore& store) {
        REQUIRE(store.add(fileCopy({three[1]})));
        REQUIRE(store.add(fileCopy(three)));
        REQUIRE(store.add(fileCopy({one})));
    });
    test.open();
    const auto copied = [&](const QString& words) { return eventually([&] { return test.child("copied")->isVisible() && test.label("copied") == words; }); };
    REQUIRE(says(test, "Файл не найден"));
    test.press(Qt::Key_Return);
    CHECK(copied("Скопировано, но файл не найден"));
    CHECK(pasted().value("text/uri-list").trimmed() == one.uri);
    test.press(Qt::Key_Down);
    REQUIRE(says(test, "Не найдено: 2"));
    test.press(Qt::Key_Return);
    CHECK(copied("Скопировано, но не найдено файлов: 2"));
    test.press(Qt::Key_Down);
    REQUIRE(says(test, "✓ Файл на месте, после копирования не менялся"));
    test.press(Qt::Key_Return);
    CHECK(copied("Скопировано"));
}

TEST_CASE("Files are looked up but not opened")
{
    const Files files;
    const QList<FileDetails> three{files.made("text.docx"), files.made("photo.png", pngOf({30, 20})), files.made("folder/inside.txt")};
    WindowTest test;
    prepare(test.file, [&](HistoryStore& store) {
        REQUIRE(store.add(fileCopy({three[0]})));
        REQUIRE(store.add(fileCopy({three[1]})));
        REQUIRE(store.add(fileCopy({files.details("folder")})));
        REQUIRE(store.add(fileCopy({three[0], three[1], files.details("folder")})));
    });
    const FileWatch watch(files.path());
    test.open();
    REQUIRE(says(test, "✓ Все файлы на месте"));
    list(test)->setCurrentIndex(list(test)->model()->index(2, 0));
    for (const char* state : {"✓ Папка на месте", "✓ Файл на месте, после копирования не менялся", "✓ Файл на месте, после копирования не менялся"}) {
        test.view()->setFocus();
        test.press(Qt::Key_Down);
        REQUIRE(says(test, state));
    }
    const QStringList touched = watch.touched();
    for (const char* name : {"text.docx", "photo.png", "folder"})
        CHECK(touched.contains(files.path(name)));
    CHECK_FALSE(touched.contains(files.path("folder/inside.txt")));
    CHECK(watch.opened() == QStringList());
}

TEST_CASE("Unusual names of files")
{
    WindowTest test;
    const QByteArray folder = "file:///home/u/%D0%9F%D0%B0%D0%BF%D0%BA%D0%B0%0Ax/";
    const QList<std::pair<QByteArray, QString>> names{
        {"two%0Alines.txt", "two\uFFFDlines.txt"},
        {QByteArray("photo\u202Egnp.exe").toPercentEncoding(), "photo\uFFFDgnp.exe"},
        {"%FF%FE.txt", "\uFFFD\uFFFD.txt"},
        {QByteArray("שלום.txt").toPercentEncoding(), "שלום.txt"},
        {QByteArray(255, 'W'), QString(255, u'W')},
        {"a%2Fb", "a/b"},
        {"<b>x%3C%2Fb>&amp;", "<b>x</b>&amp;"},
    };
    prepare(test.file, [&](HistoryStore& store) {
        QList<FileDetails> all;
        for (const auto& [name, shown] : names) {
            all << FileDetails{folder + name, false, 1, 1};
            REQUIRE(store.add(fileCopy({all.last()})));
        }
        REQUIRE(store.add(fileCopy(all)));
    });
    test.open();
    test.window->resize(test.window->minimumSize());
    REQUIRE(says(test, "Не найдено: 7"));
    for (int row = 0; row < names.size(); ++row) {
        CHECK(inList(test, row) == names[row].second);
        CHECK(inList(test, row, FileList::DetailsRole) == u"/home/u/Папка\uFFFDx · 1 Б");
    }
    for (int row = 1; row <= names.size(); ++row) {
        test.view()->setCurrentIndex(test.list().index(row));
        REQUIRE(says(test, "Файл не найден"));
        REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
        CHECK(marked(test, "fileName") == names[names.size() - row].second);
        const QString title = test.list().index(row).data().toString(); // shortened, and with a space for the end of a line
        CHECK_FALSE(title.contains(u'\u202E'));
        CHECK((title.contains(u"photo") ? title : QString()) == (names[names.size() - row].second.contains(u"photo") ? "photo\uFFFDgnp.exe" : ""));
        CHECK(marked(test, "fileFolder") == u"/home/u/Папка\uFFFDx");
        CHECK(test.window->size() == test.window->minimumSize());
        test.window->grab();
    }
}

TEST_CASE("Home folder is shortened")
{
    WindowTest test;
    const QByteArray home = QFile::encodeName(QDir::homePath());
    prepare(test.file, [&](HistoryStore& store) {
        REQUIRE(store.add(fileCopy({{"file://" + home + "-other/c", false, 1, 1}})));
        REQUIRE(store.add(fileCopy({{"file://" + home + "/b", false, 1, 1}})));
        REQUIRE(store.add(fileCopy({{"file://" + home + "/x/a", false, 1, 1}})));
    });
    test.open();
    for (const QString& folder : {QString("~/x"), QString("~"), QDir::homePath() + "-other"}) {
        REQUIRE(says(test, "Файл не найден"));
        CHECK(marked(test, "fileFolder") == folder);
        test.view()->setFocus();
        test.press(Qt::Key_Down);
        REQUIRE(eventually([&] { return test.window->isPreviewUpToDate(); }));
    }
}

TEST_CASE("Preview of files scrolls in a low window")
{
    WindowTest test;
    const Files files;
    prepare(test.file, [&](HistoryStore& store) {
        QList<FileDetails> all;
        for (int i = 0; i < 20; ++i)
            all << files.made(QString("f%1.txt").arg(i));
        REQUIRE(store.add(fileCopy(all)));
    });
    test.open();
    REQUIRE(says(test, "✓ Все файлы на месте"));
    auto* view = test.child<FileView>("fileView");
    test.window->resize(1'100, 900);
    QTest::qWait(50);
    CHECK(view->verticalScrollBar()->maximum() == 0);
    CHECK(view->focusPolicy() == Qt::NoFocus);
    test.window->resize(test.window->minimumSize());
    QTest::qWait(50);
    REQUIRE(view->verticalScrollBar()->maximum() > 0);
    CHECK(view->focusPolicy() == Qt::StrongFocus);
    CHECK(list(test)->height() >= 2 * list(test)->visualRect(list(test)->currentIndex()).height());
    CHECK(test.child("copy")->visibleRegion().boundingRect().size() == test.child("copy")->size());
}

TEST_CASE("Preview forgets the files of a deleted entry")
{
    WindowTest test;
    const Files files;
    prepare(test.file, [&](HistoryStore& store) {
        REQUIRE(store.add(textCopy("older")));
        REQUIRE(store.add(fileCopy({files.made("secret.txt"), files.made("other.txt")})));
    });
    test.open();
    REQUIRE(says(test, "✓ Все файлы на месте"));
    REQUIRE(list(test)->model()->rowCount() == 2);
    test.press(Qt::Key_Delete);
    REQUIRE(eventually([&] { return test.window->isPreviewUpToDate() && !test.child("fileView")->isVisible(); }));
    CHECK(list(test)->model()->rowCount() == 0);
    CHECK(test.label("fileState").isEmpty());
    for (const QWidget* widget : test.window->findChildren<QWidget*>())
        CHECK_FALSE((widget->toolTip() + widget->accessibleName()).contains("secret"));
}
