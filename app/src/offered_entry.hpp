#pragma once

#include <QMimeData>

#include <memory>

namespace clip::app {

// An entry on the clipboard. It tells when somebody asks for its data, before they go out. Who gets nothing does not count.
class OfferedEntry : public QMimeData {
    Q_OBJECT
public:
    explicit OfferedEntry(qint64 id) : m_id(id) {}
    qint64 id() const { return m_id; }

    // The one that Clip offers now; null if another program has the clipboard.
    static const OfferedEntry* current();
    // Puts one on the clipboard, also when Clip does not have the keyboard.
    static void offer(std::unique_ptr<QMimeData> entry);

signals:
    void asked(qint64 bytes, bool isForFiles) const;

protected:
    QVariant retrieveData(const QString& format, QMetaType type) const override;

private:
    const qint64 m_id;
};

} // namespace clip::app
