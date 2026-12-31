#pragma once

namespace clip::app {

// One text in both languages. There is no way to leave one out.
struct Text {
    consteval Text(const char16_t* russian, const char16_t* english) : russian(russian), english(english) {}
    const char16_t* russian;
    const char16_t* english;
};

// A counted thing: "1 запись, 3 записи, 5 записей", "1 entry, 3 entries".
struct Counted {
    consteval Counted(const char16_t* one, const char16_t* few, const char16_t* many, const char16_t* englishOne,
                      const char16_t* englishMany)
        : one(one), few(few), many(many), englishOne(englishOne), englishMany(englishMany) {}
    const char16_t *one, *few, *many, *englishOne, *englishMany;
};

// Everything the window says. %1 and %2 stand for values.
namespace text {

inline constexpr Text searchHistory{u"Поиск по истории", u"Search history"};
inline constexpr Text clearSearch{u"Очистить поиск", u"Clear search"};
inline constexpr Text quickTitle{u"Clip, быстрая вставка", u"Clip, quick paste"};
inline constexpr Text hotkeysReady{u"Готово: %1 — быстрая вставка, %2 — вся история", u"Ready: %1 is quick paste, %2 the whole history"};
inline constexpr Text quickReady{u"Готово: %1 — быстрая вставка", u"Ready: %1 is quick paste"};
inline constexpr Text historyReady{u"Готово: %1 — вся история", u"Ready: %1 is the whole history"};
inline constexpr Text plainOnGnome{u"GNOME не даёт вставлять без оформления одной клавишей. Откройте Clip и нажмите Shift+Enter.",
                                   u"GNOME does not allow pasting without formatting by one key. Open Clip and press Shift+Enter."};
inline constexpr Text plainByEnterOnGnome{u"GNOME не даёт вставлять без оформления одной клавишей. Откройте Clip и нажмите Enter.",
                                          u"GNOME does not allow pasting without formatting by one key. Open Clip and press Enter."};
inline constexpr Text extensionOlder{
    u"Clip обновлён. Горячие клавиши и вставка заработают после следующего входа в систему. Запись продолжается.",
    u"Clip was updated. Hotkeys and pasting will work after the next login. Recording goes on."};
inline constexpr Text hotkeyTaken{u"Сочетание %1 («%2») занято другой программой.", u"%1 (“%2”) is taken by another program."};
inline constexpr Text hotkeyTakenBy{u"Сочетание %1 («%2») занято программой «%3».", u"%1 (“%2”) is taken by “%3”."};
inline constexpr Text hotkeyTakenByClip{u"Сочетание %1 («%2») занято: в Clip это «%3».", u"%1 (“%2”) is taken: in Clip it is “%3”."};
inline constexpr Text chooseAnother{u"Выбрать другое", u"Choose another"};
inline constexpr Text hotkeyNotSet{u"Не задано", u"Not set"};
inline constexpr Text hotkeyPress{u"Нажмите сочетание…", u"Press the keys…"};
inline constexpr Text hotkeyNeedsModifier{u"Добавьте Win или Ctrl+Alt: без них клавиша нужна программам.",
                                          u"Add Win or Ctrl+Alt: programs need the key without them."};
inline constexpr Text hotkeyUsedByPrograms{u"%1 используют сами программы. Добавьте Win.", u"Programs use %1 themselves. Add Win."};
inline constexpr Text hotkeySwitchesLayout{u"Сочетание с %1 может переключить раскладку. Выберите другое.",
                                           u"A combination with %1 can switch the keyboard layout. Choose another one."};
inline constexpr Text hotkeyOpensConsole{u"%1 открывает текстовую консоль. Выберите другое.", u"%1 opens a text console. Choose another one."};
inline constexpr Text hotkeyWrongKey{u"Подойдёт буква, цифра, знак или F1–F12, а с Win ещё Ins, Del, Home, End, PgUp и PgDown.",
                                    u"A letter, a digit, a sign or F1 to F12 will do, with Win also Ins, Del, Home, End, PgUp and PgDown."};
inline constexpr Text hotkeyShiftNeedsLetter{u"С Win+Shift подойдёт буква, F1–F12, Ins, Del, Home, End, PgUp или PgDown.",
                                            u"With Win+Shift a letter, F1 to F12, Ins, Del, Home, End, PgUp or PgDown will do."};
inline constexpr Text hotkeyNeedsWin{u"%1 подойдёт с Win, Win+Shift, Win+Ctrl или Win+Alt.", u"%1 will do with Win, Win+Shift, Win+Ctrl or Win+Alt."};
inline constexpr Text hotkeyOnNumberPad{u"Клавиши цифрового блока не подойдут.", u"Keys of the number pad will not do."};
inline constexpr Text hotkeysPage{u"Горячие клавиши", u"Hotkeys"};
inline constexpr Text hotkeysPageHint{u"Эти сочетания работают в любой программе.", u"These combinations work in every program."};
inline constexpr Text hotkeysGroup{u"Во всех программах", u"In every program"};
inline constexpr Text quickPasteHint{u"Небольшое окно с последними записями", u"A small window with the latest entries"};
inline constexpr Text openWholeHistory{u"Открыть всю историю", u"Open the whole history"};
inline constexpr Text hotkeyOfProgram{u"%1 уже занято: %2, «%3».", u"%1 is taken: %2, “%3”."};
inline constexpr Text hotkeyOfOther{u"%1 уже занято другой программой или системой.", u"%1 is taken by another program or the system."};
inline constexpr Text hotkeyOfClip{u"%1 уже занято: в Clip это «%2».", u"%1 is taken: in Clip it is “%2”."};
inline constexpr Text hotkeyFailed{u"Задать %1 не удалось. Осталось прежнее сочетание.", u"%1 could not be set. The combination of before stays."};
inline constexpr Text hotkeyNotRemoved{u"Убрать сочетание не удалось. Осталось прежнее.", u"The combination could not be removed. It stays as it was."};
inline constexpr Text hotkeyTakenNow{u"%1 сейчас не работает: занято другой программой.", u"%1 does not work now: another program has it."};
inline constexpr Text hotkeyTakenNowBy{u"%1 сейчас не работает: занято программой «%2».", u"%1 does not work now: “%2” has it."};
inline constexpr Text hotkeyShared{u"%1 есть и у программы «%2». Сработает только одно из двух.", u"“%2” has %1 too. Only one of the two will act."};
inline constexpr Text hotkeyToDefault{u"Вернуть %1", u"Back to %1"};
inline constexpr Text hotkeyToNone{u"Вернуть «не задано»", u"Back to “not set”"};
inline constexpr Text hotkeysToDefault{u"Вернуть стандартные сочетания", u"Back to the default combinations"};
inline constexpr Text hotkeysPlasmaSilent{u"Plasma пока не отвечает. Сочетания появятся здесь, как только она ответит.",
                                          u"Plasma does not answer yet. The combinations will be here as soon as it does."};
inline constexpr Text hotkeysOnPlasma{u"Эти же сочетания есть в параметрах системы. Изменить их можно и там, и здесь.",
                                      u"The same combinations are in the system settings. You can change them there and here."};
inline constexpr Text hotkeysOnGnome{
    u"В GNOME сочетания Clip меняются только здесь. Пока вы вводите новое, сочетания самой GNOME продолжают работать, поэтому взять их для "
    u"Clip нельзя. Если задать такое же сочетание в настройках GNOME, после следующего входа в систему оно перестанет работать в Clip.",
    u"On GNOME the combinations of Clip can be changed only here. While you enter one, GNOME's own shortcuts go on working, so Clip cannot "
    u"use them. If you set the same combination in GNOME's settings, it stops working in Clip after the next login."};
inline constexpr Text hotkeyPlainInClip{u"Вставить без оформления можно в окне Clip: %1.", u"You can paste without formatting in Clip's window: %1."};
inline constexpr Text hotkeysInWindow{u"В окне Clip", u"In Clip's window"};
inline constexpr Text pasteChosen{u"Вставить выбранную запись", u"Paste the chosen entry"};
inline constexpr Text copyChosen{u"Скопировать выбранную запись", u"Copy the chosen entry"};
inline constexpr Text copyPlain{u"Скопировать без оформления", u"Copy without formatting"};
inline constexpr Text pasteFormatted{u"Вставить с оформлением", u"Paste with formatting"};
inline constexpr Text copyFormatted{u"Скопировать с оформлением", u"Copy with formatting"};
inline constexpr Text hotkeysImpossible{u"На этом рабочем столе Clip не может задать сочетания сам. Назначьте в его настройках команду %1.",
                                        u"Clip cannot set combinations on this desktop. Assign the command %1 in its settings."};
inline constexpr Text hotkeysNeedExtension{
    u"Для горячих клавиш нужно расширение Clip для GNOME. Пока его нет, назначьте в настройках GNOME команду %1.",
    u"Hotkeys need Clip's extension for GNOME. Without it, assign the command %1 in GNOME's settings."};
inline constexpr Text quickPaste{u"Быстрая вставка", u"Quick paste"};
inline constexpr Text pastePlain{u"Вставить без оформления", u"Paste without formatting"};
inline constexpr Text pauseOrResume{u"Приостановить или возобновить запись", u"Pause or resume recording"};
inline constexpr Text wholeHistory{u"Вся история", u"Whole history"};
inline constexpr Text typeToSearch{u"Начните печатать для поиска", u"Type to search"};
inline constexpr Text someOf{u"%1 из %2", u"%1 of %2"};
inline constexpr Text foundOf{u"Найдено %1 из %2", u"Found %1 of %2"};
inline constexpr Text searching{u"Ищем…", u"Searching…"};
inline constexpr Counted entries{u"%1 запись", u"%1 записи", u"%1 записей", u"%1 entry", u"%1 entries"};
inline constexpr Counted days{u"%1 день", u"%1 дня", u"%1 дней", u"%1 day", u"%1 days"};
inline constexpr Counted characters{u"%1 символ", u"%1 символа", u"%1 символов", u"%1 character", u"%1 characters"};
inline constexpr Counted files{u"%1 файл", u"%1 файла", u"%1 файлов", u"%1 file", u"%1 files"};

inline constexpr Text all{u"Все", u"All"};
inline constexpr Text texts{u"Текст", u"Text"};
inline constexpr Text links{u"Ссылки", u"Links"};
inline constexpr Text pictures{u"Картинки", u"Pictures"};
inline constexpr Text filesFilter{u"Файлы", u"Files"};
inline constexpr Text pinned{u"Закреплённые", u"Pinned"};

inline constexpr Text anyTime{u"За всё время", u"Any time"};
inline constexpr Text today{u"Сегодня", u"Today"};
inline constexpr Text yesterday{u"Вчера", u"Yesterday"};
inline constexpr Text justNow{u"только что", u"just now"};
inline constexpr Counted minutesAgo{u"%1 минуту назад", u"%1 минуты назад", u"%1 минут назад", u"%1 minute ago", u"%1 minutes ago"};
inline constexpr Counted hoursAgo{u"%1 час назад", u"%1 часа назад", u"%1 часов назад", u"%1 hour ago", u"%1 hours ago"};
inline constexpr Text last7Days{u"Последние 7 дней", u"Last 7 days"};
inline constexpr Text last30Days{u"Последние 30 дней", u"Last 30 days"};
inline constexpr Text chooseDates{u"Выбрать даты…", u"Choose dates…"};
inline constexpr Text datesTitle{u"Выбор дат", u"Choose dates"};
inline constexpr Text firstDay{u"С", u"From"};
inline constexpr Text lastDay{u"По", u"To"};
inline constexpr Text choose{u"Выбрать", u"Choose"};
inline constexpr Text cancel{u"Отмена", u"Cancel"};
inline constexpr Text program{u"Программа", u"Program"};
inline constexpr Text allPrograms{u"Все программы", u"All programs"};

inline constexpr Text dayWithName{u"%1, %2", u"%1, %2"}; // Today, 27 December
inline constexpr Text isPinned{u"Закреплено", u"Pinned"}; // in place of the time
inline constexpr Text pictureOfSize{u"Картинка %1 × %2", u"Picture %1 × %2"};
inline constexpr Text formattedMark{u"текст с оформлением", u"formatted text"};
inline constexpr Text unknownSource{u"Источник неизвестен", u"Unknown source"};
inline constexpr Text activeWhenCopied{u"%1. Окно этой программы было активно при копировании.", u"%1. The window of this program was active when this was copied."};

inline constexpr Text kindText{u"Текст", u"Text"};
inline constexpr Text kindFormatted{u"Текст с оформлением", u"Formatted text"};
inline constexpr Text kindLink{u"Ссылка", u"Link"};
inline constexpr Text kindPicture{u"Картинка", u"Picture"};
inline constexpr Text kindFile{u"Файл", u"File"};
inline constexpr Text kindFiles{u"Файлы", u"Files"};

// Types of files, by their names.
inline constexpr Text typeWord{u"документ Word", u"Word document"};
inline constexpr Text typeOpenText{u"документ OpenDocument", u"OpenDocument text"};
inline constexpr Text typeRtf{u"документ RTF", u"RTF document"};
inline constexpr Text typeText{u"текст", u"text"};
inline constexpr Text typeMarkdown{u"текст Markdown", u"Markdown text"};
inline constexpr Text typeBook{u"книга", u"book"};
inline constexpr Text typePdf{u"документ PDF", u"PDF document"};
inline constexpr Text typeExcel{u"таблица Excel", u"Excel workbook"};
inline constexpr Text typeOpenTable{u"таблица OpenDocument", u"OpenDocument spreadsheet"};
inline constexpr Text typeTable{u"таблица", u"table"};
inline constexpr Text typePowerPoint{u"презентация PowerPoint", u"PowerPoint presentation"};
inline constexpr Text typeOpenPresentation{u"презентация OpenDocument", u"OpenDocument presentation"};
inline constexpr Text typeJpeg{u"картинка JPEG", u"JPEG picture"};
inline constexpr Text typePicture{u"картинка %1", u"%1 picture"};
inline constexpr Text typeArchive{u"архив", u"archive"};
inline constexpr Text typeAudio{u"звук", u"audio"};
inline constexpr Text typeVideo{u"видео", u"video"};
inline constexpr Text typeProgram{u"программа", u"program"};
inline constexpr Text typeScript{u"сценарий", u"script"};
inline constexpr Text typePackage{u"пакет", u"package"};
inline constexpr Text typeWebPage{u"веб-страница", u"web page"};
inline constexpr Text typeData{u"данные", u"data"};
inline constexpr Text typeShortcut{u"ярлык", u"shortcut"};
inline constexpr Text typeOther{u"файл %1", u"%1 file"};
inline constexpr Text typeFile{u"файл", u"file"};
inline constexpr Text typeFolder{u"папка", u"folder"};

inline constexpr Text copy{u"Копировать", u"Copy"};
inline constexpr Text withoutFormatting{u"Без оформления", u"Without formatting"};
inline constexpr Text pin{u"Закрепить", u"Pin"};
inline constexpr Text unpin{u"Открепить", u"Unpin"};
inline constexpr Text remove{u"Удалить", u"Delete"};
inline constexpr Text copied{u"Скопировано", u"Copied"};
inline constexpr Text copiedPress{u"Скопировано. Нажмите %1", u"Copied. Press %1"};
inline constexpr Text copiedOwnCommand{u"Скопировано. Вставьте командой самой программы", u"Copied. Paste with the program's own command"};
inline constexpr Text picturesNotTaken{u"Скопировано. Похоже, программа не принимает картинки", u"Copied. The program does not seem to take pictures"};
inline constexpr Text filesNotTaken{u"Скопировано. Похоже, программа не принимает файлы", u"Copied. The program does not seem to take files"};
inline constexpr Text textUnsure{u"Если текст не появился, нажмите %1", u"If the text did not appear, press %1"};
inline constexpr Text entryUnsure{u"Если запись не появилась, нажмите %1", u"If the entry did not appear, press %1"};
inline constexpr Text textElsewhere{u"Текст мог попасть в другое окно. Проверьте, прежде чем вставлять ещё раз",
                                    u"The text may have gone to another window. Check before you paste again"};
inline constexpr Text entryElsewhere{u"Запись могла попасть в другое окно. Проверьте, прежде чем вставлять ещё раз",
                                     u"The entry may have gone to another window. Check before you paste again"};
inline constexpr Text pasteKeyTaken{u"Скопировано. Clip не может вставить: сочетание %1 занято в системе",
                                    u"Copied. Clip cannot paste: %1 is taken by a global shortcut"};
inline constexpr Text clipboardLost{u"Не вставлено: буфер обмена изменила другая программа",
                                    u"Not pasted: another program has changed the clipboard"};
inline constexpr Text pasteRefused{u"Рабочий стол не даёт Clip вставлять записи. Clip копирует их, вставляйте сочетанием Ctrl+V.",
                                   u"The desktop does not let Clip paste. Clip copies the entries; press Ctrl+V to paste them."};
inline constexpr Text entryDeleted{u"Запись удалена", u"Entry deleted"};
inline constexpr Text entriesDeleted{u"Удалено записей: %1", u"Entries deleted: %1"};
inline constexpr Text undo{u"Отменить", u"Undo"};
inline constexpr Text dismiss{u"Закрыть сообщение", u"Dismiss"};

// Pictures and files.
inline constexpr Text labelDimensions{u"Размеры", u"Dimensions"};
inline constexpr Text labelFormat{u"Формат", u"Format"};
inline constexpr Text labelData{u"Объём", u"Size"};
inline constexpr Text labelProgram{u"Программа", u"Program"};
inline constexpr Text loading{u"Загружается…", u"Loading…"};
inline constexpr Text cannotShowPicture{u"Эту картинку нельзя показать, но можно скопировать и сохранить.", u"This picture cannot be shown, but it can be copied and saved."};
inline constexpr Text labelFolder{u"Папка", u"Folder"};
inline constexpr Text labelSize{u"Размер", u"Size"};
inline constexpr Text labelChanged{u"Изменён", u"Changed"};
inline constexpr Text labelCopied{u"Скопирован", u"Copied"};
inline constexpr Text stateChecking{u"Проверяется…", u"Checking…"};
inline constexpr Text stateUnchanged{u"Файл на месте, после копирования не менялся", u"In place, not changed since copying"};
inline constexpr Text stateInPlace{u"Файл на месте", u"In place"};
inline constexpr Text stateFolderInPlace{u"Папка на месте", u"Folder in place"};
inline constexpr Text stateChanged{u"Файл изменён после копирования: %1, %2. Вставится новая версия", u"Changed since copying: %1, %2. The new version will be pasted"};
inline constexpr Text stateReplaced{u"На месте файла теперь другое. Вставится новая версия", u"Something else is in its place now. The new version will be pasted"};
inline constexpr Text stateNotFound{u"Файл не найден", u"File not found"};
inline constexpr Text stateFolderNotFound{u"Папка не найдена", u"Folder not found"};
inline constexpr Text stateNotChecked{u"Не удалось проверить файл", u"The file could not be checked"};
inline constexpr Text stateElsewhere{u"Файл не на этом компьютере", u"The file is not on this computer"};
inline constexpr Text shortInPlace{u"на месте", u"in place"};
inline constexpr Text shortChanged{u"изменён", u"changed"};
inline constexpr Text shortNotFound{u"не найден", u"not found"};
inline constexpr Text shortNotChecked{u"не проверен", u"not checked"};
inline constexpr Text allInPlace{u"Все файлы на месте", u"All files in place"};
inline constexpr Text someNotFound{u"Не найдено: %1", u"Not found: %1"};
inline constexpr Text someChanged{u"Изменено: %1", u"Changed: %1"};
inline constexpr Text someNotChecked{u"Не проверено: %1", u"Not checked: %1"};
inline constexpr Text sizeTogether{u"всего %1", u"%1 in total"};
inline constexpr Text notFoundOf{u"Не найдено: %1 из %2", u"Not found: %1 of %2"};
inline constexpr Text andMoreUnchecked{u"И ещё %1, они не проверяются", u"And %1 more, which are not checked"};
inline constexpr Text onlyPathKept{u"В истории хранится путь к файлу, а не сам документ. Если файл удалить или перенести, вставить его уже не получится.", u"The history keeps the path of the file, not the document itself. If the file is deleted or moved, it can no longer be pasted."};
inline constexpr Text saveAs{u"Сохранить как…", u"Save as…"};
inline constexpr Text open{u"Открыть", u"Open"};
inline constexpr Text showInFolder{u"Показать в папке", u"Show in folder"};
inline constexpr Text chooseFile{u"Выбрать файл…", u"Choose a file…"};
inline constexpr Text preview{u"Просмотр", u"Preview"};
inline constexpr Text showPreview{u"Показать просмотр", u"Show preview"};
inline constexpr Text hidePreview{u"Скрыть просмотр", u"Hide preview"};
inline constexpr Text copyPath{u"Копировать путь", u"Copy path"};
inline constexpr Text copyPaths{u"Копировать пути", u"Copy paths"};
inline constexpr Text pictureName{u"Картинка %1", u"Picture %1"};
inline constexpr Text pictureSaved{u"Картинка сохранена: %1", u"Picture saved: %1"};
inline constexpr Text pictureNotSaved{u"Не удалось сохранить картинку: %1", u"The picture could not be saved: %1"};
inline constexpr Text reasonNoFileAccess{u"нет доступа", u"no access"};
inline constexpr Text reasonWriting{u"ошибка записи", u"writing failed"};
inline constexpr Text copiedNotFound{u"Скопировано, но файл не найден", u"Copied, but the file was not found"};
inline constexpr Text copiedSomeNotFound{u"Скопировано, но не найдено файлов: %1", u"Copied, but files not found: %1"};
inline constexpr Text refusedProgram{u"Clip не запускает программы. Нажмите «Показать в папке».", u"Clip does not start programs. Use “Show in folder”."};
inline constexpr Text refusedUnknown{u"Не удалось определить тип файла, поэтому Clip его не открывает. Нажмите «Показать в папке».", u"The type of the file could not be read, so Clip does not open it. Use “Show in folder”."};
inline constexpr Text refusedElsewhere{u"Файл не на этом компьютере, Clip его не открывает. Нажмите «Показать в папке».", u"The file is not on this computer, so Clip does not open it. Use “Show in folder”."};
inline constexpr Text noFileAnswer{u"Файл не отвечает", u"The file does not answer"};
inline constexpr Text noXdgOpen{u"Не удалось открыть: в системе нет xdg-open", u"Could not open: xdg-open is missing"};
inline constexpr Text noFileManager{u"Файловый менеджер не ответил", u"The file manager did not answer"};

inline constexpr Text emptyHistory{u"История пуста", u"The history is empty"};
inline constexpr Text nothingFound{u"Ничего не найдено", u"Nothing found"};
inline constexpr Text clearAll{u"Очистить поиск и фильтры", u"Clear search and filters"};

inline constexpr Text onlyBeginning{u"Показано начало. Копируется всё целиком.", u"Only the beginning is shown. Copying takes everything."};
inline constexpr Text tooComplex{u"Оформление слишком сложное, показан простой текст. Копируется всё целиком.",
                                 u"The formatting is too complex, plain text is shown. Copying takes everything."};
inline constexpr Text searchableInPart{u"Поиск видит только первый миллион знаков.", u"Search covers only the first million characters."};
inline constexpr Text cannotShow{u"Это содержимое нельзя показать, но можно скопировать.", u"This content cannot be shown, but it can be copied."};

inline constexpr Text setAside{u"История была повреждена. Она сохранена в файле %1, начата новая.",
                               u"The history was damaged. It is kept in %1, and a new one was started."};
inline constexpr Text damageFound{u"Часть истории повреждена. Можно начать новую, повреждённый файл сохранится.",
                                  u"Part of the history is damaged. You can start a new one; the damaged file is kept."};
inline constexpr Text damageWhileRecording{
    u"Часть истории повреждена. Через 2 минуты или при закрытии окна Clip сам начнёт новую, повреждённый файл сохранится.",
    u"Part of the history is damaged. In 2 minutes, or when the window is closed, Clip starts a new one by itself; the damaged "
    u"file is kept."};
inline constexpr Text startNewHistory{u"Начать новую историю", u"Start a new history"};
inline constexpr Text startNewHistoryNow{u"Начать новую историю сейчас", u"Start a new history now"};
inline constexpr Text tryAgain{u"Повторить", u"Try again"};

inline constexpr Text newerVersion{u"История создана более новой версией Clip. Обновите Clip.", u"The history was made by a newer Clip. Update Clip."};
inline constexpr Text notClipHistory{u"Файл %1 не является историей Clip.", u"%1 is not a Clip history."};
inline constexpr Text noAccessTo{u"Нет доступа к файлу %1.", u"No access to %1."};
inline constexpr Text historyBusy{u"История занята другой программой.", u"Another program is using the history."};
inline constexpr Text diskFull{u"На диске нет места.", u"The disk is full."};
inline constexpr Text cannotOpen{u"Не удалось открыть историю.", u"The history could not be opened."};

inline constexpr Text copyNotInHistory{u"Этой копии нет в истории, вставить без оформления нельзя",
                                       u"This copy is not in the history, so it cannot be pasted without formatting"};
inline constexpr Text refillUnread{
    u"Программа, из которой скопировано, закрыта. Содержимое вернула Plasma, и Clip его не читает: оно может быть из исключённой программы "
    u"или скопировано во время паузы. Скопируйте ещё раз или выберите запись в Clip",
    u"The program that copied this has closed. Plasma has put the content back, and Clip does not read it: it may be from an excluded program "
    u"or copied during a pause. Copy it again, or choose the entry in Clip"};
inline constexpr Text noPlainText{u"В этой записи нет простого текста", u"This entry has no plain text"};
inline constexpr Text readFailed{u"Не удалось прочитать историю: %1.", u"The history could not be read: %1."};
inline constexpr Text copyFailed{u"Не удалось скопировать: %1", u"Could not copy: %1"};
inline constexpr Text pinFailed{u"Не удалось закрепить: %1", u"Could not pin: %1"};
inline constexpr Text unpinFailed{u"Не удалось открепить: %1", u"Could not unpin: %1"};
inline constexpr Text removeFailed{u"Не удалось удалить: %1", u"Could not delete: %1"};
inline constexpr Text restoreFailed{u"Не удалось вернуть: %1", u"Could not restore: %1"};
inline constexpr Text reasonGone{u"записи больше нет", u"the entry is gone"};
inline constexpr Text reasonRefused{u"рабочий стол не принял запись", u"the desktop did not accept the entry"};
inline constexpr Text reasonClosed{u"окно закрылось раньше, чем нашлась запись", u"the window closed before the entry was found"};
inline constexpr Text reasonBusy{u"история занята другой программой", u"another program is using the history"};
inline constexpr Text reasonNoAccess{u"нет доступа к файлу истории", u"no access to the history file"};
inline constexpr Text reasonDiskFull{u"на диске нет места", u"the disk is full"};
inline constexpr Text reasonDamaged{u"история повреждена", u"the history is damaged"};
inline constexpr Text reasonUnknown{u"неизвестная ошибка", u"unknown error"};

inline constexpr Text recordingOn{u"Запись включена", u"Recording is on"};
inline constexpr Text recordingPaused{u"Запись приостановлена", u"Recording is paused"};
inline constexpr Text recordingPausedUntil{u"Запись приостановлена до %1", u"Recording is paused until %1"};
inline constexpr Text recordingFails{u"Запись не работает: %1", u"Recording does not work: %1"};
inline constexpr Text recordingStarts{u"Запись запускается", u"Recording is starting"};
inline constexpr Text recordingResumed{u"Запись возобновлена", u"Recording goes on"};
inline constexpr Text notOnThisDesktop{u"Запись на этом рабочем столе не поддерживается", u"Recording is not supported on this desktop"};
inline constexpr Text reasonRecorder{u"программа записи не запускается", u"the recording program does not start"};
inline constexpr Text reasonNoExtension{u"нет расширения", u"the extension is missing"};
inline constexpr Text reasonNewLogin{u"нужен новый вход", u"a new login is needed"};
inline constexpr Text reasonExtensionOff{u"расширение выключено", u"the extension is off"};
inline constexpr Text reasonAllExtensionsOff{u"все расширения выключены", u"all extensions are off"};
inline constexpr Text reasonGnomeVersion{u"GNOME %1 не поддерживается", u"GNOME %1 is not supported"};
inline constexpr Text reasonOwnCopy{u"лишняя копия расширения", u"an extra copy of the extension"};
inline constexpr Text reasonExtensionError{u"ошибка расширения", u"error in the extension"};
inline constexpr Text extensionMissing{u"Расширение Clip для GNOME не найдено. Установите Clip заново.",
                                       u"Clip's extension for GNOME was not found. Install Clip again."};
inline constexpr Text extensionNew{u"GNOME ещё не видит расширение Clip. Выйдите из системы и войдите снова.",
                                   u"GNOME does not see Clip's extension yet. Log out and log in again."};
inline constexpr Text extensionOff{
    u"GNOME не разрешает обычным программам следить за буфером обмена, поэтому Clip использует своё расширение. Сейчас оно выключено.",
    u"GNOME lets no ordinary program watch the clipboard, so Clip uses its own extension. It is off now."};
inline constexpr Text turnOnExtension{u"Включить расширение", u"Turn on the extension"};
inline constexpr Text allExtensionsOff{
    u"В GNOME выключены все расширения. Включите их в программе «Расширения», затем включите там Clip.",
    u"All extensions are switched off in GNOME. Turn them on in the program \"Extensions\", then turn on Clip there."};
inline constexpr Text gnomeVersion{u"Clip пока не поддерживает GNOME %1. История сохранена. Запись, горячие клавиши и вставка заработают "
                                   u"после обновления Clip.",
                                   u"Clip does not support GNOME %1 yet. Your history is safe. Recording, hotkeys and pasting will work after "
                                   u"an update of Clip."};
inline constexpr Text ownCopy{u"GNOME использует отдельную копию расширения Clip из папки %1, а не установленную вместе с Clip. "
                              u"Удалите эту папку, выйдите из системы и войдите снова.",
                              u"GNOME uses a separate copy of Clip's extension in the folder %1, not the one installed with Clip. "
                              u"Delete this folder, log out and log in again."};
inline constexpr Text extensionError{u"Расширение Clip остановилось из-за ошибки. Выйдите из системы и войдите снова. %1",
                                     u"Clip's extension stopped because of an error. Log out and log in again. %1"};
inline constexpr Text newVersionWaits{u"Clip обновлён. Новая версия запустится, когда вы закроете это окно.",
                                      u"Clip was updated. The new version starts when you close this window."};
inline constexpr Text otherQt{u"Система обновила библиотеку Qt, и этот пакет Clip к ней не подходит. Запись работает, но названия программ и "
                               u"вставка в программы не действуют. Установите новый пакет Clip.",
                              u"Your system has updated the Qt library, and this package of Clip does not fit it. Recording works, but "
                               u"program names and pasting into programs do not. Install a new package of Clip."};
inline constexpr Text newPackageNeeded{u"Нужен новый пакет Clip", u"A new package of Clip is needed"};
inline constexpr Text clipUpdated{u"Clip обновлён. Выйдите из системы и войдите снова, чтобы запись продолжилась.",
                                  u"Clip was updated. Log out and log in again so that recording goes on."};
inline constexpr Text notRecording{u"Clip не записывает скопированное", u"Clip is not recording"};
inline constexpr Text pauseRecording{u"Приостановить запись", u"Pause recording"};
inline constexpr Text resumeRecording{u"Возобновить запись", u"Resume recording"};
inline constexpr Text menu{u"Меню", u"Menu"};
inline constexpr Text openClip{u"Открыть Clip", u"Open Clip"};
inline constexpr Text trayNotRecorded{u"Не записано копий: %1", u"Copies not recorded: %1"};
inline constexpr Text settingsMore{u"Настройки…", u"Settings…"};
inline constexpr Text listAnd{u"%1 и %2", u"%1 and %2"};
inline constexpr Text help{u"Справка", u"Help"};
inline constexpr Text aboutClip{u"О программе Clip %1", u"About Clip %1"};
inline constexpr Text helpTitle{u"Clip — справка", u"Clip help"};
inline constexpr Text searchHelp{u"Поиск по справке", u"Search the help"};
inline constexpr Text foundForOthers{u"Это есть в текстах для других рабочих столов. Включите «Для всех рабочих столов».",
                                     u"The texts for other desktops have it. Turn on “For all desktops”."};
inline constexpr Text forAllDesktops{u"Для всех рабочих столов", u"For all desktops"};
inline constexpr Text otherDesktops{u"Другие рабочие столы", u"Other desktops"};
inline constexpr Text helpParts{u"Разделы справки", u"Parts of the help"};
inline constexpr Text settingsTitle{u"Clip — настройки", u"Clip settings"};
inline constexpr Text historyPage{u"История и хранение", u"History and storage"};
inline constexpr Text historyPageHint{u"Сколько хранить и где лежат данные. Изменения применяются сразу.", u"How much to keep and where it is. Changes work at once."};
inline constexpr Text maxCopy{u"Наибольший размер одной копии", u"Largest size of one copy"};
inline constexpr Text maxCopyHint{u"Копии больше этого не записываются.", u"Larger copies are not recorded."};
inline constexpr Text privacyPage{u"Приватность", u"Privacy"};
inline constexpr Text privacyPageHint{u"История хранится только на этом компьютере. Clip ничего не отправляет в интернет.",
                                      u"The history stays on this computer. Clip sends nothing to the internet."};
inline constexpr Text passwords{u"Пароли", u"Passwords"};
inline constexpr Text passwordsHint{u"Пароли, которые менеджер паролей пометил как секретные, не записываются никогда.",
                                    u"Passwords that a password manager has marked as secret are never recorded."};
inline constexpr Text excludedPrograms{u"Не записывать из программ", u"Do not record from programs"};
inline constexpr Text excludedProgramsHint{
    u"Clip смотрит, окно какой программы было активно при копировании. Копия из открытого окна исключённой программы не записывается.",
    u"Clip looks at which program's window was active when something was copied. A copy from the open window of an excluded program is not recorded."};
inline constexpr Text programsNameless{
    u"Clip не видит, из какой программы скопировано. Исключённые программы сейчас записываются, кроме помеченных паролей.",
    u"Clip cannot see which program a copy comes from. Excluded programs are being recorded now, except for marked passwords."};
inline constexpr Text logInAgain{u"Выйдите из системы и войдите снова.", u"Log out and log in again."};
inline constexpr Text exclusionsNeedPackage{u"Исключения программ сейчас не действуют: установите новый пакет Clip.",
                                            u"Excluded programs are not recognised now: install a new package of Clip."};
inline constexpr Text ownExclusionsLost{u"Ваш список исключённых программ потерян, добавьте программы ещё раз.",
                                        u"Your list of excluded programs is lost; please add the programs again."};
inline constexpr Text addedAutomatically{u"добавлено автоматически", u"added automatically"};
inline constexpr Text addedByYou{u"добавлено вами", u"added by you"};
inline constexpr Text entriesOfProgram{u"Записей в истории: %1", u"Entries in the history: %1"};
inline constexpr Text deleteMore{u"Удалить…", u"Delete…"};
inline constexpr Text recordedAgain{u"%1 снова записывается", u"%1 is recorded again"};
inline constexpr Text putBack{u"Вернуть", u"Put back"};
inline constexpr Text removeFromList{u"Убрать из списка: %1", u"Remove from the list: %1"};
inline constexpr Text otherExclusions{u"Также исключены, если появятся: %1.", u"Also excluded, should they appear: %1."};
inline constexpr Text exclusionLimits{
    u"Clip может не узнать программу, если она копирует в фоне, без своего окна. Расширение менеджера паролей в браузере для Clip не отличается "
    u"от самого браузера. Если нужна уверенность, приостановите запись.",
    u"Clip may not recognise a program that copies in the background, without its window. To Clip, a password manager's browser extension looks "
    u"like the browser itself. To be certain, pause recording."};
inline constexpr Text more{u"Подробнее", u"More"};
inline constexpr Text unfolded{u"развёрнуто", u"unfolded"};
inline constexpr Text folded{u"свёрнуто", u"folded"};
inline constexpr Text limitAfterLeaving{u"Полсекунды после ухода из исключённой программы Clip тоже не записывает.",
                                        u"Clip also records nothing for half a second after you leave an excluded program."};
inline constexpr Text limitAfterClosing{
    u"Если Clip закрыть, пока в буфере обмена лежит незаписанное, то при следующем запуске он пропустит то, что там окажется.",
    u"If Clip is closed while something unrecorded is on the clipboard, it will skip whatever is there at its next start."};
inline constexpr Text limitBeforeStart{u"То, что лежало в буфере обмена до запуска Clip, записывается: из какой оно программы, узнать нельзя.",
                                       u"What was on the clipboard before Clip started is recorded, because its program cannot be known."};
inline constexpr Text limitNoAnswer{u"Если программа не отвечает, ещё одна копия, сделанная в эти секунды, может пропасть.",
                                    u"While a program does not answer, another copy made in those seconds can be missed."};
inline constexpr Text limitX11Password{u"После пароля из старой программы (X11) Clip секунду не записывает ничего.",
                                       u"After a password from an older program (X11) Clip records nothing for a second."};
inline constexpr Text limitAfterLogin{
    u"В первые 10 секунд после входа в систему первая копия может не записаться: Plasma возвращает в буфер старое содержимое, и Clip его пропускает.",
    u"In the first 10 seconds after logging in, the first copy may be skipped: Plasma puts old content back on the clipboard, and Clip leaves it out."};
inline constexpr Text limitCleanUp{u"Пока вы копируете чаще, чем раз в 5 секунд, окончательная очистка файла истории откладывается.",
                                   u"While you copy more often than every 5 seconds, the final clean-up of the history file is put off."};
inline constexpr Text pause{u"Пауза", u"Pause"};
inline constexpr Text fiveMinutes{u"5 минут", u"5 minutes"};
inline constexpr Text oneHour{u"1 час", u"1 hour"};
inline constexpr Text untilSwitchedOn{u"До включения вручную", u"Until switched on"};
inline constexpr Text addProgram{u"Добавить программу", u"Add a program"};
inline constexpr Text findProgram{u"Найти программу", u"Find a program"};
inline constexpr Text inTheHistory{u"Есть в истории", u"In the history"};
inline constexpr Text installedPrograms{u"Установленные", u"Installed"};
inline constexpr Text programNotFound{u"Программа не найдена. Скопируйте что-нибудь в этой программе, и она появится здесь.",
                                      u"Program not found. Copy something in it, and it will appear here."};
inline constexpr Text deleteEntriesOf{
    u"В истории есть записи из программы «%1»: %2. Удалить их? Вернуть их нельзя. Записи, у которых программа неизвестна, так не найти.",
    u"The history has entries from “%1”: %2. Delete them? They cannot be brought back. Entries of unknown source are not found this way."};
inline constexpr Text pinnedOnesStay{u"Закреплённые останутся: %1.", u"Pinned ones stay: %1."};
inline constexpr Text keep{u"Оставить", u"Keep"};
inline constexpr Text settingsNotSaved{u"Настройки не удалось сохранить. Они действуют, пока Clip работает.",
                                       u"The settings could not be saved. They hold as long as Clip runs."};
inline constexpr Text appearancePage{u"Внешний вид", u"Appearance"};
inline constexpr Text appearancePageHint{u"Изменения видны сразу.", u"Changes are visible at once."};
inline constexpr Text theme{u"Тема", u"Theme"};
inline constexpr Text asInSystem{u"Как в системе", u"As in the system"};
inline constexpr Text themeLight{u"Светлая", u"Light"};
inline constexpr Text themeDark{u"Тёмная", u"Dark"};
inline constexpr Text languageSetting{u"Язык", u"Language"};
inline constexpr Text textSizeSetting{u"Размер текста", u"Text size"};
inline constexpr Text textSmall{u"Мелкий", u"Small"};
inline constexpr Text textNormal{u"Обычный", u"Normal"};
inline constexpr Text textLarge{u"Крупный", u"Large"};
inline constexpr Text densitySetting{u"Плотность списка", u"Density of the list"};
inline constexpr Text densitySpacious{u"Просторная", u"Spacious"};
inline constexpr Text densityCompact{u"Компактная", u"Compact"};
inline constexpr Text quickEntriesSetting{u"Записей в окне быстрой вставки", u"Entries in the quick paste window"};
inline constexpr Text showRowDetails{u"Показывать программу и время под записью", u"Show program and time below an entry"};
inline constexpr Text showPreviewPane{u"Показывать панель просмотра", u"Show the preview"};
inline constexpr Text settingAndChoice{u"%1: %2", u"%1: %2"}; // read aloud
inline constexpr Text switchedOn{u"включено", u"on"};
inline constexpr Text switchedOff{u"выключено", u"off"};
inline constexpr Text generalPage{u"Общие", u"General"};
inline constexpr Text generalPageHint{u"Изменения применяются сразу.", u"Changes work at once."};
inline constexpr Text startGroup{u"Запуск", u"Start"};
inline constexpr Text startAtLogin{u"Запускать при входе в систему", u"Start when you log in"};
inline constexpr Text noAutostartEntry{u"Clip установлен без записи для автозапуска.", u"Clip was installed without an autostart entry."};
inline constexpr Text autostartFailed{u"Не удалось изменить автозапуск: %1", u"Autostart could not be changed: %1"};
inline constexpr Text showTrayIcon{u"Показывать значок в области уведомлений", u"Show the icon in the system tray"};
inline constexpr Text waysByHotkey{u"Без значка Clip открывается сочетанием %1 и из меню приложений.",
                                   u"Without the icon Clip opens with %1 and from the application menu."};
inline constexpr Text waysByQuickHotkey{u"Без значка сочетание %1 открывает быструю вставку, а меню приложений — окно Clip.",
                                        u"Without the icon %1 opens quick paste, and the application menu Clip's window."};
inline constexpr Text waysByMenu{u"Без значка Clip открывается из меню приложений.", u"Without the icon Clip opens from the application menu."};
inline constexpr Text waysInWindow{u"Приостановить запись и завершить Clip можно в его окне.",
                                   u"You can pause recording and quit Clip in its window."};
inline constexpr Text iconOnGnome{u"В GNOME для значка нужно расширение AppIndicator. В Ubuntu оно уже есть.",
                                  u"On GNOME the icon needs the extension AppIndicator. Ubuntu has it already."};
inline constexpr Text pasteGroup{u"Вставка", u"Pasting"};
inline constexpr Text afterChoosing{u"После выбора записи", u"After choosing an entry"};
inline constexpr Text pasteAtOnce{u"Сразу вставлять", u"Paste at once"};
inline constexpr Text pasteAtOnceHint{u"Если вставить не получится, Clip скопирует запись и назовёт клавиши для вставки.",
                                      u"If pasting does not work, Clip copies the entry and names the keys to press."};
inline constexpr Text onlyCopy{u"Только копировать", u"Only copy"};
inline constexpr Text onlyCopyHint{u"Clip скопирует запись. Быстрая вставка назовёт и клавиши для вставки.",
                                   u"Clip copies the entry. Quick paste also names the keys to press."};
inline constexpr Text plainByDefault{u"Вставлять без оформления по умолчанию", u"Paste without formatting by default"};
inline constexpr Text plainByDefaultHint{u"С Shift — наоборот.", u"With Shift it is the other way round."};
inline constexpr Text factsGroup{u"Возможности на этом компьютере", u"What works on this computer"};
inline constexpr Text recordingFactOn{u"Запись истории: работает.", u"Recording: works."};
inline constexpr Text recordingFactPaused{u"Запись истории: приостановлена.", u"Recording: is paused."};
inline constexpr Text recordingFactPausedUntil{u"Запись истории: приостановлена до %1.", u"Recording: is paused until %1."};
inline constexpr Text recordingFactStarts{u"Запись истории: запускается.", u"Recording: is starting."};
inline constexpr Text recordingFactFails{u"Запись истории: не работает: %1.", u"Recording: does not work: %1."};
inline constexpr Text recordingFactUnsupported{u"Запись истории: на этом рабочем столе не поддерживается.",
                                               u"Recording: is not supported on this desktop."};
inline constexpr Text pasteFactOn{u"Вставка в программы: работает.", u"Pasting into programs: works."};
inline constexpr Text pasteFactPending{u"Вставка в программы: проверяется.", u"Pasting into programs: is being checked."};
inline constexpr Text pasteFactRefused{u"Вставка в программы: рабочий стол её не разрешает, Clip копирует.",
                                       u"Pasting into programs: the desktop does not allow it, Clip copies."};
inline constexpr Text pasteFactExtension{u"Вставка в программы: нужно расширение Clip для GNOME, пока Clip копирует.",
                                         u"Pasting into programs: needs Clip's extension for GNOME, until then Clip copies."};
inline constexpr Text pasteFactOwnCopy{u"Вставка в программы: мешает отдельная копия расширения Clip, пока Clip копирует.",
                                       u"Pasting into programs: a separate copy of Clip's extension is in the way, for now Clip copies."};
inline constexpr Text pasteFactNewLogin{u"Вставка в программы: заработает после следующего входа в систему, пока Clip копирует.",
                                        u"Pasting into programs: will work after the next login, until then Clip copies."};
inline constexpr Text pasteFactUpdate{u"Вставка в программы: заработает после обновления Clip, пока Clip копирует.",
                                      u"Pasting into programs: will work after an update of Clip, until then Clip copies."};
inline constexpr Text pasteFactPackage{u"Вставка в программы: нужен новый пакет Clip, пока Clip копирует.",
                                       u"Pasting into programs: needs a new package of Clip, until then Clip copies."};
inline constexpr Text pasteFactUnsupported{u"Вставка в программы: на этом рабочем столе недоступна, Clip копирует.",
                                           u"Pasting into programs: not available on this desktop, Clip copies."};
inline constexpr Text hotkeysFactOn{u"Горячие клавиши: работают.", u"Hotkeys: work."};
inline constexpr Text hotkeysFactPending{u"Горячие клавиши: проверяются.", u"Hotkeys: are being checked."};
inline constexpr Text hotkeysFactExtension{u"Горячие клавиши: нужно расширение Clip для GNOME.", u"Hotkeys: need Clip's extension for GNOME."};
inline constexpr Text hotkeysFactOwnCopy{u"Горячие клавиши: мешает отдельная копия расширения Clip.",
                                         u"Hotkeys: a separate copy of Clip's extension is in the way."};
inline constexpr Text hotkeysFactNewLogin{u"Горячие клавиши: заработают после следующего входа в систему.",
                                          u"Hotkeys: will work after the next login."};
inline constexpr Text hotkeysFactUpdate{u"Горячие клавиши: заработают после обновления Clip.", u"Hotkeys: will work after an update of Clip."};
inline constexpr Text hotkeysFactNone{u"Горячие клавиши: не заданы.", u"Hotkeys: none is set."};
inline constexpr Text hotkeysFactTaken{u"Горячие клавиши: занято %1.", u"Hotkeys: %1 is taken."};
inline constexpr Text hotkeysFactUnsupported{u"Горячие клавиши: на этом рабочем столе недоступны.", u"Hotkeys: not available on this desktop."};
inline constexpr Text ageAndSize{u"Срок и объём", u"Age and size"};
inline constexpr Text keepEntries{u"Хранить записи", u"Keep entries"};
inline constexpr Text keepEntriesHint{u"Закреплённые записи не удаляются никогда.", u"Pinned entries are never deleted."};
inline constexpr Text keepPictures{u"Хранить картинки", u"Keep pictures"};
inline constexpr Text keepPicturesHint{u"Картинки занимают больше всего места.", u"Pictures take most of the space."};
inline constexpr Text maxEntries{u"Количество записей", u"Number of entries"};
inline constexpr Text maxEntriesHint{u"Закреплённые не считаются.", u"Pinned ones do not count."};
inline constexpr Text maxSize{u"Размер истории", u"Size of the history"};
inline constexpr Text maxSizeHint{u"Когда место кончается, удаляются самые старые записи.", u"When it is full, the oldest entries are deleted."};
inline constexpr Text noLimit{u"Без ограничения", u"No limit"};
inline constexpr Text likeOtherEntries{u"Как остальные записи", u"Like other entries"};
inline constexpr Text oneYear{u"1 год", u"1 year"};
inline constexpr Text pinnedExceed{u"Закреплённые записи занимают больше этого размера. Они остаются.",
                                   u"The pinned entries need more than this size. They stay."};
inline constexpr Text aboutToDelete{u"Будет удалено записей: %1. Вернуть их нельзя.", u"Entries to be deleted: %1. They cannot be brought back."};
inline constexpr Text aboutToDeleteAround{u"Будет удалено записей: около %1. Вернуть их нельзя.",
                                          u"Entries to be deleted: about %1. They cannot be brought back."};
inline constexpr Text database{u"База", u"Database"};
inline constexpr Text usedBy{u"Занято %1, %2", u"%1 used, %2"};
inline constexpr Text clearPartMore{u"Очистить часть истории…", u"Clear a part of the history…"};
inline constexpr Text clearPart{u"Очистить часть истории", u"Clear a part of the history"};
inline constexpr Text clearLastHour{u"За последний час", u"Last hour"};
inline constexpr Text clearToday{u"За сегодня", u"Today"};
inline constexpr Text clearOlderThan30Days{u"Старше 30 дней", u"Older than 30 days"};
inline constexpr Text clearOlderThanYear{u"Старше года", u"Older than a year"};
inline constexpr Text onlyPictures{u"Только картинки", u"Only pictures"};
inline constexpr Text pinnedStay{u"Закреплённые записи останутся.", u"Pinned entries stay."};
inline constexpr Text nothingToDelete{u"Удалять нечего", u"Nothing to delete"};
inline constexpr Text clearingFailed{u"Удалить удалось не всё: %1. Попробуйте ещё раз.", u"Not everything could be deleted: %1. Please try again."};
inline constexpr Text waitingEntries{u"Скрыто, но ещё не стёрто из файла: %1. Clip стирает их в фоне.",
                                     u"Hidden, but not yet erased from the file: %1. Clip erases them in the background."};
inline constexpr Text erasingFails{u"Стереть пока не удаётся: %1. Clip попробует снова.", u"Erasing does not work yet: %1. Clip will try again."};
inline constexpr Text deleteHistory{u"Удалить всю историю", u"Delete the whole history"};
inline constexpr Text deleteHistoryHint{u"Закреплённые записи тоже будут удалены.", u"Pinned entries are deleted too."};
inline constexpr Text deleteAllMore{u"Удалить всё…", u"Delete everything…"};
inline constexpr Text deleteAll{u"Удалить всё", u"Delete everything"};
inline constexpr Text deleteEverything{
    u"Удалить всю историю, вместе с закреплёнными записями? Вернуть её нельзя. Старый файл будет перезаписан и удалён. На SSD, в "
    u"файловых системах вроде Btrfs, в снимках системы и резервных копиях старые данные могут остаться: этого Clip изменить не может.",
    u"Delete the whole history, pinned entries included? It cannot be brought back. The old file is overwritten and removed. On SSDs, "
    u"on file systems such as Btrfs, in snapshots and in backups old data can remain; Clip cannot change that."};
inline constexpr Text keptFilesToo{u"Сохранённые повреждённые файлы истории тоже будут удалены: %1.",
                                   u"Damaged history files that were kept are deleted too: %1."};
inline constexpr Text overwriting{u"Старый файл перезаписывается…", u"The old file is being overwritten…"};
inline constexpr Text overwritingFails{u"Старый файл пока не удалось перезаписать и удалить: %1. Clip попробует снова.",
                                       u"The old file could not be overwritten and removed yet: %1. Clip will try again."};
inline constexpr Text deletingFailed{u"Не удалось удалить историю: %1", u"The history could not be deleted: %1"};
inline constexpr Text historyLarge{u"История занимает %1. Можно ограничить её размер или срок хранения.",
                                   u"The history takes %1. You can limit its size or age."};
inline constexpr Text setUp{u"Настроить", u"Settings"};
inline constexpr Text historyDamaged{u"История повреждена.", u"The history is damaged."};
inline constexpr Text settingsSetAside{u"Файл настроек был повреждён. Он сохранён как %1, действуют обычные настройки.",
                                       u"The settings file was damaged. It is kept as %1; the defaults are in use."};
inline constexpr Text quit{u"Завершить Clip", u"Quit Clip"};
inline constexpr Text notRecorded{u"Не записано копий: %1 (%2).", u"Copies not recorded: %1 (%2)."};
inline constexpr Text tooLarge{u"слишком большие: %1", u"too large: %1"};
inline constexpr Text noAnswer{u"программа не ответила: %1", u"the program did not answer: %1"};
inline constexpr Text tooManyWaiting{u"не хватило памяти: %1", u"too many waiting: %1"};
inline constexpr Text savingFailed{u"ошибка сохранения: %1", u"saving failed: %1"};
inline constexpr Text tooEarly{u"сделаны до начала записи: %1", u"made before recording began: %1"};
inline constexpr Text recordedWithoutFormatting{u"Без оформления записано: %1.", u"Recorded without formatting: %1."};
inline constexpr Text copiedTooOften{u"Одна из программ меняла буфер обмена слишком часто, записано только последнее",
                                     u"A program changed the clipboard too often; only the last content was recorded"};

inline constexpr Text entriesAndSize{u"%1, %2", u"%1, %2"}; // 12 480 entries, 318 MB
inline constexpr Text keysSelect{u"выбор", u"select"};
inline constexpr Text keyPaste{u"вставить", u"paste"};
inline constexpr Text keyPasteInto{u"вставить в «%1»", u"paste into “%1”"};
inline constexpr Text keyCopy{u"копировать", u"copy"};
inline constexpr Text keyPlain{u"без оформления", u"without formatting"};
inline constexpr Text keyFormatted{u"с оформлением", u"with formatting"};
inline constexpr Text keyPastePlain{u"вставить без оформления", u"paste without formatting"};
inline constexpr Text keyPasteIntoPlain{u"вставить в «%1» без оформления", u"paste into “%1” without formatting"};
inline constexpr Text keyCopyPlain{u"копировать без оформления", u"copy without formatting"};
inline constexpr Text keyWholeHistory{u"вся история", u"whole history"};
inline constexpr Text keyHistory{u"история", u"history"}; // where there is no room for the whole one
inline constexpr Text keyClear{u"очистить поиск", u"clear search"};
inline constexpr Text keyDelete{u"удалить", u"delete"};

} // namespace text

} // namespace clip::app
