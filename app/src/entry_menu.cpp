#include "entry_menu.hpp"

#include <QMenu>

namespace clip::app {

bool seemsFormatted(const EntrySummary& entry)
{
    // Without a title there is no plain text that could be copied alone.
    return (entry.type == EntryType::Text || entry.type == EntryType::Link) && entry.formatted && !entry.title.isEmpty();
}

QMenu* makeEntryMenu(const EntrySummary& entry, const EntryMenuFacts& facts, const Wording& wording, QWidget* parent,
                     const std::function<void(EntryAction)>& act)
{
    auto* menu = new QMenu(parent);
    menu->setObjectName(QStringLiteral("entryMenu"));
    menu->setAttribute(Qt::WA_DeleteOnClose);
    // The key is only named: as a shortcut it would work twice.
    const auto add = [&](EntryAction action, const char* name, const Text& meaning, const QString& key = {}) {
        QAction* line = menu->addAction(wording(meaning) + (key.isEmpty() ? QString() : u'\t' + key));
        line->setObjectName(QString::fromLatin1(name));
        QObject::connect(line, &QAction::triggered, menu, [act, action] { act(action); });
    };
    const bool isFiles = entry.type == EntryType::Files, isOne = entry.fileCount == 1;
    add(EntryAction::Copy, "copy", text::copy, facts.copyKey);
    if (facts.hasPlain)
        add(EntryAction::CopyPlain, "copyPlain", text::withoutFormatting, facts.plainKey);
    if (entry.type == EntryType::Image)
        add(EntryAction::SavePicture, "savePicture", text::saveAs);
    if (isFiles)
        add(EntryAction::CopyPaths, "copyPath", isOne ? text::copyPath : text::copyPaths);
    if (isFiles && (isOne || facts.isPreviewShown)) {
        add(EntryAction::Open, "openFile", text::open);
        add(EntryAction::ShowInFolder, "showFile", text::showInFolder);
    } else if (isFiles) {
        add(EntryAction::ChooseFile, "chooseFile", text::chooseFile); // else nobody sees which one is meant
    }
    menu->addSeparator();
    add(EntryAction::Pin, "pin", entry.pinned ? text::unpin : text::pin, QStringLiteral("Ctrl+P"));
    add(EntryAction::Delete, "delete", text::remove, QStringLiteral("Del"));
    menu->addSeparator();
    add(EntryAction::TurnPreview, "preview", facts.isPreviewShown ? text::hidePreview : text::showPreview, QStringLiteral("F9"));
    return menu;
}

} // namespace clip::app
