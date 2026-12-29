#include "help_text.hpp"
#include "printing.hpp"

#include <QFile>
#include <QRegularExpression>

using namespace clip::app;

namespace {

QString contentsOf(const QString& path)
{
    QFile file(path);
    REQUIRE(file.open(QIODevice::ReadOnly));
    return QString::fromUtf8(file.readAll());
}

QString builtIn(const char* name) { return contentsOf(QString(":/clip/help/%1.txt").arg(QString::fromLatin1(name))); }

// What has to be the same in both languages, one line for each block, part and group.
QStringList outline(const HelpText& help)
{
    const auto conditionOf = [](const HelpCondition& condition) {
        QStringList groups;
        for (const QStringList& group : condition)
            groups << group.join(u' ');
        return groups.join(" & ");
    };
    QStringList result;
    QString group;
    for (const HelpPart& part : help.parts) {
        if (part.group != group)
            result << "group";
        group = part.group;
        result << QString("part %1 [%2]").arg(part.id, conditionOf(part.condition));
        for (const HelpBlock& block : part.blocks) {
            QStringList marks;
            for (const HelpRun& run : block.runs) {
                switch (run.kind) {
                case HelpRun::Kind::Plain: break;
                case HelpRun::Kind::Name: marks << "name"; break;
                case HelpRun::Kind::Key: marks << "key " + run.text; break;
                case HelpRun::Kind::Link: marks << "link " + run.target; break;
                case HelpRun::Kind::Value: marks << "value " + run.target; break;
                }
            }
            result << QString("block %1 step %2 [%3] %4").arg(static_cast<int>(block.kind)).arg(block.step).arg(conditionOf(block.condition), marks.join(", "));
        }
    }
    return result;
}

// The first difference, or nothing.
QString difference(const HelpText& russian, const HelpText& english)
{
    const QStringList first = outline(russian), second = outline(english);
    for (qsizetype i = 0; i < std::max(first.size(), second.size()); ++i) {
        if (first.value(i) != second.value(i))
            return QString("%1: \"%2\" / \"%3\"").arg(i).arg(first.value(i), second.value(i));
    }
    return {};
}

// Every text of the program in one language, as a pattern in which %1 stands for anything.
QStringList textsOfProgram(Language language)
{
    static const QString literals = QStringLiteral(R"re(((?:u"(?:[^"\\]|\\.)*"\s*)+))re");
    static const QRegularExpression both("constexpr Text \\w+\\{\\s*" + literals + ",\\s*" + literals + "\\}");
    static const QRegularExpression piece(QStringLiteral(R"re(u"((?:[^"\\]|\\.)*)")re"));
    const QString source = contentsOf(QStringLiteral(CLIP_TEXTS));
    QStringList result;
    for (const auto& match : both.globalMatch(source)) {
        QString whole;
        for (const auto& part : piece.globalMatch(match.captured(language == Language::Russian ? 1 : 2)))
            whole += part.captured(1);
        result << whole;
    }
    CHECK(result.size() == source.count("constexpr Text "));
    return result;
}

QStringList unknownNames(const HelpText& help, Language language)
{
    static const QRegularExpression value(QStringLiteral("%\\d"));
    const QStringList known = textsOfProgram(language);
    const auto isKnown = [&](const QString& name) {
        return std::ranges::any_of(known, [&](const QString& text) {
            if (text == name)
                return true;
            QStringList pieces = text.split(value);
            if (pieces.size() == 1 || pieces.join(QString()).trimmed().isEmpty())
                return false;
            for (QString& each : pieces)
                each = QRegularExpression::escape(each);
            return QRegularExpression(QRegularExpression::anchoredPattern(pieces.join(".+"))).match(name).hasMatch();
        });
    };
    QStringList result;
    for (const HelpPart& part : help.parts) {
        for (const HelpBlock& block : part.blocks) {
            for (const HelpRun& run : block.runs) {
                if (run.kind == HelpRun::Kind::Name && !isKnown(run.text))
                    result << run.text;
            }
        }
    }
    return result;
}

} // namespace

TEST_CASE("Both languages have the same help")
{
    const HelpText russian = readHelp(builtIn("ru"), "ru.txt"), english = readHelp(builtIn("en"), "en.txt");
    CHECK(russian.faults == QStringList());
    CHECK(english.faults == QStringList());
    CHECK(russian.parts.size() == 15);
    CHECK(difference(russian, english) == QString());
    CHECK(builtInHelp(Language::Russian).parts.first().title == russian.parts.first().title);
    CHECK(builtInHelp(Language::English).parts.first().title == english.parts.first().title);

    // A line that only one of them has is noticed, whatever it is.
    for (const char* line : {"- `Del`: delete\n", "@leaves\n", "## Pin\n", "= Privacy\n"}) {
        QString shorter = builtIn("en");
        REQUIRE(shorter.contains(QString(line)));
        shorter.remove(shorter.indexOf(QString(line)), qstrlen(line));
        INFO(line);
        CHECK(difference(russian, readHelp(shorter, "en.txt")) != QString());
    }
}

TEST_CASE("Names are those of the program")
{
    CHECK(unknownNames(readHelp(builtIn("ru"), "ru.txt"), Language::Russian) == QStringList());
    CHECK(unknownNames(readHelp(builtIn("en"), "en.txt"), Language::English) == QStringList());

    QString renamed = builtIn("ru");
    renamed.replace("**Копировать**", "**Скопировать**");
    CHECK(unknownNames(readHelp(renamed, "ru.txt"), Language::Russian) == QStringList{"Скопировать"});
}

TEST_CASE("Faulty help text")
{
    const auto faultsOf = [](const QString& text) { return readHelp(text, "x.txt").faults; };
    const QString start = "= G\n# a | A\n";
    struct Case { const char* line; const char* fault; };
    for (const Case& c : {Case{"One **two", "x.txt:3: ** is not closed"}, Case{"One `two", "x.txt:3: ` is not closed"},
                          Case{"One [two](#a", "x.txt:3: [ is not closed"}, Case{"One [two] three", "x.txt:3: [ is not closed"},
                          Case{"One {quick", "x.txt:3: { is not closed"}, Case{"One {slow} two", "x.txt:3: unknown value \"slow\""},
                          Case{"One [two](#b)", "x.txt:3: no part \"b\""}, Case{"@plasma windows\nOne", "x.txt:3: unknown condition \"windows\""},
                          Case{"@\nOne", "x.txt:3: empty condition"}, Case{"@plasma &\nOne", "x.txt:3: empty condition"},
                          Case{"One\n@plasma", "x.txt:4: condition of nothing"}, Case{"@plasma\n@quick\nOne", "x.txt:3: condition of nothing"},
                          Case{"One\n# a | B\nTwo", "x.txt:4: part \"a\" is there twice"}, Case{"One\n# b\nTwo", "x.txt:4: part without a title"}}) {
        INFO(c.line);
        CHECK(faultsOf(start + QString::fromUtf8(c.line)) == QStringList{QString::fromUtf8(c.fault)});
    }
    CHECK(faultsOf(QString()) == QStringList{"x.txt:1: no part"});
    CHECK(faultsOf("One\n") == QStringList{"x.txt:1: text before the first part", "x.txt:1: no part"});
    CHECK(faultsOf("# a | A\nOne\n") == QStringList{"x.txt:1: part without a group"});

    // The line is shown as it is, and what an unknown condition was for is shown too.
    const HelpText faulty = readHelp(start + "- One **two `Esc`\n@windows\nThree", "x.txt");
    REQUIRE(faulty.parts.size() == 1);
    REQUIRE(faulty.parts[0].blocks.size() == 2);
    const HelpBlock& plain = faulty.parts[0].blocks[0];
    CHECK(plain.kind == HelpBlock::Kind::Item);
    REQUIRE(plain.runs.size() == 1);
    CHECK(plain.runs[0].kind == HelpRun::Kind::Plain);
    CHECK(plain.runs[0].text == u"One **two `Esc`");
    CHECK(faulty.parts[0].blocks[1].condition.isEmpty());

    // The line ends of Windows are nothing special.
    const QString whole = "= G\n# a | A\n@plasma x11 & quick\n1. One **two** `Esc` [three](#a) {quick}.\n! Four\n";
    CHECK(faultsOf(whole) == QStringList());
    CHECK(difference(readHelp(whole, "x.txt"), readHelp(QString(whole).replace("\n", "\r\n"), "x.txt")) == QString());
    CHECK(outline(readHelp(whole, "x.txt")) == QStringList{"group", "part a []", "block 3 step 1 [plasma x11 & quick] name, key Esc, link a, value quick", "block 4 step 0 [] "});
}

TEST_CASE("No address in the help")
{
    static const QRegularExpression address(QStringLiteral(R"(://|www\.|\S@\S|\b[a-z0-9-]+\.(?:com|org|net|io|dev|ru|by|de|eu|info)\b)"),
                                            QRegularExpression::CaseInsensitiveOption);
    for (const char* sample : {"https://clip", "www.clip", "me@clip.by", "see clip.org."})
        CHECK(QString(sample).contains(address));
    for (const char* name : {"ru", "en"}) {
        for (const HelpPart& part : readHelp(builtIn(name), name).parts) {
            for (const HelpBlock& block : part.blocks) {
                for (const HelpRun& run : block.runs)
                    CHECK_FALSE((run.text + run.target).contains(address));
            }
        }
    }
}
