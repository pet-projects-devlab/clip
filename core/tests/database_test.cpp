#include "database.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace clip;

TEST_CASE("SQLite offers the trigram index")
{
    Database db(QStringLiteral(":memory:"), SQLITE_OPEN_READWRITE);
    db.exec("CREATE VIRTUAL TABLE words USING fts5(folded, tokenize='trigram case_sensitive 1')");
    db.run("INSERT INTO words(rowid, folded) VALUES (?, ?)", 7, QStringLiteral("порядок оплаты"));
    db.run("INSERT INTO words(rowid, folded) VALUES (?, ?)", 8, QStringLiteral("срок поставки"));

    Statement found = db.prepare("SELECT rowid FROM words WHERE words MATCH ?", QStringLiteral("\"ряд\""));
    REQUIRE(found.step());
    CHECK(found.integer(0) == 7);
    CHECK_FALSE(found.step());
}
