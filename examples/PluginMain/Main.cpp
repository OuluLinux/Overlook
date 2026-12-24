// The external-main embedding shape, minimum effort (mgr task #35):
//   1. .upp uses: Overlook + your plugin pkg(s)   [see PluginMain.upp]
//   2. this file: one include + the macro         [nothing else]
// Your plugin packages register themselves via INITBLOCK RegisterOverlook-
// Plugin<T>() in their .icpp files; StartOverlook() runs them all at boot.
// DLL-useflag variant (library instead of exe) reuses this exact seam later.
#include <Overlook/OverlookEntry.h>

OVERLOOK_MAIN