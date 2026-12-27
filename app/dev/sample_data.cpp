#include "sample_data.hpp"
#include "file_checker.hpp"
#include "made_up_copies.hpp"
#include "sample_pictures.hpp"

#include <QDir>
#include <QFile>

#include <algorithm>

namespace clip::app {

namespace {

const Program mail{"org.example.mail", "Почта"};
const Program browser{"org.example.browser", "Браузер"};
const Program files{"org.example.files", "Файлы"};
const Program terminal{"org.example.terminal", "Терминал"};
const Program editor{"org.example.editor", "Редактор текста"};
const Program writer{"libreoffice-writer", "LibreOffice Writer"};
const Program calc{"libreoffice-calc", "LibreOffice Calc"};
const Program capture{"org.example.screenshot", "Снимок экрана"};
const Program chat{"org.example.chat", "Chat"};

// What happens to a file after it was copied.
enum class Fate { Stays, Changes, Goes };
struct SampleFile {
    QString path; // in the folder of the sample
    qint64 size = 0;
    Fate fate = Fate::Stays;
};

struct Sample {
    int daysAgo;
    QTime time;
    std::optional<Program> program;
    QString text;
    bool pinned = false;
    QByteArray html = {};
    QList<SampleFile> files = {};
    std::optional<QSize> size = {};
    SamplePicture picture = SamplePicture::Screenshot;
    bool isCutOff = false;
};

QList<SampleFile> photos()
{
    QList<SampleFile> all;
    for (int i = 1; i <= 230; ++i)
        all << SampleFile{QStringLiteral("Картинки/Поездка/IMG_%1.jpg").arg(1'000 + i), 2'400'000 + i * 7'919, i == 2 ? Fate::Goes : i == 4 ? Fate::Changes : Fate::Stays};
    return all;
}

QList<Sample> samples()
{
    const QByteArray letter = "<p>Добрый день!</p><p>Высылаю договор № 45 на согласование. Просьба проверить <b>сроки</b> и "
                              "<b>порядок оплаты</b> до среды, 30 декабря.</p><p>Если замечаний нет, подпишем в четверг.</p>"
                              "<p>С уважением,<br>Анна Примерова</p>";
    const QByteArray payment = "<h2>Порядок оплаты</h2><p>Покупатель оплачивает товар <b>в два этапа</b>:</p>"
                               "<ol><li>аванс <b>30 %</b> после подписания договора;</li><li>остаток в течение 5 рабочих дней после поставки.</li></ol>"
                               "<table border=\"1\" width=\"100%\"><tr><th>Этап</th><th>Срок</th><th>Сумма</th></tr>"
                               "<tr><td>Аванс</td><td>15 января 2027</td><td>30 000 ₽</td></tr>"
                               "<tr><td>Остаток</td><td>12 февраля 2027</td><td>70 000 ₽</td></tr></table>";
    const QByteArray notes = "<h3>Release checklist</h3><ul><li>Run <b>all</b> tests</li><li>Update the <i>changelog</i></li>"
                             "<li>Tag the version, see <a href=\"https://example.com/release\">the guide</a></li></ul>";
    return {
        {0, {14, 32}, mail, "Добрый день!\n\nВысылаю договор № 45 на согласование. Просьба проверить сроки и порядок оплаты до среды, 30 декабря.\n\n"
                            "Если замечаний нет, подпишем в четверг.\n\nС уважением,\nАнна Примерова", false, letter},
        {0, {14, 28}, browser, "https://example.com/docs/договор-45"},
        {0, {14, 10}, browser, {}, false, {}, {}, QSize(1600, 1200), SamplePicture::Lake},
        {0, {13, 10}, files, {}, false, {}, {{"Документы/Договоры/Договор поставки № 45.docx", 48'200}}},
        {0, {13, 5}, files, {}, false, {}, {{"Документы/Смета.docx", 31'700}, {"Документы/План.pdf", 1'720'000}, {"Документы/Акт.pdf", 348'000}}},
        {0, {12, 58}, chat, "Прошу согласовать до среды"},
        {0, {12, 31}, capture, {}, false, {}, {}, QSize(1920, 1080)},
        {0, {11, 45}, terminal, "sudo systemctl restart nginx.service"},
        {0, {10, 20}, browser, "How do I exit vim without saving?"},
        {0, {9, 41}, mail, "Созвон переносится на 11:30, ссылка та же."},
        {1, {18, 2}, chat, {}, false, {}, {}, QSize(1080, 2340), SamplePicture::Chat},
        {1, {17, 50}, files, {}, false, {}, {{"Документы/Коммерческое предложение.docx", 37'500, Fate::Goes}}},
        {1, {17, 44}, editor, "Срок действия договора — до 31 марта 2027 года"},
        {1, {17, 2}, browser, "https://example.org/articles/clipboard-history?page=2"},
        {1, {16, 40}, files, {}, false, {}, {{"Документы/Отчёт за ноябрь.pdf", 1'310'000, Fate::Changes}}},
        {1, {16, 15}, editor, {}, false, {}, {}, QSize(2400, 600), SamplePicture::Scheme},
        {1, {16, 5}, writer, "Порядок оплаты\nПокупатель оплачивает товар в два этапа:\n1. аванс 30 % после подписания договора;\n"
                             "2. остаток в течение 5 рабочих дней после поставки.\nЭтап\tСрок\tСумма\nАванс\t15 января 2027\t30 000 ₽\n"
                             "Остаток\t12 февраля 2027\t70 000 ₽", false, payment},
        {1, {15, 12}, chat, "👍 Отлично, спасибо!"},
        {1, {11, 20}, terminal, "SELECT id FROM contracts WHERE name = 'договор'"},
        {1, {10, 3}, calc, "Январь\t120\t98\nФевраль\t134\t101\nМарт\t128\t117"},
        {2, {18, 30}, mail, "Meeting notes: the draft is ready, the review is on Thursday."},
        {2, {15, 47}, files, {}, false, {}, photos()},
        {2, {14, 0}, editor, {}, false, {}, {}, QSize(600, 600), SamplePicture::Logo},
        {2, {13, 20}, browser, {}, false, {}, {}, QSize(40, 30), SamplePicture::Dot},
        {2, {12, 40}, files, {}, false, {}, {{"Документы/Договоры", -1}}},
        {2, {12, 15}, terminal, "libreoffice --version"},
        {3, {16, 20}, writer, "Release checklist\nRun all tests\nUpdate the changelog\nTag the version, see the guide", false, notes},
        {3, {11, 11}, browser, "#0b6e5b"},
        {4, {13, 5}, files, {}, false, {}, {{"Загрузки/report-2026.pdf", 1'840'000}}},
        {4, {9, 30}, mail, "Доставка ожидается в пятницу с 10 до 14."},
        {5, {17, 17}, editor, "Не забыть: обновить инструкцию для новых сотрудников"},
        {5, {10, 48}, capture, {}, false, {}, {}, QSize(800, 600), SamplePicture::Lake, true},
        {6, {14, 14}, browser, "https://example.com/tickets/1042"},
        {7, {12, 0}, chat, "Обед в 13:00?"},
        {8, {16, 40}, terminal, "git log --oneline --graph --all"},
        {8, {9, 9}, mail, "Счёт № 118 оплачен 18 декабря."},
        {9, {15, 30}, writer, "Уважаемые коллеги! Напоминаем о переносе рабочих дней."},
        {10, {11, 25}, browser, "Ёлка своими руками: пять простых способов"},
        {11, {17, 50}, calc, "=SUM(B2:B14)*1.2"},
        {12, {13, 33}, chat, "The new keyboard shortcut works on both layouts now."},
        {13, {10, 10}, browser, "https://example.net/fonts/noto"},
        {14, {16, 16}, editor, "for file in *.txt; do\n    mv \"$file\" \"${file%.txt}.md\"\ndone"},
        {15, {10, 5}, editor, "Реквизиты для договора: ООО «Пример», ИНН 0000000000, р/с 00000000000000000000", true},
        {15, {9, 0}, mail, "Thank you for your order #20931."},
        {16, {14, 2}, files, {}, false, {}, {{"Проекты/site.zip", 7'300'000}}},
        {17, {12, 45}, terminal, "ssh user@server.example.com"},
        {18, {15, 5}, browser, "Рецепт сырников: творог 500 г, яйцо, 3 ст. л. муки"},
        {20, {11, 30}, editor, "С уважением,\nАнна Примерова\nотдел закупок", true},
        {21, {10, 0}, mail, "Отпуск согласован с 12 по 25 января."},
        {22, {17, 5}, browser, "https://example.com/maps?office=2"},
        {24, {13, 13}, chat, "See you at the station at 7 pm."},
        {25, {9, 45}, calc, "Итого\t1 254 300"},
        {27, {16, 0}, terminal, "podman ps --all"},
        {29, {12, 20}, writer, "Приложение 2 к договору: перечень оборудования"},
        {31, {10, 40}, mail, "Your password was changed on 26 November."},
        {33, {15, 15}, browser, "https://example.org/weather/week"},
        {35, {11, 55}, editor, "TODO: проверить перевод на странице «О программе»"},
        {37, {14, 30}, capture, {}, false, {}, {}, QSize(2560, 1440)},
        {39, {9, 20}, chat, "Документы в общей папке."},
        {41, {17, 30}, terminal, "df -h /home"},
        {43, {12, 12}, mail, "Invoice 77 is attached."},
        {45, {16, 45}, browser, "Quick brown fox jumps over the lazy dog"},
        {47, {10, 25}, editor, "Съешь же ещё этих мягких французских булок"},
        {49, {13, 40}, writer, "Протокол совещания от 8 ноября"},
        {51, {11, 5}, files, {}, false, {}, {{"Документы/План на год.docx", 58'000}}},
        {54, {9, 15}, std::nullopt, "Пункт 4.2 договора: порядок оплаты"},
        {56, {15, 55}, mail, "The office is closed on Wednesday."},
        {58, {10, 50}, browser, "https://example.com/tickets/998"},
        {60, {12, 0}, chat, "Первый текст в этой истории"},
    };
}

QByteArray addressOf(const QString& path) { return "file://" + QFile::encodeName(path).toPercentEncoding("/"); }

// Empty but as large as it says, because nobody looks into it. A negative size makes a folder.
bool make(const QString& path, qint64 size, const QDateTime& changed)
{
    if (size < 0)
        return QDir().mkpath(path);
    QFile file(path);
    return QDir().mkpath(QFileInfo(path).path()) && file.open(QIODevice::ReadWrite) && file.resize(size)
        && file.setFileTime(changed, QFileDevice::FileModificationTime);
}

// As the recorder would note it.
FileDetails detailsOf(const QString& path)
{
    const FileFacts facts = statFile(QFile::encodeName(path));
    if (facts.found != FileFacts::Found::Yes)
        return {addressOf(path), {}, {}, {}};
    return {addressOf(path), facts.isFolder, facts.isFolder ? std::nullopt : std::optional(facts.size), facts.modifiedMs};
}

} // namespace

int samplesByHand()
{
    return static_cast<int>(samples().size());
}

bool installPrograms(const QString& folder)
{
    struct Drawing {
        Program program;
        const char* colour;
        const char* lines; // white, on a rounded square of 48
    };
    const Drawing drawings[] = {
        {mail, "#2f6fd0", "M10 15h28v19H10zM10 16l14 11 14-11"},
        {browser, "#e0702a", "M24 10a14 14 0 1 0 .01 0M10 24h28M24 10c-8 8-8 20 0 28 8-8 8-20 0-28"},
        {files, "#3b9ad9", "M9 14h11l4 4h15v17H9z"},
        {terminal, "#33383d", "M12 16l8 8-8 8M24 33h12"},
        {editor, "#4a9a4f", "M14 11h20v26H14zM19 18h10M19 24h10M19 30h6"},
        {writer, "#1c5fa8", "M13 13h22M13 20h22M13 27h22M13 34h13"},
        {calc, "#1d8a4a", "M11 12h26v24H11zM11 20h26M11 28h26M20 12v24M29 12v24"},
        {capture, "#8a4fb5", "M11 18v-7h7M30 11h7v7M37 30v7h-7M18 37h-7v-7"},
    };
    const auto write = [&](const QString& name, const QByteArray& data) {
        QFile file(folder + u'/' + name);
        return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
    };
    bool isWritten = QDir().mkpath(folder);
    for (const Drawing& drawing : drawings) {
        const QString& id = drawing.program.id;
        isWritten = isWritten
            && write(id + ".svg", QByteArray(R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 48 48"><rect x="3" y="3" width="42" height="42" rx="9" fill=")")
                             + drawing.colour + R"("/><path fill="none" stroke="#ffffff" stroke-width="3" d=")" + drawing.lines + R"("/></svg>)")
            && write(id + ".desktop", "[Desktop Entry]\nType=Application\nName=" + drawing.program.name.toUtf8() + "\nIcon="
                             + QFile::encodeName(folder + u'/' + id + ".svg") + '\n');
    }
    return isWritten;
}

bool fillSample(HistoryStore& store, const QDateTime& now, int count, const QString& folder, const QStringList& added)
{
    struct Copy {
        NewEntry entry;
        bool pinned;
    };
    QList<Copy> copies;
    int minutesAgo = 1;
    for (const Sample& sample : samples()) {
        if (copies.size() == count)
            break;
        NewEntry entry;
        entry.program = sample.program;
        for (const SampleFile& file : sample.files) {
            const QString path = folder + u'/' + file.path;
            if (!make(path, file.size, QDateTime(now.date().addDays(-sample.daysAgo - 1), QTime(18, 20))))
                return false;
            entry.files << detailsOf(path);
        }
        entry.imageSize = sample.size;
        if (!sample.text.isEmpty())
            entry.formats << Format{"text/plain", sample.text.toUtf8()};
        if (!sample.html.isEmpty())
            entry.formats << Format{"text/html", sample.html};
        if (sample.size) {
            const QByteArray picture = drawnPicture(sample.picture, *sample.size);
            entry.formats << Format{"image/png", sample.isCutOff ? picture.first(60) : picture};
        }
        QDateTime moment(now.date().addDays(-sample.daysAgo), sample.time);
        if (moment > now)
            moment = now.addSecs(-60 * minutesAgo++);
        entry.copiedAtMs = moment.toMSecsSinceEpoch();
        copies << Copy{entry, sample.pinned};
    }
    for (const Sample& sample : samples()) {
        for (const SampleFile& file : sample.files) {
            const QString path = folder + u'/' + file.path;
            if (file.fate == Fate::Goes)
                QFile::remove(path);
            else if (file.fate == Fate::Changes && QFile::exists(path) && !make(path, file.size + 27'000, now.addSecs(-3'600)))
                return false;
        }
    }
    for (const QString& path : added) {
        NewEntry entry;
        entry.program = files;
        entry.files << detailsOf(QDir::cleanPath(QDir::current().absoluteFilePath(path)));
        entry.copiedAtMs = now.toMSecsSinceEpoch();
        copies << Copy{entry, false};
    }
    if (count > copies.size()) {
        test::Copies generator;
        const qint64 oldest = now.addDays(-61).toMSecsSinceEpoch();
        const qsizetype more = count - copies.size();
        for (qsizetype i = 0; i < more; ++i) {
            NewEntry entry = generator.next();
            entry.copiedAtMs = oldest - i * 600'000;
            copies << Copy{entry, false};
        }
    }
    // The position of an entry follows the order of saving.
    std::ranges::stable_sort(copies, {}, [](const Copy& copy) { return copy.entry.copiedAtMs; });
    for (const Copy& copy : copies) {
        const Result<qint64> id = store.add(copy.entry);
        if (!id || (copy.pinned && !store.setPinned(id.value(), true)))
            return false;
    }
    return true;
}

} // namespace clip::app
