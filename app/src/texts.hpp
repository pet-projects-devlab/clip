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
inline constexpr Text foundOf{u"Найдено %1 из %2", u"Found %1 of %2"};
inline constexpr Text searching{u"Ищем…", u"Searching…"};
inline constexpr Counted entries{u"%1 запись", u"%1 записи", u"%1 записей", u"%1 entry", u"%1 entries"};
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
inline constexpr Text pictureOfSize{u"Картинка %1 × %2", u"Picture %1 × %2"};
inline constexpr Text formattedMark{u"текст с оформлением", u"formatted text"};
inline constexpr Text unknownSource{u"Источник неизвестен", u"Unknown source"};

inline constexpr Text kindText{u"Текст", u"Text"};
inline constexpr Text kindFormatted{u"Текст с оформлением", u"Formatted text"};
inline constexpr Text kindLink{u"Ссылка", u"Link"};
inline constexpr Text kindPicture{u"Картинка", u"Picture"};
inline constexpr Text kindFile{u"Файл", u"File"};
inline constexpr Text kindFiles{u"Файлы", u"Files"};
inline constexpr Text pictureSize{u"Размеры: %1 × %2", u"Dimensions: %1 × %2"};
inline constexpr Text pictureFormat{u"Формат: %1", u"Format: %1"};
inline constexpr Text dataSize{u"Размер: %1", u"Size: %1"};

inline constexpr Text copy{u"Копировать", u"Copy"};
inline constexpr Text withoutFormatting{u"Без оформления", u"Without formatting"};
inline constexpr Text pin{u"Закрепить", u"Pin"};
inline constexpr Text unpin{u"Открепить", u"Unpin"};
inline constexpr Text remove{u"Удалить", u"Delete"};
inline constexpr Text copied{u"Скопировано", u"Copied"};
inline constexpr Text entryDeleted{u"Запись удалена", u"Entry deleted"};
inline constexpr Text entriesDeleted{u"Удалено записей: %1", u"Entries deleted: %1"};
inline constexpr Text undo{u"Отменить", u"Undo"};
inline constexpr Text dismiss{u"Закрыть сообщение", u"Dismiss"};

inline constexpr Text emptyHistory{u"История пуста", u"The history is empty"};
inline constexpr Text nothingFound{u"Ничего не найдено", u"Nothing found"};
inline constexpr Text clearAll{u"Очистить поиск и фильтры", u"Clear search and filters"};

inline constexpr Text onlyBeginning{u"Показано начало. Копируется всё целиком.", u"Only the beginning is shown. Copying takes everything."};
inline constexpr Text tooComplex{u"Оформление слишком сложное, показан простой текст. Копируется всё целиком.",
                                 u"The formatting is too complex, plain text is shown. Copying takes everything."};
inline constexpr Text searchableInPart{u"Поиск видит только первый миллион знаков.", u"Search covers only the first million characters."};
inline constexpr Text cannotShow{u"Это содержимое нельзя показать, но можно скопировать.", u"This content cannot be shown, but it can be copied."};
inline constexpr Text andMore{u"И ещё %1", u"And %1 more"};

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

inline constexpr Text noPlainText{u"В этой записи нет простого текста", u"This entry has no plain text"};
inline constexpr Text readFailed{u"Не удалось прочитать историю: %1.", u"The history could not be read: %1."};
inline constexpr Text copyFailed{u"Не удалось скопировать: %1", u"Could not copy: %1"};
inline constexpr Text pinFailed{u"Не удалось закрепить: %1", u"Could not pin: %1"};
inline constexpr Text unpinFailed{u"Не удалось открепить: %1", u"Could not unpin: %1"};
inline constexpr Text removeFailed{u"Не удалось удалить: %1", u"Could not delete: %1"};
inline constexpr Text restoreFailed{u"Не удалось вернуть: %1", u"Could not restore: %1"};
inline constexpr Text reasonGone{u"записи больше нет", u"the entry is gone"};
inline constexpr Text reasonBusy{u"история занята другой программой", u"another program is using the history"};
inline constexpr Text reasonNoAccess{u"нет доступа к файлу истории", u"no access to the history file"};
inline constexpr Text reasonDiskFull{u"на диске нет места", u"the disk is full"};
inline constexpr Text reasonDamaged{u"история повреждена", u"the history is damaged"};
inline constexpr Text reasonUnknown{u"неизвестная ошибка", u"unknown error"};

inline constexpr Text recordingOn{u"Запись включена", u"Recording is on"};
inline constexpr Text recordingPaused{u"Запись приостановлена", u"Recording is paused"};
inline constexpr Text recordingFails{u"Запись не работает: %1", u"Recording does not work: %1"};
inline constexpr Text notOnGnome{u"Запись на GNOME пока не поддерживается", u"Recording is not supported on GNOME yet"};
inline constexpr Text notOnThisDesktop{u"Запись на этом рабочем столе не поддерживается", u"Recording is not supported on this desktop"};
inline constexpr Text reasonRecorder{u"программа записи не запускается", u"the recording program does not start"};
inline constexpr Text pauseRecording{u"Приостановить запись", u"Pause recording"};
inline constexpr Text resumeRecording{u"Возобновить запись", u"Resume recording"};
inline constexpr Text menu{u"Меню", u"Menu"};
inline constexpr Text quit{u"Завершить Clip", u"Quit Clip"};
inline constexpr Text notRecorded{u"Не записано копий: %1 (%2).", u"Copies not recorded: %1 (%2)."};
inline constexpr Text tooLarge{u"слишком большие: %1", u"too large: %1"};
inline constexpr Text noAnswer{u"программа не ответила: %1", u"the program did not answer: %1"};
inline constexpr Text tooManyWaiting{u"не хватило памяти: %1", u"too many waiting: %1"};
inline constexpr Text savingFailed{u"ошибка сохранения: %1", u"saving failed: %1"};
inline constexpr Text recordedWithoutFormatting{u"Без оформления записано: %1.", u"Recorded without formatting: %1."};
inline constexpr Text copiedTooOften{u"Одна из программ меняла буфер обмена слишком часто, записано только последнее",
                                     u"A program changed the clipboard too often; only the last content was recorded"};

inline constexpr Text entriesAndSize{u"%1, %2", u"%1, %2"}; // 12 480 entries, 318 MB
inline constexpr Text keysSelect{u"выбор", u"select"};
inline constexpr Text keyCopy{u"копировать", u"copy"};
inline constexpr Text keyClear{u"очистить поиск", u"clear search"};
inline constexpr Text keyDelete{u"удалить", u"delete"};

} // namespace text

} // namespace clip::app
