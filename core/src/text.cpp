#include "text.hpp"

#include <QUrl>

#include <algorithm>

namespace clip {

namespace {

constexpr qsizetype titleCharacters = 200;

bool isSpace(QChar character)
{
    return character.isSpace() || character.isNull();
}

} // namespace

QString firstCharacters(const QString& text, qsizetype count)
{
    if (text.size() <= count) // no text has more characters than code units
        return text;
    qsizetype end = 0;
    for (; count > 0 && end < text.size(); --count)
        end += text[end].isHighSurrogate() && end + 1 < text.size() && text[end + 1].isLowSurrogate() ? 2 : 1;
    return text.left(end);
}

QString folded(const QString& text)
{
    QString result = text.normalized(QString::NormalizationForm_C).toCaseFolded().normalized(QString::NormalizationForm_C);
    result.replace(QChar(u'ё'), QChar(u'е'));
    result.replace(QChar(u'\0'), QChar(u' '));
    return result;
}

QStringList searchWords(const QString& query)
{
    QStringList words;
    QString word;
    for (const QChar character : folded(query) + u' ') {
        if (!isSpace(character)) {
            word += character;
        } else if (!word.isEmpty()) {
            words << word;
            word.clear();
        }
    }
    words.removeDuplicates();
    return words;
}

QString titleOf(const QString& text)
{
    QString title;
    bool spaceBefore = false;
    for (const QChar character : text) {
        if (isSpace(character)) {
            spaceBefore = !title.isEmpty();
            continue;
        }
        if (title.size() > 2 * titleCharacters) // enough, even if every character takes two units
            break;
        if (spaceBefore)
            title += u' ';
        spaceBefore = false;
        title += character;
    }
    return firstCharacters(title, titleCharacters);
}

bool isWebAddress(const QString& text)
{
    const QString address = text.trimmed();
    const bool known = std::ranges::any_of(std::initializer_list<QLatin1StringView>{
                                               QLatin1StringView("http://"), QLatin1StringView("https://"), QLatin1StringView("ftp://")},
                                           [&](QLatin1StringView scheme) { return address.startsWith(scheme, Qt::CaseInsensitive); });
    if (!known || std::ranges::any_of(address, isSpace))
        return false;
    const QUrl url(address, QUrl::StrictMode);
    return url.isValid() && !url.host().isEmpty();
}

QString readableAddress(const QByteArray& uri)
{
    QByteArray address = uri;
    if (address.startsWith("file://"))
        address = address.mid(std::max<qsizetype>(address.indexOf('/', 7), 0));
    else if (address.startsWith("file:"))
        address = address.mid(5);
    return QString::fromUtf8(QByteArray::fromPercentEncoding(address));
}

QString fileName(const QString& readableAddress)
{
    QStringView address = readableAddress;
    while (address.size() > 1 && address.endsWith(u'/'))
        address.chop(1);
    const QStringView name = address.mid(address.lastIndexOf(u'/') + 1);
    return (name.isEmpty() ? address : name).toString();
}

} // namespace clip
