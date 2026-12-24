#ifndef _OverlookCore_Overlook_h_
#define _OverlookCore_Overlook_h_

// House-rule base header for the OverlookCore pkg (name mirrors the GUI pkg's
// Overlook.h on purpose: every moved TU's first-line #include "Overlook.h"
// resolves to THIS file inside the package dir, unchanged -- while GUI-pkg TUs
// keep resolving to src/Overlook/Overlook.h with the full CtrlLib stack).
//
// Provides exactly the non-GUI prologue the core data path needs: Core types,
// libmt (MetaTrader/Brokerage protocol), and the Overlook namespace opening.
// NO CtrlLib/Draw/Painter here -- that is the whole point of this package
// (Seppo 2026-12-24: console tools must not drag the GUI stack recursively).

#include <Core/Core.h>
#include <plugin/libmt/libmt.h>
using namespace Upp;

namespace Overlook {
using namespace libmt;
}

#endif