#include "entry_copy.hpp"
#include "helpers.hpp"
#include "service_fixture.hpp"

#include <QApplication>
#include <QClipboard>

using namespace clip;
using namespace clip::app;
using namespace clip::test;

namespace {

class CopyTest {
public:
    CopyTest()
    {
        prepare(file, [this](HistoryStore& store) { id = valueOf(store.add(formattedCopy("wanted", "<b>wanted</b>"))); });
        service = std::make_unique<HistoryService>(file.path());
        openService(*service);
        QApplication::clipboard()->setText("before");
    }
    void copy()
    {
        copyEntry(*service, id, Form::Whole, &context, [this](const CopyOutcome& outcome) { outcomes << outcome; }, desktop);
    }
    [[nodiscard]] bool isTold(CopyOutcome::Result result)
    {
        return eventually([&] { return !outcomes.isEmpty(); }) && outcomes.size() == 1 && outcomes.first().result == result;
    }

    HistoryFile file;
    std::unique_ptr<HistoryService> service;
    qint64 id = 0;
    Desktop desktop;
    QList<CopyOutcome> outcomes;
    QObject context;
};

} // namespace

TEST_CASE("Copy is told when the desktop has answered")
{
    CopyTest test;
    std::function<void()> answer;
    test.desktop.ask = [&](std::function<void()> answered) { answer = std::move(answered); return true; };
    SECTION("the clipboard is still Clip's")
    {
        test.copy();
        REQUIRE(eventually([&] { return static_cast<bool>(answer); }));
        CHECK(test.outcomes.isEmpty());
        answer();
        CHECK(test.isTold(CopyOutcome::Result::Copied));
        CHECK(test.outcomes.first().entry.id == test.id);
        CHECK(pasted().value("text/html") == "<b>wanted</b>");
        answer(); // means nothing any more
        CHECK(test.outcomes.size() == 1);
    }
    SECTION("somebody else has copied before the answer")
    {
        test.copy();
        REQUIRE(eventually([&] { return static_cast<bool>(answer); }));
        const OtherCopy other("other");
        REQUIRE(eventually([] { return QApplication::clipboard()->text() == u"other"; }));
        answer();
        CHECK(test.isTold(CopyOutcome::Result::Refused));
        CHECK(copyFailure(test.outcomes.first(), Wording(Language::Russian)) == u"Не удалось скопировать: рабочий стол не принял запись");
        CHECK(QApplication::clipboard()->text() == u"other");
    }
    SECTION("the desktop does not answer")
    {
        test.desktop.limitMs = 200;
        test.copy();
        CHECK(test.isTold(CopyOutcome::Result::Refused));
        answer(); // too late
        CHECK(test.outcomes.size() == 1);
    }
    SECTION("the desktop cannot be asked")
    {
        test.desktop.ask = [](const std::function<void()>&) { return false; };
        test.copy();
        CHECK(test.isTold(CopyOutcome::Result::Refused));
    }
    SECTION("who wanted it has gone")
    {
        auto context = std::make_unique<QObject>();
        copyEntry(*test.service, test.id, Form::Whole, context.get(), [&](const CopyOutcome& outcome) { test.outcomes << outcome; }, test.desktop);
        REQUIRE(eventually([&] { return static_cast<bool>(answer); }));
        context.reset();
        answer();
        QTest::qWait(50);
        CHECK(test.outcomes.isEmpty());
    }
}
