// Putting a folder's pin on the taskbar for the editor. It is done in here, in Explorer, because a pin
// asked for by any other program waits until the user answers a prompt. Since version 24H2 the editor has Windows ask the
// user about a new one (open\pinask.h), and only asks for it here where Windows cannot do that. So only ever a pin of one of
// the user's own folders is made: whoever can send our window a message gets no more than that.
#pragma once
#include <windows.h>

#include <string>

#include "../common/product.h"

namespace tbf::pins {

struct Result {
    PinOutcome outcome;
    HRESULT error;  // Windows' own, if there was one

    // Whether it may well go right a moment later. A program that looks through every file as it is written, as those
    // against viruses do, has the ones the editor has just written to itself for a while.
    bool Passing() const;
};

// Puts `shortcut` on the taskbar: in the place of the pinned shortcut `replaces`, or at the end if that
// is empty. Refused unless the identity is one of a folder in the configuration, the shortcut carries
// it and starts our own stub, and what it replaces is that folder's too. Call on a single-threaded
// apartment.
//
// Which pin to replace is for the caller to find. Reading Windows' list of pins keeps a block of memory
// for every pin, every time, in Windows' own code, so it is never read in Explorer.
Result Put(const std::wstring& appId, const std::wstring& shortcut, const std::wstring& replaces,
           const std::wstring& moduleDirectory, const std::wstring& dataDirectory);

}  // namespace tbf::pins
