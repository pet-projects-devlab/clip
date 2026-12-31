#include "help_text.hpp"
#include "printing.hpp"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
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

TEST_CASE("One address in the help")
{
    static const QRegularExpression address(QStringLiteral(R"(://|www\.|\S@\S|\b[a-z0-9-]+\.(?:com|org|net|io|dev|ru|by|de|eu|info)\b)"),
                                            QRegularExpression::CaseInsensitiveOption);
    for (const char* sample : {"https://clip", "www.clip", "me@clip.by", "see clip.org."})
        CHECK(QString(sample).contains(address));
    const QString issues = "https://github.com/pet-projects-devlab/clip/issues";
    for (const char* name : {"ru", "en"}) {
        INFO(name);
        QStringList found; // the part, if the address ends the line: a full stop would be copied with it
        for (const HelpPart& part : readHelp(builtIn(name), name).parts) {
            for (const HelpBlock& block : part.blocks) {
                for (const HelpRun& run : block.runs) {
                    QString rest = run.text + run.target;
                    if (&run == &block.runs.last() && rest.endsWith(' ' + issues)) {
                        found << part.id;
                        rest.chop(issues.size());
                    }
                    CHECK_FALSE(rest.contains(address));
                }
            }
        }
        CHECK(found == QStringList{"about"});
    }
}

namespace {

using Desktop = HelpDesktop;
using Enter = HelpFacts::Enter;

constexpr Language bothLanguages[] = {Language::Russian, Language::English};

HelpFacts factsOn(Desktop desktop)
{
    const bool isKnown = desktop != Desktop::Other;
    return {.desktop = desktop, .quick = isKnown ? "Ctrl+Alt+V" : "", .history = isKnown ? "Ctrl+Alt+H" : "",
            .enter = isKnown ? Enter::Pastes : Enter::CannotPaste, .hasHotkeys = isKnown, .maxCopy = "64 MB", .gnomeVersions = "1, 2 and 3", .version = "7.8.9"};
}

QString saidIn(const HelpBlock& block)
{
    QString result;
    for (const HelpRun& run : block.runs)
        result += run.text;
    return result;
}

QString saidIn(const QList<HelpPart>& parts, const QString& id = {})
{
    QStringList result;
    for (const HelpPart& part : parts) {
        if (!id.isEmpty() && part.id != id)
            continue;
        result << part.title;
        for (const HelpBlock& block : part.blocks)
            result << saidIn(block);
    }
    return result.join(u'\n');
}

// Every state of the program that the texts tell apart.
QList<HelpFacts> allFacts()
{
    QList<HelpFacts> result;
    for (const Desktop desktop : {Desktop::Plasma, Desktop::Gnome, Desktop::X11, Desktop::Other}) {
        for (const Enter enter : {Enter::Pastes, Enter::OnlyCopies, Enter::CannotPaste}) {
            for (int bits = 0; bits < 64; ++bits) {
                HelpFacts facts = factsOn(desktop);
                facts.enter = enter;
                facts.quick = bits & 1 ? "Win+1" : "";
                facts.history = bits & 2 ? "Win+2" : "";
                facts.plain = bits & 4 ? "Win+3" : "";
                facts.pause = bits & 8 ? "Win+4" : "";
                facts.hasHotkeys = bits & 16;
                facts.leavesFormatting = bits & 32;
                result << facts;
            }
        }
    }
    return result;
}

} // namespace

TEST_CASE("Texts for the desktop")
{
    struct Case { Desktop desktop; QStringList its; };
    // What stands only in the texts for this desktop.
    const Case cases[] = {{Desktop::Plasma, {"KDE подсказывает", "KDE knows"}},
                          {Desktop::Gnome, {"В GNOME меняйте", "On GNOME change", "Включить расширение", "Turn on the extension"}},
                          {Desktop::X11, {}},
                          {Desktop::Other, {"запись не поддерживается", "Recording is not supported"}}};
    for (const Language language : bothLanguages) {
        const HelpText& help = builtInHelp(language);
        for (const Case& present : cases) {
            HelpFacts facts = factsOn(present.desktop);
            facts.hasHotkeys = true; // so that nothing else decides
            const QList<HelpPart> parts = shownHelp(help, facts, false);
            const QString said = saidIn(parts);
            INFO(static_cast<int>(present.desktop) << " " << static_cast<int>(language));
            for (const Case& other : cases) {
                for (const QString& words : other.its) {
                    const bool isOfLanguage = saidIn(shownHelp(help, facts, true)).contains(words);
                    INFO(words.toStdString());
                    CHECK(said.contains(words) == (isOfLanguage && other.desktop == present.desktop));
                }
            }
            CHECK((indexOf(parts, "gnome") >= 0) == (present.desktop == Desktop::Gnome));
            for (const HelpPart& part : parts) {
                CHECK(part.desktops.isEmpty());
                for (const HelpBlock& block : part.blocks)
                    CHECK(block.desktops.isEmpty());
            }
        }
    }
}

