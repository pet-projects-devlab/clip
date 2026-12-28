#pragma once

#include <QMimeData>

namespace clip::app {

// An entry on the clipboard. It tells when somebody asks for its data, before they go out.
class OfferedEntry : public QMimeData {
    Q_OBJECT
public:
    explicit OfferedEntry(qint64 id) : m_id(id) {}
    qint64 id() const { return m_id; }

    // The one that Clip offers now; null if another program has the clipboard.
    static const OfferedEntry* current();

signals:
    void asked(qint64 bytes) const;

protected:
    QVariant retrieveData(const QString& format, QMetaType type) const override;

private:
    const qint64 m_id;
};

} // namespace clip::app
