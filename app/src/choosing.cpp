#include "choosing.hpp"

namespace clip::app {

Form Choosing::form(bool withShift) const
{
    if (isPlain)
        return withShift ? Form::Whole : Form::PlainIfPossible;
    return withShift ? Form::Plain : Form::Whole;
}

ChoiceWords choiceWords(const Choosing& choosing, bool canPaste, const QString& program, const Wording& wording)
{
    const bool isPlain = choosing.isPlain;
    const QString enter = !canPaste      ? wording(isPlain ? text::keyCopyPlain : text::keyCopy)
                        : program.isEmpty() ? wording(isPlain ? text::keyPastePlain : text::keyPaste)
                                            : wording(isPlain ? text::keyPasteIntoPlain : text::keyPasteInto, program);
    return {enter, wording(isPlain ? text::keyFormatted : text::keyPlain)};
}

} // namespace clip::app
