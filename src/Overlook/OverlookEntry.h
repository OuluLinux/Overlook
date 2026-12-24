#ifndef _Overlook_OverlookEntry_h_
#define _Overlook_OverlookEntry_h_

#include <CtrlLib/CtrlLib.h>   // GUI_APP_MAIN lives in the Ctrl layer (WinGuiA.h et al),
                               // NOT in Core -- the OVERLOOK_MAIN macro needs it expanded here

// ============================================================================
// Embedding entry point (PluginEmbeddingStrategy route 3, mgr memory
// 2026-12-24): Overlook must be startable from ONE static function so an
// EXTERNAL main package can embed the Overlook pkg as a plugin without the
// Overlook pkg carrying flagMAIN/GUI_APP_MAIN ownership of the process.
//
// External-dev repo shape (Seppo-settled):
//   their repo = [plugin pkg] + [NEW main pkg]
//   main pkg includes: Overlook pkg (no flagMAIN anymore) + their plugin pkg
//   (which registers via INITBLOCK { RegisterPlugin<...>(); } in .icpp)
//   their main pkg writes:  #define OVERLOOK_MAIN GUI_APP_MAIN { ... }
//   below -- or calls ::Overlook::StartOverlook() itself.
//
// StartOverlook() runs the FULL standard session: ini setup, loader window,
// every CLI/headless subcommand dispatch (-import/-diag/-s1rec/...), the
// GUI event loop when launched interactively, and identical teardown.
// It never returns until the session ends (same contract as the old
// GUI_APP_MAIN body it was extracted from, byte-for-byte).
//
// Build-shape follow-up (NOT yet implemented, tracked with the strategy):
// a DLL-useflag mainconfig variant should turn the same sources into a
// loadable library hostable by the Overlook main executable -- switching
// exe <-> dll stays a mainconfig flag change only.
// ============================================================================

namespace Overlook {

	// Full application entry: parses the command line itself (CommandLine()),
	// boots system+loader, dispatches headless modes or runs the GUI event
	// loop, tears down before returning. Callable exactly once per process.
	void StartOverlook();

} // namespace Overlook

// Convenience for external MAIN packages: drop-in replacement for a local
// GUI_APP_MAIN block. Requires the includer's mainconfig to carry the U++
// GUI app machinery (it does by default for GuiTop/main packages).
#define OVERLOOK_MAIN GUI_APP_MAIN { ::Overlook::StartOverlook(); }

#endif