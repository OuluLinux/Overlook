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
#ifndef PLATFORM_WIN32
#include <time.h>
#endif
using namespace Upp;

namespace Overlook {
using namespace libmt;

// Local-time audit-header stamp "YYYY-MM-DD HH:MM:SS" (NUL-terminated).
// Replaces the raw SYSTEMTIME/GetLocalTime/wsprintfA snippets in the bench/audit
// headers so OverlookCore also compiles on POSIX (task 044, phase 16); the
// Windows path keeps the original Win32 calls, so output stays byte-identical.
inline void LocalTimeAuditStamp(char *buf, int buf_size) {
#ifdef PLATFORM_WIN32
	SYSTEMTIME st;
	GetLocalTime(&st);
	wsprintfA(buf, "%04d-%02d-%02d %02d:%02d:%02d",
	          st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
#else
	time_t t = time(NULL);
	struct tm lt;
	localtime_r(&t, &lt);
	snprintf(buf, buf_size, "%04d-%02d-%02d %02d:%02d:%02d",
	         lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday,
	         lt.tm_hour, lt.tm_min, lt.tm_sec);
#endif
}

}

#endif