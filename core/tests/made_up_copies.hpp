#pragma once

#include "clip/history_store.hpp"

#include <QRandomGenerator>
#include <QStringList>

namespace clip::test {

// Made-up copies, the same in every run.
class Copies {
public:
    Copies()
    {
        for (int i = 0; i < 20'000; ++i)
            m_words << (i % 3 < 2 ? word(u"бвгдзклмнпрст", u"аеиоу", u"йныхм") : word(u"bcdfgklmnprst", u"aeiou", u"nrst"));
    }

    // Of 100 copies 95 are texts, 3 file lists and 2 pictures.
    NewEntry next()
    {
        const int number = m_number++;
        NewEntry copy;
        copy.copiedAtMs = 1'700'000'000'000 + number * 60'000LL;
        copy.program = Program{QStringLiteral("program%1").arg(number % 20), QStringLiteral("Program %1").arg(number % 20)};
        if (number % 100 < 95) {
            copy.formats = {{"text/plain", text(length()).toUtf8()}};
        } else if (number % 100 < 98) {
            for (int i = 0; i <= number % 5; ++i)
                copy.files << FileDetails{"file:///home/u/" + (randomWord() + u'/' + randomWord()).toUtf8().toPercentEncoding("/")
                                              + ".txt", false, 1'000, 1};
        } else {
            QByteArray picture(50'000, Qt::Uninitialized);
            m_random.generate(picture.begin(), picture.end());
            copy.formats = {{"image/png", picture}};
            copy.imageSize = QSize(640, 480);
        }
        return copy;
    }

    QString text(int characters)
    {
        QString result;
        while (result.size() < characters)
            result += randomWord() + u' ';
        return result.left(characters);
    }

    const QStringList& words() const { return m_words; }

private:
    QString word(QStringView consonants, QStringView vowels, QStringView endings)
    {
        const auto any = [&](QStringView letters) { return letters[m_random.bounded(letters.size())]; };
        QString result;
        for (int syllable = m_random.bounded(1, 5); syllable > 0; --syllable) {
            result += any(consonants);
            result += any(vowels);
        }
        return result + any(endings);
    }

    // Some words are much more frequent than others, as in real texts.
    const QString& randomWord()
    {
        const double x = m_random.generateDouble();
        return m_words[static_cast<qsizetype>(x * x * x * static_cast<double>(m_words.size()))];
    }

    int length()
    {
        const int kind = m_random.bounded(1'000);
        if (kind < 800)
            return m_random.bounded(20, 220);
        if (kind < 970)
            return m_random.bounded(200, 2'200);
        if (kind < 998)
            return m_random.bounded(2'000, 22'000);
        return 100'000;
    }

    QRandomGenerator m_random{20261227};
    QStringList m_words;
    int m_number = 0;
};

} // namespace clip::test
