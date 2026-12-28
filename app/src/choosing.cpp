#include "choosing.hpp"

namespace clip::app {

Form Choosing::form(bool withShift) const
{
    if (isPlain)
        return withShift ? Form::Whole : Form::PlainIfPossible;
    return withShift ? Form::Plain : Form::Whole;
}

} // namespace clip::app