TEST_CASE("Help is whole in every state")
{
    for (const Language language : bothLanguages) {
        const HelpText& help = builtInHelp(language);
        QMap<int, int> steps; // the number in the file of each step, by its line
        QSet<int> all, sometimesShown, sometimesHidden;
        for (const HelpPart& part : help.parts) {
            for (const HelpBlock& block : part.blocks) {
                all << block.line;
                steps[block.line] = block.step;
            }
        }
        QStringList wrong;
        for (const HelpFacts& facts : allFacts()) {
            for (const bool isForAll : {false, true}) {
                const QList<HelpPart> parts = shownHelp(help, facts, isForAll);
                QSet<int> shown;
                for (const HelpPart& part : parts) {
                    if (part.blocks.isEmpty())
                        wrong << part.id + " is empty";
                    for (qsizetype i = 0; i < part.blocks.size(); ++i) {
                        const HelpBlock& block = part.blocks[i];
                        const QString place = QString("%1, line %2").arg(part.id).arg(block.line);
                        shown << block.line;
                        if (block.kind == HelpBlock::Kind::Heading && (i + 1 == part.blocks.size() || part.blocks[i + 1].kind == HelpBlock::Kind::Heading))
                            wrong << place + ": nothing below the heading";
                        if (!isForAll && block.step != steps[block.line])
                            wrong << place + ": another number than in the file";
                        for (const HelpRun& run : block.runs) {
                            if (run.text.isEmpty() || run.kind == HelpRun::Kind::Value)
                                wrong << place + ": no value";
                            if (run.kind == HelpRun::Kind::Link && indexOf(parts, run.target) < 0)
                                wrong << place + ": link to a part that is not shown";
                        }
                    }
                }
                if (!isForAll) {
                    sometimesShown += shown;
                    sometimesHidden += all - shown;
                }
            }
        }
        wrong.removeDuplicates();
        CHECK(wrong == QStringList());
        CHECK(sometimesShown == all);
        for (const HelpPart& part : help.parts) {
            for (const HelpBlock& block : part.blocks) {
                INFO(part.id.toStdString() << ", line " << block.line);
                CHECK((block.condition.isEmpty() || sometimesHidden.contains(block.line)));
            }
        }
    }
}

TEST_CASE("Combinations in the help")
{
    for (const Language language : bothLanguages) {
        const HelpText& help = builtInHelp(language);
        HelpFacts facts = factsOn(Desktop::Plasma);
        const QString before = saidIn(shownHelp(help, facts, false));
        CHECK(before.contains("Ctrl+Alt+V"));
        // Names that would be marks in the files too.
        for (const QString keys : {"Win+B", "Win+`", "Win+[", "Win+*", "Win+{", "Win+%1"}) {
            facts.quick = keys;
            const QList<HelpPart> parts = shownHelp(help, facts, false);
            CHECK(saidIn(parts) == QString(before).replace("Ctrl+Alt+V", keys));
            const HelpBlock& first = parts[indexOf(parts, "paste")].blocks[1];
            CHECK(std::ranges::count(first.runs, HelpRun{.kind = HelpRun::Kind::Key, .text = keys}) == 1);
        }
        facts.quick.clear();
        const QList<HelpPart> without = shownHelp(help, facts, false);
        CHECK_FALSE(saidIn(without).contains("Ctrl+Alt+V"));
        const HelpBlock& first = without[indexOf(without, "paste")].blocks[1];
        CHECK(first.step == 1);
        CHECK(std::ranges::any_of(first.runs, [](const HelpRun& run) { return run.kind == HelpRun::Kind::Link && run.target == u"keys"; }));
        CHECK(saidIn(without, "keys").contains(Wording(language)(text::hotkeysPage)));
    }
}

TEST_CASE("Enter in the help")
{
    const HelpText& help = builtInHelp(Language::English);
    struct Case { Enter enter; bool leaves; QStringList says; QStringList never; };
    const QString pastes = "Enter: paste", copies = "Enter: copy", plainShift = "Shift+Enter: the same without formatting",
                  plainEnter = "Shift+Enter: the same with formatting", chosen = "Only copy is chosen", cannot = "Clip cannot paste by itself now", reasons = "The usual reasons";
    for (const Case& c : {Case{Enter::Pastes, false, {pastes, plainShift, reasons}, {copies, plainEnter, chosen, cannot}},
                          Case{Enter::Pastes, true, {pastes, plainEnter, reasons}, {copies, plainShift, chosen, cannot}},
                          Case{Enter::OnlyCopies, false, {copies, plainShift, chosen}, {pastes, plainEnter, reasons, cannot}},
                          Case{Enter::OnlyCopies, true, {copies, plainEnter, chosen}, {pastes, plainShift, reasons, cannot}},
                          Case{Enter::CannotPaste, false, {copies, plainShift, cannot}, {pastes, plainEnter, reasons, chosen}}}) {
        HelpFacts facts = factsOn(Desktop::Plasma);
        facts.enter = c.enter;
        facts.leavesFormatting = c.leaves;
        facts.plain = "Win+3";
        const QString said = saidIn(shownHelp(help, facts, false));
        INFO(static_cast<int>(c.enter) << " " << c.leaves);
        for (const QString& words : c.says)
            CHECK(said.contains(words));
        for (const QString& words : c.never)
            CHECK_FALSE(said.contains(words));
        CHECK(said.contains("Win+3") == (c.enter != Enter::CannotPaste)); // the choice is only about Enter
    }
}

