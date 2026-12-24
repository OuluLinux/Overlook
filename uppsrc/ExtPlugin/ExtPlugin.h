#ifndef _ExtPlugin_ExtPlugin_h_
#define _ExtPlugin_ExtPlugin_h_

#include <Core/Core.h>
#include <Overlook/PluginReg.h>   // the registration seam lives in the Overlook pkg

// ============================================================================
// The external C++ plugin package (mgr task #36; route-3 external-dev shape
// per the PluginEmbeddingStrategy mgr memory, settled by Seppo 2026-12-24;
// generic naming per Seppo 2026-12-24 -- no product branding in package
// names).
//
// CONTRACT (same as examples/DemoPlugin):
//   - This class exposes  static void Init();
//   - It is registered from ExtPlugin.icpp's INITBLOCK via
//     ::Overlook::RegisterOverlookPlugin<ExtPluginInit>();
//   - Init() runs ONCE per process inside Overlook::StartOverlook(), AFTER ini
//     setup + system bootstrap and BEFORE loader/dialog work. Keep it fast and
//     non-throwing -- a throwing plugin is named-skipped ("PLUGIN init refused")
//     and the session continues.
//
// WHY THIS PACKAGE EXISTS (Seppo, 2026-12-24):
//   We develop OUTSIDE the Overlook core (that belongs to the Overlook agent;
//   CollaborationRules mgr memory: same branch, never revert foreign edits).
//   Our code lives here as a plugin pkg + a wrapper-main pkg (uppsrc/
//   ExtPluginMain) that embeds the Overlook pkg via OVERLOOK_MAIN. Payoff:
//   the wrapper main builds a NORMAL GUI exe with full debug symbols (.pdb
//   beside it), so when our plugin crashes we get real call stacks through
//   dbg.exe instead of address-only frames -- full debugging of plugin code
//   inside Overlook, today, before the DLL-useflag variant lands (tracked in
//   the strategy).
//
// CONTENT POLICY (Seppo, 2026-12-24):
//   Generic C++ plugin code ONLY. No domain branding, no product names, no
//   reverse-engineering or provenance talk -- Overlook acks plain external
//   C++ plugins, nothing more specific than that. This skeleton stays
//   deliberately empty of feature content; anything real lands here per
//   future tasks.
// ============================================================================

class ExtPluginInit {
public:
	static void Init() {
		// Smoke line proving OUR plugin ran through the registry inside a
		// full StartOverlook() session. Expected beside "PLUGINS loaded: N".
		Upp::Cout() << "EXTPLUGIN INIT OK\n";
	}
};

#endif