#ifndef _Overlook_PluginReg_h_
#define _Overlook_PluginReg_h_

#include <Core/Core.h>

// ============================================================================
// Minimal external-plugin registration seam (mgr task #35; Pattern per
// Seppo's PluginEmbeddingStrategy route 3):
//
//   An external PLUGIN package registers itself from its .icpp file:
//
//       INITBLOCK { ::Overlook::RegisterOverlookPlugin<MyPlugin>(); }
//
//   where MyPlugin exposes  static void Init();  (called once per process
//   after the ini file + system bootstrapping, BEFORE loader/dialog work).
//   No linker manifest, no descriptor tables, no import library games: the
//   static-initializer chain does the registration, the same way U++ image
//   maps and INITBLOCK blocks already do throughout the tree.
//
//   The MAIN package (see examples/PluginMain) only needs to include the
//   Overlook pkg and the plugin pkg(s) in its .upp -- compilation of the
//   plugin's .icpp into the binary IS the linkage. DLL-useflag builds later
//   reuse this exact seam behind a dynamic-loader shim.
//
// Header-only ON PURPOSE: zero .upp/file-list churn in the Overlook pkg and
// unity-build safe (function-local static storage, no file-scope names that
// could collide under BLITZ concatenation).
// ============================================================================

// SCOPE-INDEPENDENT ON PURPOSE: consumer packages include this header from
// GLOBAL scope (see examples/DemoPlugin), where bare Array/Mutex/Cout would
// NOT resolve (they live in namespace Upp). Every Core type below is fully
// qualified Upp:: so the header parses identically anywhere. The registry
// itself stays in the GLOBAL ::Overlook namespace -- wrapping it in
// NAMESPACE_UPP instead would create a second Upp::Overlook that collides
// with ::Overlook wherever `using namespace Upp` is in effect (C2872
// ambiguous-symbol on main.cpp's `using namespace Overlook`).
namespace Overlook {

	typedef void (*PluginInitFn)();

	// Registry storage: Array<> per the container rule (reference stability,
	// no relocation constraints); guard mutex because INITBLOCK execution
	// order vs future multi-threaded loaders is unspecified.
	inline Upp::Array<PluginInitFn>& OverlookPluginFns() {
		static Upp::Array<PluginInitFn> fns;
		return fns;
	}

	inline Upp::Mutex& OverlookPluginLock() {
		static Upp::Mutex m;
		return m;
	}

	// Call this ONCE per process, early in the session (StartOverlook does).
	// Each registered Init() runs in registration order; a throwing plugin
	// must not take the session down with it (named skip, session continues).
	inline void RunOverlookPlugins() {
		Upp::Mutex::Lock lock(OverlookPluginLock());
		for (int i = 0; i < OverlookPluginFns().GetCount(); i++) {
			try {
				OverlookPluginFns()[i]();
			}
			catch (...) {
				Upp::Cout() << "PLUGIN init refused (threw) index=" << i << "\n";
			}
		}
		if (!OverlookPluginFns().IsEmpty())
			Upp::Cout() << "PLUGINS loaded: " << OverlookPluginFns().GetCount() << "\n";
	}

	// Template registration entry -- external packages call THIS from their
	// INITBLOCK. T must expose: static void Init();
	template <class T>
	void RegisterOverlookPlugin() {
		Upp::Mutex::Lock lock(OverlookPluginLock());
		OverlookPluginFns().Add(&T::Init);
	}

} // namespace Overlook

#endif