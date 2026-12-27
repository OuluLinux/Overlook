#ifndef _Overlook_VenueRegistry_h_
#define _Overlook_VenueRegistry_h_

#include "Common.h"

namespace Overlook {

// One discovered MetaTrader terminal data root (%APPDATA%\MetaQuotes\Terminal\<id>).
// Freshness/completeness metrics come from the terminal's own history\<provider>\
// *.hst files ONLY -- headers and tail records are streamed, whole-file contents
// are never materialized (chunked-decode discipline, doc §5/lab A2-A4).
//
// Moveable<> base follows the repo-wide convention (see TfPeriod/HstBar): it is
// the TAG this fork's container machinery trusts for memcpy-style relocation
// (Core/Topt.h is_trivially_relocatable -> is_base_of branch). Consequence to
// remember: any member that is a Vector<X> (user-defined move ctor deletes its
// copy ctor) makes THIS struct copy-deleted too -- so fill instances via the
// repo idiom `T& r = vec.Add(); /* fill fields */` and never add-by-lvalue-copy
// (HistoricalData.cpp Tick staging does the same).
struct VenueInfo : Moveable<VenueInfo> {
	String hash;           // terminal data-root directory name (32-hex MT id)
	String provider;       // richest history\<provider> folder ('' when none found)
	Vector<String> all_providers;
	String install_path;   // origin.txt first line (install dir), trimmed

	int    m1_files = 0;        // *.hst files whose header tf_min == 1
	int    other_tf_files = 0;  // *.hst files at higher timeframes
	int    unreadable = 0;      // *.hst files whose header could not be read
	int64  est_m1_bars = 0;     // estimated M1 bar count over m1_files (see .cpp)
	int64  newest_bar_epoch = 0;// exact newest M1 tail-record time (0 = not probed/failed)
	int64  newest_mtime = 0;    // newest .hst last-write time among ALL tf files (epoch s)

	bool   rpc_live = false;    // TCP connect 127.0.0.1:42000 succeeded
	bool   fs_live = false;     // TCP connect 127.0.0.1:42100 (RPC+100) succeeded
};

// Storage-v2 P1 (mgr tasks 17/18): headless discovery of broker venues.
// Scanning is pure file IO and runs BEFORE System init, like -hstinfo;
// the registry half persists confirmed venues + the explicitly chosen
// default broker into overlook.ini (same flat key=value style as the
// ResolveHstDir/start_time keys). There is NO implicit routing anywhere:
// SetDefault refuses with a named reason when the venue is unknown or
// unconfirmed -- silent cross-broker fallback is out of scope by decision
// D12 (doc §10).
class VenueRegistry {
public:
	// Task 17: enumerate terminal roots, rank by completeness (estimated M1
	// bars desc, freshness tiebreak), print the table to stdout and write the
	// audit stream to report_path ("" = console only). do_liveness gates the
	// two TCP probes so offline/headless contexts can skip them. The report
	// footer carries the saved registry state (task 18) so every scan shows
	// what is confirmed and which venue is the explicit default.
	static void ScanAndReport(const String& report_path, bool do_liveness = true);

	// ---- Task 18: confirm-once registry + explicit default broker --------
	// Persistence lives in tmp\overlook.ini next to the hst_dir/start_time
	// keys (flat key=value lines, ResolveHstDir precedent). Keys:
	//   venue_count=<N>
	//   venue.<i>.hash=<32-hex MT terminal id>
	//   venue.<i>.provider=<history provider folder, may be empty>
	//   venue.<i>.name=<user-chosen display label>
	//   default_venue=<hash>          (must reference a CONFIRMED entry)
	// Every mutation refuses with a NAMED reason instead of improvising --
	// the same doctrine as order routing (doc §10 D12: no silent reroute, no
	// implicit preference tiebreaks).
	struct Entry : Moveable<Entry> {   // relocation-tag convention applies to EVERY
		String hash, provider, name;   // Vector element type in this fork (build-proven)
	};
	static Vector<Entry> Load();
	static String GetDefault();       // "" when unset/unresolvable

	// G6 handoff seam (task 042): the origin.txt install directory of one
	// terminal root, decoded with the SAME reader the scan uses (ReadOriginTxt
	// in the .cpp -- UTF-16LE-with-BOM aware). "" + named `why` on any miss;
	// never throws, never dialogs. Used by ExternalEditor.cpp to find desktop
	// installs whose metaeditor64.exe sits in the INSTALL dir rather than the
	// %APPDATA% data root.
	static String OriginInstallDir(const String& terminal_id, String& why);
	static bool Confirm(const String& hash, const String& provider, const String& name, String& why);
	static bool Unconfirm(const String& hash, String& why);   // clears default if it was set
	static bool SetDefault(const String& hash, String& why);  // requires confirmed entry
	static bool UnsetDefault(String& why);
	static String RegistryDump();     // human block: entries + default marker
	static int64 NowEpoch();          // wall-clock seconds, for ops-log lines
	static String FormatEpoch(int64 epoch); // UTC-style ISO label shared with ops log

private:
	static String IniPath();          // GetOverlookFile("overlook.ini")
	static String GetDefaultRaw();    // default_venue key verbatim, no validity check
	static bool ValidHash(const String& s);
	static bool SafeField(const String& s);   // no '=' CR LF control chars
	static bool RewriteIni(const Vector<Entry>& entries, const String& def_hash);

private:
	struct RootScan : Moveable<RootScan> {   // same relocation-tag convention as TfPeriod above
		VenueInfo info;
	};
	static Vector<RootScan> ProbeRoots(bool do_liveness);
	static void ScanRoot(const String& root_name, const String& root_dir, RootScan& out, bool do_liveness);
	static void ScanProviderHistory(const String& hist_dir, VenueInfo& v);
	static bool ProbePort(int port);            // short-timeout localhost TCP connect
	static int64 FileTimeToEpoch(const FileTime& ft);
};

}

#endif