#ifndef _DemoPlugin_DemoPlugin_h_
#define _DemoPlugin_DemoPlugin_h_

#include <Core/Core.h>
#include <Overlook/PluginReg.h>   // the registration seam lives in the Overlook pkg

// The plugin side of the embedding contract (PluginReg.h in the Overlook pkg):
// a class exposing  static void Init();  registered from DemoPlugin.icpp's
// INITBLOCK. Init() runs once per process inside StartOverlook(), before any
// loader/dialog work. Keep it fast and non-throwing -- a throwing plugin is
// named-skipped and the session continues.
class DemoPluginHello {
public:
	static void Init() {
		Upp::Cout() << "DEMOPLUGIN INIT OK\n";
	}
};

#endif