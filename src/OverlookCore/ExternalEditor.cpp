#include "Overlook.h"
#include "Common.h"
#include "VenueRegistry.h"
#include "ExternalEditor.h"

#ifdef PLATFORM_WIN32
#include <windows.h>   // ShellExecuteW launch + APPDATA env read; mirrors VenueRegistry.cpp
#endif

namespace Overlook {

using namespace Upp;

// The executable name is fixed by MetaQuotes packaging on every install seen
// so far (desktop + portable Weltrade builds). 32-bit installs still ship the
// same name; only the folder differs, and origin.txt gives us that folder.
static const char *kMetaEditorExe = "metaeditor64.exe";

// Fork quirks: Vector<> has no Find<>/RemoveItem members and there is no
// free IsDirectory() -- small local replacements below.
static int IndexOf(const Vector<String>& v, const String& s) {
	for (int i = 0; i < v.GetCount(); i++)
		if (v[i] == s)
			return i;
	return -1;
}

static bool DirExists(const String& path) {
	// A wildcard search that OPENS over "<path>\*" proves <path> exists as
	// a directory (an existing file or a missing path fails to open).
	FindFile ff(AppendFileName(path, "*"));
	return (bool)ff;
}

static bool HasSpace(const String& s) {
	for (int i = 0; i < s.GetCount(); i++)
		if (s[i] == ' ')
			return true;
	return false;
}

// ---------------------------------------------------------------------------
// APPDATA (raw Win32, ASCII-filtered) -- same pattern as VenueRegistry.cpp's
// private copy: this fork exposes no env API, and PushNotification/Win32.cpp
// reads environment the same raw way. Profile paths in practice are ASCII.
// ---------------------------------------------------------------------------
#ifdef PLATFORM_WIN32
static String GetAppDataForEditor() {
	wchar_t buf[32768];
	DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, 32767);
	if (n == 0 || n > 32767)
		return String();
	String s;
	for (DWORD i = 0; i < n; i++)
		if (buf[i] < 128)
			s += (char)buf[i];
	return s;
}
#endif

String FindMetaEditorPath(String& why) {
	why.Clear();

	// --- (a) explicit config override -------------------------------------
	// Refuse-by-named-reason when set-but-missing: an operator who typed a
	// path expects THAT binary; silently probing elsewhere would mask their
	// typo instead of naming it (VenueRegistry/order-routing doctrine).
	String cfg = Config::metaeditor_path;   // fork: no TrimWs -- TrimBoth is the whitespace trimmer here
	if (!TrimBoth(cfg).IsEmpty()) {
		String p = TrimBoth(cfg);
		if (FileExists(p))
			return p;
		why << "config override '" << p << "' does not exist; refusing (no silent fallback past an explicit override)";
		return String();
	}

	// --- (b) terminal-folder scan ------------------------------------------
#ifdef PLATFORM_WIN32
	String appdata = GetAppDataForEditor();
	String basescan = AppendFileName(AppendFileName(appdata, "MetaQuotes"), "Terminal");
	if (!appdata.IsEmpty() && DirExists(basescan)) {
		// Probe order inside the scan: registry default venue FIRST (the
		// broker Overlook defaults to must win on multi-terminal boxes), then
		// every other 32-hex terminal root alphabetically for determinism.
		Vector<String> ids;
		FindFile ff(AppendFileName(basescan, "*"));
		while (ff) {
			if (ff.IsFolder()) {
				String id = ff.GetName();
				// Terminal ids are exactly 32 hex chars (VenueRegistry.cpp
				// kTermIdLen convention) -- anything else under Terminal\ is
				// noise (logs, crash dumps) and skipped.
				if (id.GetCount() == 32)
					ids.Add(id);
			}
			ff.Next();
		}
		Sort(ids);
		String def = VenueRegistry::GetDefault();
		int di = IndexOf(ids, def);
		if (di > 0) {   // rotate the default venue to front (di==0 already there)
			String h = ids[di];
			ids.Remove(di);
			ids.Insert(0, h);
		}
		for (int i = 0; i < ids.GetCount(); i++) {
			String root = AppendFileName(basescan, ids[i]);
			// (b1) direct exe inside the data root (portable layout)
			String direct = AppendFileName(root, kMetaEditorExe);
			if (FileExists(direct))
				return direct;
			// (b2) desktop layout: origin.txt first line = install dir
			String inst = VenueRegistry::OriginInstallDir(ids[i], why);
			if (!inst.IsEmpty()) {
				String cand = AppendFileName(inst, kMetaEditorExe);
				if (FileExists(cand))
					return cand;
				why << "origin install dir of " << ids[i] << " lacks " << kMetaEditorExe << "; ";
			}
		}
		if (ids.IsEmpty())
			why << "no terminal roots found under " << basescan << "; ";
		else
			why << "no " << kMetaEditorExe << " in any of " << ids.GetCount() << " terminal root(s); ";
	}
	else {
		why << "terminal base not found (" << basescan << "); ";
	}
#else
	why << "platform has no launch route in this fork yet; ";
#endif

	// --- (c) PATH probe ----------------------------------------------------
	// Last resort: honor whatever the OS shell itself would find. Keeps
	// portable-install users working without touching config.
	{
		String pathenv;
#ifdef PLATFORM_WIN32
		wchar_t pbuf[32768];
		DWORD pn = GetEnvironmentVariableW(L"PATH", pbuf, 32767);
		if (pn > 0 && pn <= 32767) {
			for (DWORD i = 0; i < pn; i++)
				if (pbuf[i] < 128)
					pathenv += (char)pbuf[i];
		}
#endif
		int semi = 0;
		while (semi <= pathenv.GetCount()) {
			int next = semi;
			while (next < pathenv.GetCount() && pathenv[next] != ';')
				next++;
			String dir = pathenv.Mid(semi, next - semi);
			if (!dir.IsEmpty() && FileExists(AppendFileName(dir, kMetaEditorExe)))
				return AppendFileName(dir, kMetaEditorExe);
			semi = next + 1;
		}
		why << kMetaEditorExe << " not on PATH either";
	}
	return String();
}

