#include "clip/text_match.hpp"
#include "history_fixture.hpp"

using namespace clip;

namespace {

// The marked places in brackets.
QString marked(const QString& text, const QString& query)
{
    QString result;
    qsizetype done = 0;
    for (const Match& match : matches(text, query)) {
        result += text.mid(done, match.start - done) + u'[' + text.mid(match.start, match.length) + u']';
        done = match.start + match.length;
    }
    return result + text.mid(done);
}

} // namespace

TEST_CASE("Matches are marked in titles")
{
    CHECK(marked("Ёлка и ДОГОВОР", "елка дог") == u"[Ёлка] и [ДОГ]ОВОР");

    SECTION("separate marks")
    {
        const QString breve = QString::fromUtf8("Мои\u0306 чаи\u0306");
        CHECK(marked(breve, "мой") == QString::fromUtf8("[Мои\u0306] чаи\u0306"));
        // A mark is never cut from its letter.
        CHECK(marked(QString::fromUtf8("e\u0301te\u0301"), "té") == QString::fromUtf8("e\u0301[te\u0301]"));
        CHECK(marked(QString::fromUtf8("е\u0308лка"), "ёл") == QString::fromUtf8("[е\u0308л]ка"));
    }
    SECTION("overlapping and touching words")
    {
        CHECK(marked("договоров", "догов говор") == u"[договор]ов");
        CHECK(marked("ааа", "аа") == u"[ааа]");
        CHECK(marked("абв", "а б") == u"[аб]в");
    }
    SECTION("letters that change their length")
    {
        // U+0958 is searched as two characters; half of it is the whole letter.
        CHECK(marked(QString(u"x\u0958yz"), QString(u"\u0915")) == u"x[\u0958]yz");
        CHECK(marked(QString(u"x\u0958yz"), "yz") == u"x\u0958[yz]");
    }
    SECTION("characters outside the basic plane, right-to-left letters, zero characters")
    {
        CHECK(marked(QString::fromUtf8("😀 да 👨‍👩‍👧 да"), "да") == QString::fromUtf8("😀 [да] 👨‍👩‍👧 [да]"));
        CHECK(marked(QString::fromUtf8("x😀y"), QString::fromUtf8("😀")) == QString::fromUtf8("x[😀]y"));
        CHECK(marked(QString::fromUtf8("שלום עולם"), QString::fromUtf8("עולם")) == QString::fromUtf8("שלום [עולם]"));
        QString zero = "ab да";
        zero[1] = QChar(u'\0');
        CHECK(matches(zero, "да") == QList<Match>{{3, 2}});
    }
    SECTION("nothing to mark")
    {
        CHECK(matches("договор", "").isEmpty());
        CHECK(matches("договор", "  ").isEmpty());
        CHECK(matches("договор", "счёт").isEmpty());
        CHECK(matches("", "счёт").isEmpty());
    }
    SECTION("no more than a thousand")
    {
        const QString text = QString("да ").repeated(1'500);
        const QList<Match> found = matches(text, "да");
        REQUIRE(found.size() == 1'000);
        CHECK(found.last() == Match{999 * 3, 2});
    }
}
