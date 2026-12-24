// ============================================================================
// The external-main embedding shape (mgr task #36; route 3 of the
// PluginEmbeddingStrategy, seam shipped by mgr task #35; generic naming per
// Seppo 2026-12-24 -- no product branding):
//   1. .upp uses: Overlook + our plugin pkg(s)   [see ExtPluginMain.upp]
//   2. this file: one include + the macro         [nothing else]
//
// ExtPlugin registers itself via INITBLOCK RegisterOverlookPlugin<T>() in its
// .icpp; Overlook::StartOverlook() runs all registered plugins at boot, after
// ini/system bootstrap and before loader/dialog work. StartOverlook() owns the
// FULL standard session (CLI/headless dispatch, GUI event loop, teardown) and
// never returns until the session ends -- same contract as the original
// GUI_APP_MAIN body it was extracted from, byte-for-byte.
//
// DEBUGGING DISCIPLINE (why this wrapper exists):
//   Build output dirs keep exe + .pdb together; copy the .pdb next to any
//   copied .exe, else dbg.exe stacks resolve to addresses only. Release for
//   results/runs; rebuild debug when diagnosing a crash and reproduce under
//   dbg.exe for symbolized call stacks (Seppo's standing rule).
//
// DLL-useflag variant (library instead of exe, loadable by the Overlook main
// executable) is NOT yet implemented upstream -- switching shapes later is a
// mainconfig flag change only, per the strategy note.
// ============================================================================
#include <Overlook/OverlookEntry.h>

OVERLOOK_MAIN