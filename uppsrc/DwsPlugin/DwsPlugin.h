#ifndef _Dws_DwsPlugin_h_
#define _Dws_DwsPlugin_h_

#include <Core/Core.h>
#include <Overlook/PluginReg.h>   // the registration seam lives in the Overlook pkg

// ============================================================================
// The DecompWallStreet-side plugin (mgr task #36; route-3 external-dev shape
// per the PluginEmbeddingStrategy mgr memory, settled by Seppo 2026-12-24).
//
// CONTRACT (same as examples/DemoPlugin):
//   - This class exposes  static void Init();
//   - It is registered from DwsPlugin.icpp's INITBLOCK via
//     ::Overlook::RegisterOverlookPlugin<DwsPluginInit>();
//   - Init() runs ONCE per process inside Overlook::StartOverlook(), AFTER ini
//     setup + system bootstrap and BEFORE loader/dialog work. Keep it fast and
//     non-throwing -- a throwing plugin is named-skipped ("PLUGIN init refused")
//     and the session continues.
//
// WHY THIS PACKAGE EXISTS (Seppo, 2026-12-24):
//   We develop OUTSIDE the Overlook core (that belongs to the Overlook agent;
//   CollaborationRules mgr memory: same branch, never revert foreign edits).
//   Our code lives here as a plugin pkg + a wrapper-main pkg (uppsrc/DwsMain)
//   that embeds the Overlook pkg via OVERLOOK_MAIN. Payoff: the wrapper main
//   builds a NORMAL GUI exe with full debug symbols (.pdb beside it), so when
//   our plugin crashes we get real call stacks through dbg.exe instead of
//   address-only frames -- full debugging of plugin code inside Overlook,
//   today, before the DLL-useflag variant lands (tracked in the strategy).
//
// FUTURE CONTENT (not yet written -- deliberate empty skeleton first):
//   - Converted merged-EA modules (from C:\Users\sblo\DecompWallStreet
//     synthesis/merged_ea) adapted to Overlook compliance.
//   - Event/rate-decision advisories: consumer side of the FF calendar feed
//     (rate classifier + surprise tiers + gate windows; planning doc
//     Overlook tmp/24-rate-decision-gate-plan.md, private tier).
// ============================================================================

class DwsPluginInit {
public:
	static void Init() {
		// Smoke line proving OUR plugin ran through the registry inside a
		// full StartOverlook() session. Expected beside "PLUGINS loaded: N".
		Upp::Cout() << "DWSPLUGIN INIT OK\n";
	}
};

#endif