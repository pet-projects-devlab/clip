#pragma once

#include <QDate>
#include <QString>
#include <QStringList>

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_tostring.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "history_fixture.hpp" // readable values of Clip's own types and of QString

template <>
struct Catch::StringMaker<QStringList> {
    static std::string convert(const QStringList& texts) { return "[" + texts.join(QStringLiteral(" | ")).toStdString() + "]"; }
};
