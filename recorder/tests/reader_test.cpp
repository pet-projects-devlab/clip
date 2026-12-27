#include "reader_fixture.hpp"

using namespace clip;
using namespace clip::handover;
using namespace clip::recorder;
using namespace clip::test;

namespace {

// A clipboard that answers as the test wants it.
class MadeClipboard : public ClipboardSource {
public:
    struct Answer {
        QByteArray name;
        QByteArray data;
        Outcome outcome = Outcome::Complete;
    };

    void copy(const QList<Answer>& answers, const Change& change = {})
    {
        content = answers;
        reportChange(change);
    }

    Offer offer() override
    {
        QList<QByteArray> names;
        for (const Answer& answer : std::as_const(content))
            names << answer.name;
        return {offerOutcome, names};
    }
    Content read(const QByteArray& name, qint64 maxBytes, QDeadlineTimer) override
    {
        requests << name;
        const auto answer = std::ranges::find(content, name, &Answer::name);
        REQUIRE(answer != content.end());
        const Content result = answer->data.size() > maxBytes ? Content{Outcome::TooLarge, {}} : Content{answer->outcome, answer->data};
        if (whileReading)
            std::exchange(whileReading, {})();
        return result;
    }

    QList<Answer> content;
    Outcome offerOutcome = Outcome::Complete;
    QByteArrayList requests;
    std::function<void()> whileReading;
};

class MadeReading : public ReadingNotes {
public:
    MadeClipboard clipboard;
    Reader reader{clipboard, *this};
};

} // namespace

TEST_CASE("One plain text is taken")
{
    MadeReading reading;
    reading.clipboard.copy({{"text/plain", "\xc4\xee\xe3\xee\xe2\xee\xf0"}, {"TEXT/plain;charset=UTF-8", "Договор"}, {"UTF8_STRING", "Договор"}});
    CHECK(reading.clipboard.requests == QByteArrayList{"TEXT/plain;charset=UTF-8"});
    CHECK((reading.newest().formats == QList<Format>{{"TEXT/plain;charset=UTF-8", "Договор"}}));

    // Without that name the one without encoding, and only then others.
    reading.clipboard.copy({{"text/plain;charset=windows-1251", "\xe0"}, {"text/plain", "а"}});
    CHECK(names(reading.newest().formats) == QByteArrayList{"text/plain"});
    reading.clipboard.copy({{"text/plain;charset=windows-1251", "\xe0"}, {"text/plain;format=flowed", "б"}});
    CHECK(names(reading.newest().formats) == QByteArrayList{"text/plain;format=flowed"});
}
