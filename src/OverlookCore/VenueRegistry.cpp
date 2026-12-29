#include "Overlook.h"
#include "HistoricalData.h"
#include "VenueRegistry.h"

#ifdef PLATFORM_WIN32
#include <windows.h>   // APPDATA env read (GetEnvironmentVariableW); mirrors HistoricalData.cpp
#endif

#include <cstdio>
#include <cstring>
#include <ctime>   // NowEpoch POSIX branch

namespace Overlook {

using namespace Upp;

// ---------------------------------------------------------------------------
// Discovery constants (doc §10 / mgr task 17)
// ---------------------------------------------------------------------------

// Observed Weltrade v401 .hst layout (documented in HistoricalData.h next to
// HstFile::Parse): first bar record at byte 148, stride 60 bytes (u64 time +
// 4x f64 OHLC + f64 vol + 12 trailing zero bytes). The scan ESTIMATES bar
// counts from file size with these constants -- ranking only, never used for
// data decisions -- so a header-layout drift can misrank but cannot corrupt
// anything. Exact counts remain available via HstFile::Inventory (-hstinfo).
static const int64 kHstFirstRecord = 148;
static const int64 kHstStride      = 60;

// Liveness probe targets (doc §10): RPC family base :42000; the file-server
// port is RPC+100 per DataBridgeCommon.cpp:218 (mt.GetPort()+100). Probing is
// HOST-GLOBAL, not per terminal: MT4's config\servers.ini is a binary blob
// (verified 2026-12-22: first bytes 91 01 00 00, no text form), so per-terminal
// configured ports are not recoverable without parsing that format. Same two
// values therefore repeat on every row and the report says so explicitly.
static const int kRpcProbePort = 42000;
static const int kFsProbePort  = 42100;
static const int kProbeTimeoutMs = 750;

// History subfolders that are MetaTrader INTERNAL buckets rather than broker
// server datasets. Verified live 2026-12-22 under Terminal\92DAB...\history:
// only 'Weltrade-Demo' (708 *.hst) plus 'default' (8 *.hst) held files; the
// rest were empty. 'default' holds chart-default symbol histories, not venue
// data, so it is EXCLUDED from metrics but still listed in the audit stream.
static bool IsMetaQuotesInternalBucket(const String& name) {
	return name == "default" || name == "deleted" || name == "downloads"
	    || name == "mailbox"  || name == "signals"  || name == "symbolsets";
}

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

// int64 -> text WITHOUT depending on Format()'s vararg width semantics in
// this fork (repo precedent casts (int64) into %d slots; bars totals can one
// day cross 2^31). snprintf is unambiguous and cheap here.
static String I64s(int64 v) {
	char buf[24];
	snprintf(buf, sizeof(buf), "%lld", (long long)v);
	return String(buf);
}

// Right-padded field for the aligned table columns.
static String PadR(const String& s, int w) {
	if ((int)s.GetCount() >= w)
		return s;
	String r = s;
	while ((int)r.GetCount() < w)
		r += ' ';
	return r;
}

static String TrimWs(String s) {
	while (!s.IsEmpty() && (s[0] == ' ' || s[0] == '\t' || s[0] == '\r' || s[0] == '\n'))
		s = s.Mid(1);
	while (!s.IsEmpty()) {
		char c = s[s.GetCount() - 1];
		if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
			break;
		s.Left(s.GetCount() - 1);
	}
	return s;
}

int64 VenueRegistry::FileTimeToEpoch(const FileTime& ft) {
	// FILETIME: 100ns ticks since 1601-01-01, split u32 low/high. Years past
	// ~1601+425 overflow dwLowDateTime alone (2026-era values need the high
	// word), so BOTH halves must be combined -- first cut guarded on
	// dwHighDateTime==0 and silently zeroed every modern timestamp (caught in
	// p1 verification run 2026-12-22: newestFileMT showed '-' while tail-read
	// bar times proved the files current).
	int64 ticks;
#ifdef PLATFORM_WIN32
	ticks = ((int64)ft.dwHighDateTime << 32) | (uint32)ft.dwLowDateTime;
#else
	// POSIX U++ FileTime wraps time_t seconds (Path.h) -- widen to 100ns ticks.
	ticks = (int64)ft.ft * 10000000LL;   // task 044: Win32 layout was hardcoded
#endif
	if (ticks <= 0)
		return 0;
	return ticks / 10000000 - 11644473600LL;
}

// origin.txt reader: MetaQuotes writes these as UTF-16LE WITH BOM on current
// builds (verified live 2026-12-22: bytes FF FE then 'C',0x3A,0x00... for
// "C:\Program Files (x86)\MT4 Weltrade"). Stream::GetLine stops at the first
// NUL byte, so a naive read yields just the BOM + first letter. Decode the
// full buffer here: strip either BOM flavour, then for UTF-16 keep the low
// byte of every code unit (profile/install paths are ASCII in practice; any
// non-ASCII unit would lose its high half -- acceptable for a discovery
// label and noted here rather than silently elsewhere).
static String ReadOriginTxt(const String& path) {
	FileIn in(path);
	if (!in.IsOpen())
		return String();
	int64 sz = in.GetSize();
	if (sz <= 0 || sz > 65536)
		return String();
	// Fixed stack buffer, NOT String::SetCount -- this fork's SetCount only
	// SHRINKS (memory catalog gotcha), so pre-sizing an empty String would
	// leave Begin() dangling. 64 KiB is far beyond any origin.txt reality.
	char buf[65536];
	int got = in.Get(buf, sizeof(buf));
	if (got <= 0)
		return String();
	const byte* b = (const byte*)buf;
	int n = got;
	int start = 0;
	bool utf16 = false;
	if (n >= 2 && b[0] == 0xFF && b[1] == 0xFE) { utf16 = true; start = 2; }
	else if (n >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) { start = 3; }

	String out;
	if (utf16) {
		for (int i = start; i + 1 < n; i += 2) {
			byte lo = b[i]; // high byte discarded per the ASCII assumption above
			if (lo == 0 || lo == '\r' || lo == '\n')
				break;      // end-of-line sentinel inside the wide encoding
			out += (char)lo;
		}
	} else {
		for (int i = start; i < n; i++) {
			byte c = b[i];
			if (c == 0 || c == '\r' || c == '\n')
				break;
			out += (char)c;
		}
	}
	return TrimWs(out);
}

String VenueRegistry::FormatEpoch(int64 epoch) {
	if (epoch <= 0)
		return "-";
	// Time epoch arithmetic saturates at int range (year 2038 problem); all
	// values seen here are 2014..2027-era market timestamps. Anything beyond
	// INT_MAX would be garbage input anyway -- clamp loudly instead of wrapping.
	if (epoch > 2147483647LL)
		return "(overflow)";
	Time tt = Time(1970, 1, 1) + (int)epoch;
	// Fork Core bug: conversions adjacent to alpha literals garble ("<N/A 'dT'>"); T/Z kept outside Format.
	return Format("%04d-%02d-%02d", tt.year, tt.month, tt.day) + "T"
	     + Format("%02d:%02d", tt.hour, tt.minute) + "Z";
}

#ifdef PLATFORM_WIN32
// APPDATA without the platform layer's env API (this fork exposes none --
// PushNotification/Win32.cpp reads it the same raw-Win32 way). Profile paths
// on this machine are ASCII; non-ASCII code points would be dropped by this
// filter, which is acceptable for a discovery path and surfaced by the caller
// when the resolved base directory turns out not to exist.
static String GetAppDataAscii() {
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

String VenueRegistry::OriginInstallDir(const String& terminal_id, String& why) {
	why.Clear();
#ifdef PLATFORM_WIN32
	String appdata = GetAppDataAscii();
	if (appdata.IsEmpty()) {
		why = "APPDATA env not readable";
		return String();
	}
	if (!ValidHash(terminal_id)) {
		why = "not a 32-hex terminal id ('" + terminal_id + "')";
		return String();
	}
	String origin = AppendFileName(AppendFileName(AppendFileName(appdata, "MetaQuotes"),
	                   AppendFileName("Terminal", terminal_id)), "origin.txt");
	String inst = ReadOriginTxt(origin);
	if (inst.IsEmpty()) {
		why = "no readable origin.txt under " + origin;
		return String();
	}
	// Fork has no free IsDirectory() -- attribute probe in the VsAdapter
	// Vector<wchar_t> idiom (windows.h is already in via PLATFORM_WIN32).
	WString wins = inst.ToWString();
	Vector<WCHAR> wbuf;
	for (int i = 0; i < wins.GetCount(); i++)
		wbuf.Add(wins[i]);
	wbuf.Add(0);
	DWORD attr = GetFileAttributesW(&wbuf[0]);
	if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
		why = "origin.txt names a missing install dir ('" + inst + "')";
		return String();
	}
	return inst;
#else
	why = "platform has no APPDATA route";
	return String();
#endif
}

bool VenueRegistry::ProbePort(int port) {
	TcpSocket sock;
	sock.Timeout(kProbeTimeoutMs);
	if (!sock.Connect("127.0.0.1", port))
		return false;
	sock.Close();
	return true;
}

// ---------------------------------------------------------------------------
// Per-root scan
// ---------------------------------------------------------------------------

void VenueRegistry::ScanProviderHistory(const String& hist_dir, VenueInfo& v) {
	FindFile ff(AppendFileName(hist_dir, "*"));
	while (ff) {
		if (!ff.IsFolder()) {
			ff.Next();
			continue;
		}
		String pname = ff.GetName();
		String pdir  = ff.GetPath();

		// Does this folder hold ANY direct *.hst? MetaQuotes drops empty
		// internal buckets everywhere; requiring >=1 file keeps the provider
		// list to real dataset folders.
		bool has_hst = false;
		{
			FindFile probe(AppendFileName(pdir, "*.hst"));
			has_hst = (bool)probe;
		}
		if (!has_hst) {
			ff.Next();
			continue;
		}

		v.all_providers.Add(pname);
		if (IsMetaQuotesInternalBucket(pname)) {
			ff.Next(); // listed for transparency, excluded from metrics
			continue;
		}

		// Real venue dataset: measure it.
		FindFile fh(AppendFileName(pdir, "*.hst"));
		while (fh) {
			String fpath = fh.GetPath();
			int64 len = fh.GetLength();
			int64 mtime = FileTimeToEpoch(fh.GetLastWriteTime());
			if (mtime > v.newest_mtime)
				v.newest_mtime = mtime;

			String sym;
			int tf_min = 0;
			if (!HstFile::ReadHeader(fpath, sym, tf_min)) {
				v.unreadable++;
				fh.Next();
				continue;
			}
			if (tf_min == 1) {
				v.m1_files++;
				int64 bars = (len - kHstFirstRecord) / kHstStride;
				if (bars > 0) {
					v.est_m1_bars += bars;
					// Exact freshness from the LAST record region. Preallocated
					// .hst capacity often exceeds written bars, so gate the tail
					// read plausibly: epoch within [year-2000, newest file mtime
					// + 1 day]. Zero/garbage tails fail the gate and fall back to
					// the mtime column instead of poisoning 'newest'.
					int64 off = kHstFirstRecord + kHstStride * (bars - 1);
					FileIn tin(fpath);
					if (tin.IsOpen()) {
						tin.Seek(off);
						int64 t = 0;
						if (tin.Get(&t, (int)sizeof(t)) == (int)sizeof(t)
							&& t > 946684800 // 2000-01-01 UTC
							&& (v.newest_mtime <= 0 || t <= v.newest_mtime + 86400)) {
							if (t > v.newest_bar_epoch)
								v.newest_bar_epoch = t;
						}
					}
				}
			} else {
				v.other_tf_files++;
			}
			fh.Next();
		}
		ff.Next();
	}

	// Primary provider for the single-row-per-terminal table: prefer an
	// explicit Weltrade match (known install on this host), else the first
	// qualifying dataset folder. The audit stream lists ALL providers either
	// way, so nothing hides behind this choice.
	if (!v.all_providers.IsEmpty()) {
		v.provider = v.all_providers[0];
		for (int i = 0; i < v.all_providers.GetCount(); i++)
			if (v.all_providers[i] == "Weltrade-Demo") {
				v.provider = v.all_providers[i];
				break;
			}
	}
}

void VenueRegistry::ScanRoot(const String& root_name, const String& root_dir, RootScan& out, bool do_liveness) {
	out.info.hash = root_name;

	// UTF-16/BOM-aware read (see ReadOriginTxt); plain GetLine truncated at
	// the first NUL of the wide encoding in verification run 1.
	out.info.install_path = ReadOriginTxt(AppendFileName(root_dir, "origin.txt"));

	String hist = AppendFileName(root_dir, "history");
	if (DirectoryExists(hist))
		ScanProviderHistory(hist, out.info);
	// MT5-style roots carry no history\ dir at all (verified for the Afterprime
	// terminal: bases/config/logs/MQL5/Tester only). Zero depth is a legitimate
	// finding, not an error -- the row still ranks (last) and states its install.

	if (do_liveness) {
		out.info.rpc_live = ProbePort(kRpcProbePort);
		out.info.fs_live  = ProbePort(kFsProbePort);
	}
}

Vector<VenueRegistry::RootScan> VenueRegistry::ProbeRoots(bool do_liveness) {
	Vector<RootScan> out;

#ifdef PLATFORM_WIN32
	String appdata = GetAppDataAscii();
	String base = appdata.IsEmpty() ? String()
	                                : AppendFileName(AppendFileName(appdata, "MetaQuotes"), "Terminal");
#else
	String base = AppendFileName(GetHomeDirectory(), ".metaquotes/Terminal");
#endif
	if (base.IsEmpty() || !DirectoryExists(base)) {
		Cout() << "VENUESCAN: MetaQuotes Terminal base not found (" << base << ") -- nothing to scan\n";
		return out;
	}

	int dirs_seen = 0, skipped = 0;
	FindFile ff(AppendFileName(base, "*"));
	while (ff) {
		if (ff.IsFolder()) {
			dirs_seen++;
			String name = ff.GetName();
			String root = ff.GetPath();
			// A terminal data root always carries config\ (verified across both
			// live installs); Common/Community/Help sibling dirs do not and must
			// not be mistaken for venues.
			if (!DirectoryExists(AppendFileName(root, "config"))) {
				skipped++;
				ff.Next();
				continue;
			}
			RootScan& rs = out.Add();   // repo idiom for Moveable-based structs: default-add then fill (no copies)
			ScanRoot(name, root, rs, do_liveness);
		}
		ff.Next();
	}
	Cout() << "# scanned dirs=" << IntStr(dirs_seen) << " terminals=" << IntStr(out.GetCount())
	       << " non-terminal-skipped=" << IntStr(skipped) << "\n";
	return out;
}

// ---------------------------------------------------------------------------
// Scan + report (task 17 surface)
// ---------------------------------------------------------------------------

void VenueRegistry::ScanAndReport(const String& report_path, bool do_liveness) {
	Vector<RootScan> rows = ProbeRoots(do_liveness);

	// Rank key: completeness first (estimated M1 bars desc -- the size of the
	// training asset a venue carries), freshness tiebreaks second/third. Both
	// components stay visible as separate columns so nobody has to trust an
	// opaque composite number. Ranking materializes an ORDER of indices rather
	// than reordering elements: rows carry Moveable-tagged structs whose copy
	// ctors are deleted by their Vector members, so physical reordering would
	// need move machinery this TU deliberately avoids (repo idiom is default-
	// Add + fill; see HistoricalData.cpp Tick staging).
	{
		int n = rows.GetCount();
		Vector<int> order;
		for (int i = 0; i < n; i++)
			order.Add(i);
		// Insertion sort over the comparator; row counts are tiny (<20).
		for (int a = 1; a < n; a++) {
			int cur = order[a];
			int b = a - 1;
			while (b >= 0) {
				const VenueInfo& x = rows[order[b]].info;
				const VenueInfo& y = rows[cur].info;
				bool better = (y.est_m1_bars != x.est_m1_bars) ? (y.est_m1_bars > x.est_m1_bars)
				              : (y.newest_bar_epoch != x.newest_bar_epoch) ? (y.newest_bar_epoch > x.newest_bar_epoch)
				              : (y.newest_mtime > x.newest_mtime);
				if (!better)
					break;
				order[b + 1] = order[b];
				b--;
			}
			order[b + 1] = cur;
		}

		String txt;
		txt += "# VENUESCAN storage-v2 P1 (mgr task 17)\n";
		// Header built through the SAME PadR fields as data rows so alignment
		// can never drift between the two (run 1 shipped glued columns where
		// a full-width field ate its separator -- cosmetic, but an audit
		// stream nobody can read column-wise is worth less than no stream).
	(txt += "# ");
	(txt += PadR("rank", 6));
	(txt += PadR("hash", 33));
	(txt += PadR("provider", 17));
	(txt += PadR("symsM1", 6));
	(txt += PadR("estM1bars", 10));
	(txt += PadR("newestBar", 22));
	(txt += PadR("newestFileMT", 22));
	(txt += PadR("rpc", 5));
	(txt += PadR("fs", 5));
	(txt += "install\n");
	for (int o = 0; o < order.GetCount(); o++) {
		const VenueInfo& v = rows[order[o]].info;
		String line;
		line += PadR(I64s(o + 1), 6);
		line += PadR(v.hash, 33);
		line += PadR(v.provider.IsEmpty() ? "(none)" : v.provider, 17);
		line += PadR(IntStr(v.m1_files), 6);
		line += PadR(I64s(v.est_m1_bars), 10);
		line += PadR(FormatEpoch(v.newest_bar_epoch), 22);
		line += PadR(FormatEpoch(v.newest_mtime), 22);
		line += PadR(v.rpc_live ? "LIVE" : "-", 5);
		line += PadR(v.fs_live  ? "LIVE" : "-", 5);
		line += v.install_path.IsEmpty() ? "?" : v.install_path;
			txt += line;
			txt += "\n";
			for (int p = 0; p < v.all_providers.GetCount(); p++)
				txt += "#   providers[" + v.hash + "] " + v.all_providers[p] + "\n";
			if (v.unreadable)
				txt += "#   unreadable-hst=" + IntStr(v.unreadable) + "\n";
		}
		txt += "# est bars use size/(60B stride)+header offset 148 (ranking estimate; exact counts via -hstinfo)\n";
		txt += "# liveness probes are host-global (:42000 RPC / :42100 file-server; servers.ini is binary-unparsable)\n";
		txt += "# newestBar '-' = tail-record probe failed or preallocated-zero tail; newestFileMT always from fs metadata\n";
		// Registry state rides along in EVERY scan report so the confirm-once
		// flow never needs a separate glance at the ini (task 18).
		txt += RegistryDump();

		Cout() << txt;
		if (!report_path.IsEmpty()) {
			FileOut fo(report_path);
			if (fo.IsOpen()) {
				fo.Put(txt.Begin(), txt.GetCount());
				fo.Close();
				Cout() << "# wrote " << report_path << "\n";
			} else {
				Cout() << "# ERROR: cannot write report " << report_path << "\n";
			}
		}
	}
}

// ---------------------------------------------------------------------------
// Task 18: confirm-once registry + explicit default broker
// ---------------------------------------------------------------------------

String VenueRegistry::IniPath() {
	return GetOverlookFile("overlook.ini");
}

int64 VenueRegistry::NowEpoch() {
#ifdef PLATFORM_WIN32
	FILETIME ft;
	GetSystemTimeAsFileTime(&ft);   // classic Win32 name; this fork's windows.h flavor does not expose the AsFILETIME macro variant
	return FileTimeToEpoch(ft);
#else
	return (int64)time(NULL);
#endif
}

bool VenueRegistry::ValidHash(const String& s) {
	// MetaQuotes terminal ids are exactly 32 hex chars (both live installs
	// verified 2026-12-22). Anything else is a typo or injection attempt --
	// refuse by name rather than guessing intent.
	if (s.GetCount() != 32)
		return false;
	for (int i = 0; i < 32; i++) {
		char c = s[i];
		bool hex = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f');
		if (!hex)
			return false;
	}
	return true;
}

bool VenueRegistry::SafeField(const String& s) {
	// Values land in flat key=value lines parsed by Split(line,'=') with a
	// strict two-part expectation (ResolveHstDir precedent), so '=' would
	// corrupt the record; CR/LF/control bytes would break line framing.
	for (int i = 0; i < s.GetCount(); i++) {
		char c = s[i];
		if (c == '=' || c == '\r' || c == '\n' || (byte)c < 32)
			return false;
	}
	return true;
}

namespace {

// Split one ini line into key/value at the FIRST '='. Hand-rolled scan rather
// than String::Find overloads -- this fork's exact Find signature set was not
// verified and a manual loop has zero API surface. Values cannot contain '='
// per SafeField on the write side; a stray '=' in a hand-edited file simply
// stays part of the value here (first-= splits, rest joins nothing).
bool SplitIniLine(const String& line, String& key, String& val) {
	int eq = -1;
	for (int i = 0; i < line.GetCount(); i++)
		if (line[i] == '=') { eq = i; break; }
	if (eq <= 0)
		return false;
	key = line.Mid(0, eq);
	val = line.Mid(eq + 1);
	return true;
}

bool StartsWith(const String& s, const char* prefix) {
	int n = (int)strlen(prefix);
	if (s.GetCount() < n)
		return false;
	return memcmp(s.Begin(), prefix, n) == 0;
}

bool IsVenueKey(const String& key) {
	// Matches venue_count, default_venue and venue.<i>.<field> alike.
	return key == "venue_count" || key == "default_venue" || StartsWith(key, "venue.");
}

}

Vector<VenueRegistry::Entry> VenueRegistry::Load() {
	Vector<Entry> out;
	FileIn in(IniPath());
	if (!in.IsOpen())
		return out;   // no ini yet == empty registry, not an error

	struct Rec : Moveable<Rec> { int idx; String hash, provider, name; };   // tag required for Vector-element status (see Entry)
	Vector<Rec> recs;
	while (!in.IsEof()) {
		String line = in.GetLine();
		if (line.IsEmpty())
			continue;
		String key, val;
		if (!SplitIniLine(line, key, val))
			continue;
		if (!StartsWith(key, "venue."))
			continue;   // default_venue & friends are handled by GetDefault/RewriteIni
		// venue.<i>.<field>
		Vector<String> parts = Split(key, '.');
		if (parts.GetCount() != 3)
			continue;
		int idx = ScanInt(parts[1]);
		if (idx < 0)
			continue;
		while (recs.GetCount() <= idx) {
			Rec r;
			r.idx = recs.GetCount();
			recs.Add(r);   // Rec is POD-ish (String members only): copy-add safe
		}
		Rec& r = recs[idx];
		if      (parts[2] == "hash")     r.hash = val;
		else if (parts[2] == "provider") r.provider = val;
		else if (parts[2] == "name")     r.name = val;
	}

	// Numeric order over index order (file order should already match, but a
	// hand-edited ini must not reorder venues silently).
	for (int a = 1; a < recs.GetCount(); a++) {
		Rec cur = recs[a];
		int b = a - 1;
		while (b >= 0 && recs[b].idx > cur.idx) {
			recs[b + 1] = recs[b];
			b--;
		}
		recs[b + 1] = cur;
	}

	for (int i = 0; i < recs.GetCount(); i++) {
		if (recs[i].hash.IsEmpty())
			continue;   // half-written records are skipped, not propagated
		Entry& e = out.Add();   // repo fill idiom; Entry itself is copy-safe anyway
		e.hash = recs[i].hash;
		e.provider = recs[i].provider;
		e.name = recs[i].name;
	}
	// Dangling default (hash not among entries) is surfaced by RegistryDump
	// and dropped on the next rewrite -- never silently re-pointed anywhere.
	return out;
}

String VenueRegistry::GetDefaultRaw() {
	String def;
	FileIn in(IniPath());
	if (in.IsOpen()) {
		while (!in.IsEof()) {
			String key, val;
			if (!SplitIniLine(in.GetLine(), key, val))
				continue;
			if (key == "default_venue")
				def = val;
		}
	}
	return def;
}

String VenueRegistry::GetDefault() {
	String def = GetDefaultRaw();
	if (def.IsEmpty())
		return String();
	// A default that references a non-confirmed/unknown venue resolves to ""
	// (named refusal doctrine): consumers must never act on a dangling pick.
	Vector<Entry> es = Load();
	for (int i = 0; i < es.GetCount(); i++)
		if (es[i].hash == def)
			return def;
	return String();
}

bool VenueRegistry::RewriteIni(const Vector<Entry>& entries, const String& def_hash) {
	// Read-modify-write of the WHOLE ini: unrelated keys (start_time, hst_dir,
	// email_* ...) are preserved byte-for-byte; only venue-managed keys are
	// replaced. This fork has no file-rename primitive (memory catalog), so
	// atomicity via copy-and-move is unavailable -- the window is one small
	// text file rewritten synchronously by a headless CLI pass that runs
	// before any System threads exist. Documented risk accepted for v1.
	String path = IniPath();
	Vector<String> keep;
	FileIn in(path);
	if (in.IsOpen()) {
		while (!in.IsEof()) {
			String line = in.GetLine();
			String key, val;
			if (SplitIniLine(line, key, val) && IsVenueKey(key))
				continue;   // stale managed key -- dropped, fresh block appended below
			keep.Add(line);
		}
	}

	String block;
	block += Format("venue_count=%d\n", entries.GetCount());
	for (int i = 0; i < entries.GetCount(); i++) {
		block += "venue." + IntStr(i) + ".hash="     + entries[i].hash     + "\n";
		block += "venue." + IntStr(i) + ".provider=" + entries[i].provider + "\n";
		block += "venue." + IntStr(i) + ".name="     + entries[i].name     + "\n";
	}
	// Default survives rewrites ONLY while it references a confirmed entry --
	// a dangling pick is dropped here with the same named-reason doctrine
	// SetDefault enforces on the way IN (no silent re-pointing anywhere).
	if (!def_hash.IsEmpty()) {
		bool valid = false;
		for (int i = 0; i < entries.GetCount(); i++)
			if (entries[i].hash == def_hash) { valid = true; break; }
		if (valid)
			block += "default_venue=" + def_hash + "\n";
	}

	FileOut fo(path);   // truncates on open; see read-modify-write note above
	if (!fo.IsOpen())
		return false;
	for (int i = 0; i < keep.GetCount(); i++) {
		fo.Put(keep[i].Begin(), keep[i].GetCount());
		fo.Put("\n", 1);
	}
	fo.Put(block.Begin(), block.GetCount());
	fo.Close();
	return true;
}

bool VenueRegistry::Confirm(const String& hash_in, const String& provider, const String& name_in, String& why) {
	why.Clear();
	String hash;
	for (int i = 0; i < hash_in.GetCount(); i++) {
		char c = hash_in[i];
		hash += (char)((c >= 'a' && c <= 'f') ? c - 32 : c);   // normalize to upper
	}
	if (!ValidHash(hash)) {
		why = "invalid terminal id '" + hash_in + "' (expected 32 hex chars -- copy it from the -venues scan table)";
		return false;
	}
	if (!SafeField(provider) || !SafeField(name_in)) {
		why = "provider/name contains characters illegal in ini fields ('=', CR, LF or control bytes)";
		return false;
	}

	Vector<Entry> es = Load();
	String def = GetDefaultRaw();   // preserved across the rewrite unless invalidated
	int slot = -1;
	for (int i = 0; i < es.GetCount(); i++)
		if (es[i].hash == hash) { slot = i; break; }

	if (slot >= 0) {
		// Re-confirm updates fields; empty inputs keep what was there.
		if (!provider.IsEmpty()) es[slot].provider = provider;
		if (!name_in.IsEmpty())  es[slot].name = name_in;
	} else {
		Entry& e = es.Add();
		e.hash = hash;
		e.provider = provider;
		// Display-name fallback chain: given name > provider > hash prefix.
		e.name = !name_in.IsEmpty() ? name_in
		       : !provider.IsEmpty() ? provider
		       : hash.Mid(0, 8);
	}
	if (!RewriteIni(es, def)) {
		why = "cannot write registry to " + IniPath();
		return false;
	}
	return true;
}

bool VenueRegistry::Unconfirm(const String& hash_in, String& why) {
	why.Clear();
	String hash;   // fresh-string build; see SetDefault for the aliasing-bug note
	for (int i = 0; i < hash_in.GetCount(); i++) {
		char c = hash_in[i];
		hash += (char)((c >= 'a' && c <= 'f') ? c - 32 : c);
	}
	if (!ValidHash(hash)) {
		why = "invalid terminal id '" + hash_in + "' (expected 32 hex chars)";
		return false;
	}
	Vector<Entry> es = Load();
	int slot = -1;
	for (int i = 0; i < es.GetCount(); i++)
		if (es[i].hash == hash) { slot = i; break; }
	if (slot < 0) {
		why = "venue '" + hash + "' is not in the confirmed registry -- nothing to remove";
		return false;
	}
	// Rebuild without the slot (Vector element deletion machinery deliberately
	// avoided -- copy-free fill idiom keeps this TU independent of it).
	String def = GetDefaultRaw();
	Vector<Entry> kept;
	for (int i = 0; i < es.GetCount(); i++) {
		if (i == slot)
			continue;
		Entry& e = kept.Add();
		e.hash = es[i].hash;
		e.provider = es[i].provider;
		e.name = es[i].name;
	}
	if (def == hash)
		def.Clear();   // unconfirming the default venue also clears the pick
	if (!RewriteIni(kept, def)) {
		why = "cannot write registry to " + IniPath();
		return false;
	}
	return true;
}

bool VenueRegistry::SetDefault(const String& hash_in, String& why) {
	why.Clear();
	// Build from hash_in into a FRESH string: appending to hash WHILE the loop
	// condition re-reads hash.GetCount() would never terminate (aliasing bug
	// caught by the p1 hang bisect 2026-12-22 -- setdefault spun forever).
	String hash;
	for (int i = 0; i < hash_in.GetCount(); i++) {
		char c = hash_in[i];
		hash += (char)((c >= 'a' && c <= 'f') ? c - 32 : c);
	}
	if (!ValidHash(hash)) {
		why = "invalid terminal id '" + hash_in + "' (expected 32 hex chars)";
		return false;
	}
	Vector<Entry> es = Load();
	bool found = false;
	for (int i = 0; i < es.GetCount(); i++)
		if (es[i].hash == hash) { found = true; break; }
	if (!found) {
		// THE named-refusal gate echoing doc §10 D12: an unconfirmed/unknown
		// venue is refused by name; the system never improvises a default.
		why = "venue '" + hash + "' is not confirmed -- run '-venues' to scan, then '-venues confirm <hash> [name]' first";
		return false;
	}
	if (!RewriteIni(es, hash)) {
		why = "cannot write registry to " + IniPath();
		return false;
	}
	return true;
}

bool VenueRegistry::UnsetDefault(String& why) {
	why.Clear();
	if (GetDefaultRaw().IsEmpty()) {
		why = "no default venue is set";
		return false;
	}
	Vector<Entry> es = Load();
	if (!RewriteIni(es, String())) {
		why = "cannot write registry to " + IniPath();
		return false;
	}
	return true;
}

String VenueRegistry::RegistryDump() {
	Vector<Entry> es = Load();
	String def = GetDefaultRaw();
	String out;
	out += "# registry: " + IntStr(es.GetCount()) + " confirmed venue(s) [" + IniPath() + "]\n";
	for (int i = 0; i < es.GetCount(); i++) {
		// Ternary wrapped in String(): bare literals would make this
		// pointer+pointer (C2110) -- caught by build 6, fixed here.
		out += "#   " + String(es[i].hash == def ? "[DEFAULT] " : "          ")
		     + es[i].hash
		     + (es[i].provider.IsEmpty() ? String() : " provider=" + es[i].provider)
		     + (es[i].name.IsEmpty()     ? String() : " name=\"" + es[i].name + "\"")
		     + "\n";
	}
	if (!def.IsEmpty() && GetDefault().IsEmpty())
		out += "# WARNING: default_venue=" + def + " references a non-confirmed venue -- consumers resolve it to none until fixed\n";
	return out;
}

}