bool OpenInMetaEditor(const String& what) {
	String why;
	String exe = FindMetaEditorPath(why);
	if (exe.IsEmpty()) {
		// Refusal discipline: named reason to both sinks, never a dialog.
		Cerr() << "metaeditor refuse(" << what << "): " << why << "\n";
		ReleaseLog("METAEDITOR refuse(" + what + "): " + why);
		return false;
	}
#ifdef PLATFORM_WIN32
	// CreateProcessW is the launch route proven in this fork's own tree
	// (dbg/VsAdapter.cpp uses the exact same call shape); there is no
	// Core-level Exec here and a first attempt at ShellExecuteW did not
	// resolve in Overlook TUs despite windows.h pulling shellapi.h.
	// House-style String -> wide: ToWString(). Quote the command line when
	// the located path contains spaces ("Program Files" installs).
	String cmd = HasSpace(exe) ? "\"" + exe + "\"" : exe;
	WString wcmd = cmd.ToWString();
	WString wcwd = GetFileDirectory(exe).ToWString();
	Vector<WCHAR> cmdline, cwd;
	for (int i = 0; i < wcmd.GetCount(); i++)
		cmdline.Add(wcmd[i]);
	cmdline.Add(0);
	const wchar_t *cw = NULL;
	if (!wcwd.IsEmpty()) {   // VsAdapter passes Vector<wchar>::begin() the same way
		for (int i = 0; i < wcwd.GetCount(); i++)
			cwd.Add(wcwd[i]);
		cwd.Add(0);
		cw = &cwd[0];
	}
	STARTUPINFOW si = {};
	PROCESS_INFORMATION pi = {};
	BOOL ok = CreateProcessW(NULL, cmdline.begin(), NULL, NULL, FALSE, 0,
	                         NULL, cw, &si, &pi);
	if (!ok) {
		DWORD err = GetLastError();
		Cerr() << "metaeditor spawn fail(" << what << "): CreateProcessW failed gle=" << err << "\n";
		ReleaseLog("METAEDITOR spawn fail(" + what + "): CreateProcessW gle=" + IntStr(err));
		return false;
	}
	// The process keeps running after we drop the handles -- MetaEditor is
	// launched detached, exactly like MT4 hands off to itself.
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
#else
	// FindMetaEditorPath already refused on non-Win32 (named platform reason
	// prepended by the scan stage), so the shared refusal line covers both.
	Cerr() << "metaeditor refuse(" << what << "): " << why << "\n";
	ReleaseLog("METAEDITOR refuse(" + what + "): " + why);
	return false;
#endif
	ReleaseLog("METAEDITOR launched(" + what + "): " + exe);
	return true;
}

}