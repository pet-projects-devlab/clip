#include "help_text.hpp"

#include <QFile>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <optional>

namespace clip::app {

namespace {

const QSet<QString> knownWords{
    QStringLiteral("plasma"), QStringLiteral("gnome"), QStringLiteral("x11"), QStringLiteral("other"),
    QStringLiteral("quick"), QStringLiteral("history"), QStringLiteral("plain"), QStringLiteral("pause"),
    QStringLiteral("no-quick"), QStringLiteral("no-history"), QStringLiteral("no-plain"), QStringLiteral("no-pause"),
    QStringLiteral("hotkeys"), QStringLiteral("no-hotkeys"),
    QStringLiteral("pastes"), QStringLiteral("copies"), QStringLiteral("chosen"), QStringLiteral("cannot"),
    QStringLiteral("keeps"), QStringLiteral("leaves")};
const QSet<QString> knownValues{
    QStringLiteral("quick"), QStringLiteral("history"), QStringLiteral("plain"), QStringLiteral("pause"),
    QStringLiteral("max-copy"), QStringLiteral("gnome-versions"), QStringLiteral("version")};

class Reader {
public:
    explicit Reader(const QString& name) : m_name(name) {}

    HelpText read(const QString& text)
    {
        for (const QString& line : text.split(u'\n')) {
            ++m_line;
            readLine(line.trimmed());
        }
        if (m_condition)
            fault(m_conditionLine, QStringLiteral("condition of nothing"));
        checkLinks();
        if (m_help.parts.isEmpty())
            fault(1, QStringLiteral("no part"));
        return m_help;
    }

private:
    void fault(int line, const QString& what) { m_help.faults << QStringLiteral("%1:%2: %3").arg(m_name, QString::number(line), what); }

    void readLine(const QString& line)
    {
        if (line.isEmpty() || line.startsWith(u'%'))
            return;
        if (line.startsWith(u'@')) {
            readCondition(line.sliced(1));
        } else if (line.startsWith(QStringLiteral("= "))) {
            if (m_condition)
                fault(m_conditionLine, QStringLiteral("condition of nothing"));
            m_condition.reset();
            m_group = line.sliced(2).trimmed();
        } else if (line.startsWith(QStringLiteral("# "))) {
            readTitle(line.sliced(2));
        } else {
            readBlock(line);
        }
    }

    void readCondition(const QString& words)
    {
        if (m_condition)
            fault(m_conditionLine, QStringLiteral("condition of nothing"));
        m_condition.reset();
        HelpCondition condition;
        for (const QString& group : words.split(u'&')) {
            condition << group.split(u' ', Qt::SkipEmptyParts);
            if (condition.last().isEmpty()) {
                fault(m_line, QStringLiteral("empty condition"));
                return;
            }
            for (const QString& word : std::as_const(condition.last())) {
                if (!knownWords.contains(word)) {
                    fault(m_line, QStringLiteral("unknown condition \"%1\"").arg(word));
                    return;
                }
            }
        }
        m_condition = condition;
        m_conditionLine = m_line;
    }

    HelpCondition takeCondition()
    {
        const HelpCondition condition = m_condition.value_or(HelpCondition());
        m_condition.reset();
        return condition;
    }

    void readTitle(const QString& line)
    {
        if (m_group.isEmpty())
            fault(m_line, QStringLiteral("part without a group"));
        const qsizetype bar = line.indexOf(QStringLiteral(" | "));
        HelpPart part{.id = line.first(std::max<qsizetype>(bar, 0)).trimmed(), .title = line.sliced(bar < 0 ? 0 : bar + 3).trimmed(), .group = m_group};
        if (part.id.isEmpty())
            fault(m_line, QStringLiteral("part without a title"));
        else if (indexOf(m_help.parts, part.id) >= 0)
            fault(m_line, QStringLiteral("part \"%1\" is there twice").arg(part.id));
        part.condition = takeCondition();
        m_help.parts << part;
    }

