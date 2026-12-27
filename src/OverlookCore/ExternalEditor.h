#ifndef _Overlook_ExternalEditor_h
#define _Overlook_ExternalEditor_h

#include "Common.h"

namespace Overlook {

// ---------------------------------------------------------------------------
// G6 handoff seam -- task 042 (scope ruling: tmp/27-g5-graph-objects-design.md
// section 7, 2026-12-27). MetaEditor is a SEPARATE APPLICATION in MT4's own
// architecture; Overlook deliberately does NOT replicate its window/menu
// furniture (that stays parked under F3's MQ4 compiler outcome). The one
// present-tense value of the me.* family is LAUNCHING the real editor at the
// model's attachment rows -- Tools > "MetaQuotes Language Editor" (model id
// tools.mqlEditor, accel F4) and Navigator context "Create in MetaEditor"
// (model id navctx.createInMetaEditor; Navigator has no context handler yet,
// so that row waits for whoever stubs menu.navigatorContext).
//
// Everything here refuses with a NAMED reason through ReleaseLog/Cerr only --
// NEVER a modal dialog (the -noaskdialogs automation discipline from
// 2026-12-25 applies to every app-layer interaction, launches included).
// ---------------------------------------------------------------------------

// Locate the installed MetaEditor executable WITHOUT launching it. Search
// order is the ruled sequence (section 7):
//   (a) Config::metaeditor_path explicit override -- if set but pointing at
//       a missing file this REFUSES loudly rather than silently falling
//       through (explicit config must not be ignored; refuse-by-named-reason
//       doctrine, same as VenueRegistry/order routing).
//   (b) Terminal-folder scan: %APPDATA%\MetaQuotes\Terminal\<32-hex id>\ --
//       direct metaeditor64.exe first (portable installs), then each root's
//       origin.txt install directory + \metaeditor64.exe (desktop installs).
//       The registry default venue (VenueRegistry::GetDefault) is probed
//       FIRST so multi-terminal boxes prefer the broker Overlook defaults to.
//   (c) PATH environment probe.
// On success returns the full path and leaves `why` empty; on refusal returns
// "" and fills `why` with the named reason chain (each stage appended).
String FindMetaEditorPath(String& why);

// Launch helper wired to the menu rows. `what` is a short human label of the
// calling attachment ("Tools > MetaQuotes Language Editor", ...) used ONLY in
// the log lines so ops can tell which entry fired. Returns false on any
// refusal or failed spawn; logs every outcome via ReleaseLog (+ Cerr when
// refusing). Never dialogs. Non-Win32 platforms have no launch route in this
// fork yet -- they always refuse with a named platform reason (documented
// limit, section 8 notes).
bool OpenInMetaEditor(const String& what);

}

#endif