TEST_CASE("No hotkeys possible")
{
    for (const Language language : bothLanguages) {
        const QString page = Wording(language)(text::hotkeysPage);
        for (const Desktop desktop : {Desktop::Gnome, Desktop::Other}) {
            HelpFacts facts = factsOn(desktop);
            facts.quick = facts.history = QString();
            facts.hasHotkeys = false;
            facts.enter = Enter::CannotPaste;
            const QList<HelpPart> parts = shownHelp(builtInHelp(language), facts, false);
            CHECK_FALSE(saidIn(parts).contains(page));
            CHECK(saidIn(parts, "keys").contains("clip --quick"));
            const HelpPart& keys = parts[indexOf(parts, "keys")];
            CHECK(std::ranges::any_of(keys.blocks, [](const HelpBlock& block) {
                return std::ranges::any_of(block.runs, [](const HelpRun& run) { return run.target == u"gnome"; });
            }) == (desktop == Desktop::Gnome));
        }
    }
}

TEST_CASE("Values from the program")
{
    const QString source = contentsOf(QStringLiteral(CLIP_METADATA));
    const QJsonArray versions = QJsonDocument::fromJson(source.toUtf8()).object().value("shell-version").toArray();
    REQUIRE(versions.size() >= 2);
    for (const Language language : bothLanguages) {
        const Wording wording(language);
        QString listed = versions.first().toString();
        for (qsizetype i = 1; i < versions.size(); ++i)
            listed += (i + 1 < versions.size() ? ", " : language == Language::Russian ? " и " : " and ") + versions[i].toString();
        CHECK(gnomeVersions(wording) == listed);

        HelpFacts facts = factsOn(Desktop::Gnome);
        facts.maxCopy = "5 MB";
        const QList<HelpPart> parts = shownHelp(builtInHelp(language), facts, false);
        CHECK(saidIn(parts, "not-recorded").contains("5 MB"));
        CHECK(saidIn(parts, "gnome").contains("GNOME 1, 2 and 3."));
        CHECK(saidIn(parts, "about").contains("Clip 7.8.9"));
    }
}

TEST_CASE("Limits that nobody may miss")
{
    struct Case { const char* part; const char* russian; const char* english; bool isWarning; };
    for (const Case& c : {Case{"passwords", "попадёт в историю", "gets into the history", true}, Case{"storage", "История не зашифрована", "The history is not encrypted", true},
                          Case{"gnome", "Без него в GNOME ничего не записывается", "Without it nothing is recorded on GNOME", false}}) {
        for (const Language language : bothLanguages) {
            const QList<HelpPart> parts = shownHelp(builtInHelp(language), factsOn(Desktop::Gnome), false);
            const HelpPart& part = parts[indexOf(parts, c.part)];
            const QString words = language == Language::Russian ? c.russian : c.english;
            const auto block = std::ranges::find_if(part.blocks, [&](const HelpBlock& each) { return saidIn(each).contains(words); });
            INFO(words.toStdString());
            REQUIRE(block != part.blocks.end());
            CHECK((block->kind == HelpBlock::Kind::Warning) == c.isWarning);
        }
    }
}

TEST_CASE("Desktops named in the help")
{
    const HelpText help = readHelp("= G\n# a | A\n@plasma x11 & quick\n- One\n@pastes gnome\n## Two\n@gnome\nThree\n@no-quick & gnome\nFour\n@gnome\n# b | B\nFive\n", "x.txt");
    REQUIRE(help.faults == QStringList());
    HelpFacts facts = factsOn(Desktop::Plasma);
    QList<HelpPart> parts = shownHelp(help, facts, true);
    REQUIRE(parts.size() == 2);
    REQUIRE(parts[0].blocks.size() == 3);
    CHECK(parts[0].desktops.isEmpty());
    CHECK(parts[0].blocks[0].desktops == QList{Desktop::Plasma, Desktop::X11});
    CHECK(parts[0].blocks[1].desktops.isEmpty()); // it is for everybody who can paste
    CHECK(parts[0].blocks[2].desktops == QList{Desktop::Gnome});
    CHECK(parts[1].desktops == QList{Desktop::Gnome});
    CHECK(parts[1].blocks[0].desktops.isEmpty()); // its part says it
    facts.enter = Enter::OnlyCopies;
    CHECK(shownHelp(help, facts, true)[0].blocks[1].desktops == QList{Desktop::Gnome});
    parts = shownHelp(help, facts, false);
    REQUIRE(parts.size() == 1);
    CHECK(parts[0].blocks.size() == 1); // what is below a hidden heading is hidden too
}