    void readBlock(const QString& line)
    {
        static const QRegularExpression step(QStringLiteral("^(\\d+)\\. "));
        if (m_help.parts.isEmpty()) {
            fault(m_line, QStringLiteral("text before the first part"));
            m_condition.reset();
            return;
        }
        using Kind = HelpBlock::Kind;
        HelpBlock block{.condition = takeCondition(), .line = m_line};
        qsizetype mark = 2;
        if (line.startsWith(QStringLiteral("## "))) {
            block.kind = Kind::Heading;
            mark = 3;
        } else if (line.startsWith(QStringLiteral("- "))) {
            block.kind = Kind::Item;
        } else if (line.startsWith(QStringLiteral("! "))) {
            block.kind = Kind::Warning;
        } else if (const auto number = step.match(line); number.hasMatch()) {
            block.kind = Kind::Step;
            block.step = number.captured(1).toInt();
            mark = number.capturedLength();
        } else {
            mark = 0;
        }
        block.runs = readRuns(line.sliced(mark).trimmed());
        m_help.parts.last().blocks << block;
    }

    QList<HelpRun> readRuns(const QString& text)
    {
        using Kind = HelpRun::Kind;
        struct Mark { QString begin, end; Kind kind; };
        static const Mark marks[] = {{QStringLiteral("**"), QStringLiteral("**"), Kind::Name},
                                     {QStringLiteral("`"), QStringLiteral("`"), Kind::Key},
                                     {QStringLiteral("["), QStringLiteral(")"), Kind::Link},
                                     {QStringLiteral("{"), QStringLiteral("}"), Kind::Value}};
        const QList<HelpRun> asItIs{{.text = text}};
        QList<HelpRun> runs;
        qsizetype plain = 0; // where the text without marks begins
        for (qsizetype at = 0; at < text.size();) {
            const auto* mark = std::ranges::find_if(marks, [&](const Mark& each) { return QStringView(text).sliced(at).startsWith(each.begin); });
            if (mark == std::end(marks)) {
                ++at;
                continue;
            }
            const qsizetype begin = at + mark->begin.size(), end = text.indexOf(mark->end, begin);
            const QString inside = end < 0 ? QString() : text.sliced(begin, end - begin);
            const qsizetype target = mark->kind == Kind::Link ? inside.indexOf(QStringLiteral("](#")) : 0;
            if (inside.isEmpty() || target < 0) {
                fault(m_line, mark->begin + QStringLiteral(" is not closed"));
                return asItIs;
            }
            if (at > plain)
                runs << HelpRun{.text = text.sliced(plain, at - plain)};
            if (mark->kind == Kind::Link) {
                runs << HelpRun{.kind = Kind::Link, .text = inside.first(target), .target = inside.sliced(target + 3)};
            } else if (mark->kind == Kind::Value) {
                if (!knownValues.contains(inside)) {
                    fault(m_line, QStringLiteral("unknown value \"%1\"").arg(inside));
                    return asItIs;
                }
                runs << HelpRun{.kind = Kind::Value, .target = inside};
            } else {
                runs << HelpRun{.kind = mark->kind, .text = inside};
            }
            at = plain = end + mark->end.size();
        }
        if (plain < text.size())
            runs << HelpRun{.text = text.sliced(plain)};
        return runs;
    }

    void checkLinks()
    {
        for (HelpPart& part : m_help.parts) {
            for (HelpBlock& block : part.blocks) {
                for (HelpRun& run : block.runs) {
                    if (run.kind != HelpRun::Kind::Link || indexOf(m_help.parts, run.target) >= 0)
                        continue;
                    fault(block.line, QStringLiteral("no part \"%1\"").arg(run.target));
                    run = {.text = run.text};
                }
            }
        }
    }

    const QString m_name;
    HelpText m_help;
    int m_line = 0;
    QString m_group;
    std::optional<HelpCondition> m_condition; // for what comes next
    int m_conditionLine = 0;
};

HelpText readBuiltIn(const QString& name)
{
    QFile file(QStringLiteral(":/clip/help/") + name);
    return readHelp(file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString(), name);
}

} // namespace

qsizetype indexOf(const QList<HelpPart>& parts, const QString& id)
{
    const auto part = std::ranges::find(parts, id, &HelpPart::id);
    return part == parts.end() ? -1 : part - parts.begin();
}

HelpText readHelp(const QString& text, const QString& name) { return Reader(name).read(text); }

const HelpText& builtInHelp(Language language)
{
    static const HelpText russian = readBuiltIn(QStringLiteral("ru.txt")), english = readBuiltIn(QStringLiteral("en.txt"));
    return language == Language::Russian ? russian : english;
}

} // namespace clip::app
