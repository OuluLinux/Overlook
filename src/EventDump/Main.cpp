// EventDump -- headless event-window extractor for the science verification
// studies (mgr OuluLinux/Overlook phase 17, task 50; conventions: science/README.md).
//
// Reads MT4 terminal .hst files DIRECTLY through the version-tolerant HstFile
// reader (the same one -hstinfo drives) -- no caches, no System boot, no GUI:
// pure file IO with the hstinfo/venues exit discipline. Deliberately does NOT
// touch corecache merge/seeding paths (task-043 territory).
//
// usage: EventDump SYM TFRANGE ROOT EPOCH_FROM EPOCH_TO [--out ROWS.tsv] [--manifest MAN.txt]
//
//   SYM             broker symbol as carried in .hst headers (case-insensitive)
//   TFRANGE         M1 M5 M15 M30 H1 H2 H3 H4 H6 H8 H12 D1 W1 MN -- or raw minutes
//   ROOT            history root; walked RECURSIVELY for *.hst (hstinfo does not
//                   recurse; server subdirs like Weltrade-Demo/ matter)
//   EPOCH_FROM/TO   inclusive window bounds, epoch seconds (order swappable)
//
// Rows: "t<TAB>o<TAB>h<TAB>l<TAB>c<TAB>v", sorted by epoch, values at %.17g
// (exact f64 round-trip). Identical duplicate rows across sources collapse;
// conflicting same-epoch bars keep first-seen (stable file-walk order) and are
// counted (+ up to 20 epochs listed) in the manifest. Every matched source file
// gets a manifest row: path, header sym/tf, total bars, overall coverage span,
// in-window count -- so study numbers stay re-derivable. Large extracts belong
// OUTSIDE the repo (/musiikki/science-extracts/...); repo carries code + small
// sample manifests only.
//
// Exit codes: 0 ok, 1 usage / no match / IO failure.

#include <Core/Core.h>
#include <OverlookCore/HistoricalData.h>   // HstFile::{Parse,ReadHeader}, HstBar

#include <algorithm>
#include <cstdlib>

using namespace Upp;
using namespace Overlook;

namespace {

struct Row {                 // plain struct: element-level copies stay legal
	HstBar b;
	int    src;              // index into srcs (provenance)
};

// Bare-Core TU: LowerStr lives outside Core here -- local lowercase copy.
String Lwr(const String& s) {
	String r;
	for (int i = 0; i < s.GetCount(); i++) {
		int ch = s[i];
		r += (char)(ch >= 'A' && ch <= 'Z' ? ch + 32 : ch);
	}
	return r;
}

// "M1"->1 ... "MN"->44640, or raw minutes when all digits. -1 on garbage.
int TfMinutes(const String& tok) {
	struct Ent { const char *name; int mins; };
	static const Ent kTf[] = {
		{ "m1", 1 }, { "m2", 2 }, { "m3", 3 }, { "m4", 4 }, { "m5", 5 },
		{ "m10", 10 }, { "m12", 12 }, { "m15", 15 }, { "m20", 20 }, { "m30", 30 },
		{ "h1", 60 }, { "h2", 120 }, { "h3", 180 }, { "h4", 240 }, { "h6", 360 },
		{ "h8", 480 }, { "h12", 720 }, { "d1", 1440 }, { "w1", 10080 }, { "mn", 44640 },
	};
	String low = Lwr(TrimBoth(tok));   // table keys are lowercase; tokens match case-insensitively
	for (int i = 0; i < (int)(sizeof(kTf) / sizeof(kTf[0])); i++)
		if (low == kTf[i].name)
			return kTf[i].mins;
	bool digits = tok.GetCount() > 0;
	for (int i = 0; i < tok.GetCount(); i++) {
		int ch = tok[i];                 // fork: operator[] yields the char code
		if (ch < '0' || ch > '9') { digits = false; break; }
	}
	if (!digits)
		return -1;
	char *end = 0;
	long long v = strtoll((const char *)tok, &end, 10);
	if (!end || *end != 0 || v <= 0 || v > 44640)
		return -1;
	return (int)v;
}

bool ToI64(const String& s, int64& out) {
	if (s.IsEmpty())
		return false;
	char *end = 0;
	long long v = strtoll((const char *)s, &end, 10);
	if (!end || *end != 0)
		return false;
	out = v;
	return true;
}

void CollectHst(const String& dir, Vector<String>& out) {
	FindFile ff(AppendFileName(dir, "*.hst"));
	while (ff) {
		if (!ff.IsFolder())
			out.Add(ff.GetPath());
		ff.Next();
	}
	FindFile fd(AppendFileName(dir, "*"));
	while (fd) {
		if (fd.IsFolder()) {
			String nm = fd.GetName();
			if (nm != "." && nm != "..")
				CollectHst(AppendFileName(dir, nm), out);
		}
		fd.Next();
	}
}

void FormatUtc(int64 epoch, String& dst) {
	time_t t = (time_t)epoch;
	struct tm g;
#ifdef PLATFORM_WIN32
	gmtime_s(&g, &t);
#else
	gmtime_r(&t, &g);
#endif
	char buf[32];
	snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ",
	         g.tm_year + 1900, g.tm_mon + 1, g.tm_mday, g.tm_hour, g.tm_min, g.tm_sec);
	dst = buf;
}

void LocalStamp(char *buf, int size) {
#ifdef PLATFORM_WIN32
	SYSTEMTIME st;
	GetLocalTime(&st);
	wsprintfA(buf, "%04d-%02d-%02d %02d:%02d:%02d",
	          st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
#else
	time_t t = time(NULL);
	struct tm lt;
	localtime_r(&t, &lt);
	snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d",
	         lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday,
	         lt.tm_hour, lt.tm_min, lt.tm_sec);
#endif
}

struct Src : Moveable<Src> {   // Vector<Src>::Add demands guest/move traits (Topt assert)
	String path;
	int64  total_bars = 0;
	int64  first_epoch = 0;    // overall parse coverage (not window-clipped)
	int64  last_epoch = 0;
	int    in_window = 0;
};

} // anon

CONSOLE_APP_MAIN {
	const Vector<String>& argv = CommandLine();   // fork: bind by ref (copy ctor deleted)

	String out_path, man_path;
	Vector<String> pos;
	for (int i = 0; i < argv.GetCount(); i++) {
		const String& t = argv[i];
		if (t == "--out" && i + 1 < argv.GetCount())      { out_path = argv[++i]; continue; }
		if (t.StartsWith("--out="))                       { out_path = t.Mid(6);  continue; }
		if (t == "--manifest" && i + 1 < argv.GetCount()) { man_path = argv[++i]; continue; }
		if (t.StartsWith("--manifest="))                  { man_path = t.Mid(11); continue; }
		if (t == "--help" || t == "-h") {
			Cout() << "usage: EventDump SYM TFRANGE ROOT EPOCH_FROM EPOCH_TO\n"
			      << "                                                  [--out ROWS.tsv] [--manifest MAN.txt]\n"
			      << "  TFRANGE: M1..MN or raw minutes; ROOT walked recursively for *.hst;\n"
			      << "  window bounds inclusive epoch seconds. Rows -> --out (default stdout).\n";
			Exit(0);
		}
		if (t.GetCount() > 1 && t[0] == '-' && t[1] == '-') {
			Cerr() << "unknown option: " << t << "\n";
			Exit(1);
		}
		pos.Add(t);
	}

	if (pos.GetCount() != 5) {
		Cerr() << "need exactly 5 positionals: SYM TFRANGE ROOT EPOCH_FROM EPOCH_TO\n";
		Exit(1);
	}
	String want_sym = Lwr(pos[0]);
	int tf_min = TfMinutes(pos[1]);
	String root = pos[2];
	int64 from_e = 0, to_e = 0;
	if (tf_min < 0) { Cerr() << "bad timeframe token: " << pos[1] << "\n"; Exit(1); }
	if (!ToI64(pos[3], from_e) || !ToI64(pos[4], to_e)) { Cerr() << "bad epoch bound\n"; Exit(1); }
	if (from_e > to_e) { int64 sw = from_e; from_e = to_e; to_e = sw; }
	if (!DirectoryExists(root)) { Cerr() << "root not found: " << root << "\n"; Exit(1); }

	// ---- locate candidates (recursive walk + cheap header triage) -----------
	Vector<String> all_files;
	CollectHst(root, all_files);

	Vector<Src> srcs;
	for (int i = 0; i < all_files.GetCount(); i++) {
		String hs;
		int ht = 0;
		if (!HstFile::ReadHeader(all_files[i], hs, ht))
			continue;
		if (Lwr(hs) != want_sym || ht != tf_min)
			continue;
		Src s;
		s.path = all_files[i];
		s.total_bars = 0;
		s.first_epoch = 0;
		s.last_epoch = 0;
		s.in_window = 0;
		srcs.Add(s);
	}
	if (!srcs.GetCount()) {
		Cerr() << "NO MATCH: scanned " << IntStr(all_files.GetCount())
		       << " .hst under " << root << " -- none with sym=" << pos[0]
		       << " tf=" << tf_min << "min\n";
		Exit(1);
	}

	// ---- parse + window filter ----------------------------------------------
	Vector<Row> rows;
	for (int i = 0; i < srcs.GetCount(); i++) {
		Vector<HstBar> bars;
		String info;
		if (!HstFile::Parse(srcs[i].path, bars, info)) {
			Cerr() << "parse failed: " << srcs[i].path << " (" << info << ")\n";
			continue;
		}
		srcs[i].total_bars = (int64)bars.GetCount();
		if (bars.GetCount()) {
			srcs[i].first_epoch = bars[0].t;
			srcs[i].last_epoch  = bars[bars.GetCount() - 1].t;
		}
		for (int k = 0; k < bars.GetCount(); k++)
			if (bars[k].t >= from_e && bars[k].t <= to_e) {
				Row r;
				r.b = bars[k];
				r.src = i;
				rows.Add(r);
				srcs[i].in_window++;
			}
	}

	std::stable_sort(rows.Begin(), rows.End(), [](const Row& a, const Row& b) {
		return a.b.t < b.b.t;
	});

	// Sorted by epoch => equal-t rows are adjacent: single-pass dedup against
	// the last KEPT row. Identical collapses silently (counted); conflicts keep
	// first-seen and get logged (counted + up to 20 epochs itemized).
	int dups = 0, conflicts = 0;
	Vector<int64> conflict_epochs;
	int w = 0;
	for (int i = 0; i < rows.GetCount(); i++) {
		if (w > 0 && rows[w - 1].b.t == rows[i].b.t) {
			const HstBar& p = rows[w - 1].b;
			const HstBar& c = rows[i].b;
			if (p.o == c.o && p.h == c.h && p.l == c.l && p.c == c.c && p.v == c.v)
				dups++;
			else {
				conflicts++;
				if (conflict_epochs.GetCount() < 20)
					conflict_epochs.Add(c.t);
			}
			continue;
		}
		if (w != i)
			rows[w] = rows[i];
		w++;
	}
	const int nrows = w;   // fork's Shrink() takes no args -- track the kept count

	// ---- emit ----------------------------------------------------------------
	bool use_stdout = out_path.IsEmpty();
	FileOut fo(out_path);                      // empty path simply fails to open
	if (!use_stdout && !fo.IsOpen()) {
		Cerr() << "cannot open output: " << out_path << "\n";
		Exit(1);
	}

	String u_first, u_last;
	if (nrows) {
		FormatUtc(rows[0].b.t, u_first);
		FormatUtc(rows[nrows - 1].b.t, u_last);
	}

	Cout() << "# EventDump rows=" << IntStr(nrows)
	       << " window=[" << AsString((long long)from_e) << "," << AsString((long long)to_e) << "]"
	       << (u_first.IsEmpty() ? String() : " utc=" + u_first + ".." + u_last)
	       << " matched_sources=" << IntStr(srcs.GetCount())
	       << " dups=" << IntStr(dups) << " conflicts=" << IntStr(conflicts) << "\n";

	char buf[256];
	for (int i = 0; i < nrows; i++) {
		const HstBar& b = rows[i].b;
		snprintf(buf, sizeof(buf), "%lld\t%.17g\t%.17g\t%.17g\t%.17g\t%.17g\n",
		         (long long)b.t, b.o, b.h, b.l, b.c, b.v);
		if (use_stdout)
			Cout() << String(buf);
		else
			fo << String(buf);
	}

	// ---- manifest ------------------------------------------------------------
	String mf = man_path;
	if (mf.IsEmpty() && !use_stdout)
		mf = out_path + ".manifest.txt";
	if (!mf.IsEmpty()) {
		FileOut mo(mf);
		if (!mo.IsOpen()) {
			Cerr() << "cannot open manifest: " << mf << "\n";
			Exit(1);
		}
		char stamp[64];
		LocalStamp(stamp, sizeof stamp);
		mo << "# EventDump manifest " << String(stamp) << "\n";
		mo << "# tool: src/EventDump (direct HstFile read; no cache/GUI/System)\n";
		mo << "# root=" << root << "\n";
		mo << "# sym=" << pos[0] << " tf_min=" << IntStr(tf_min) << "\n";
		mo << "# window_inclusive=[" << AsString((long long)from_e) << "," << AsString((long long)to_e) << "] utc="
		   << (u_first.IsEmpty() ? String("-") : u_first) << ".."
		   << (u_last.IsEmpty()  ? String("-") : u_last) << "\n";
		mo << "# files_scanned=" << all_files.GetCount() << " matched=" << srcs.GetCount() << "\n";
		mo << "# rows_emitted=" << IntStr(nrows)
		   << " dup_identical_collapsed=" << dups << " conflicts=" << conflicts << "\n";
		if (conflict_epochs.GetCount()) {
			mo << "# conflict_epochs(first<=20):";
			for (int i = 0; i < conflict_epochs.GetCount(); i++)
				mo << " " << AsString((long long)conflict_epochs[i]);
			mo << "\n";
		}
		mo << "# per-source:\n";
		for (int i = 0; i < srcs.GetCount(); i++) {
			mo << "#   " << srcs[i].path
			   << " | total=" << AsString((long long)srcs[i].total_bars)
			   << " | coverage=" << AsString((long long)srcs[i].first_epoch) << ".." << AsString((long long)srcs[i].last_epoch)
			   << " | in_window=" << IntStr(srcs[i].in_window) << "\n";
		}
		mo.Close();
		Cout() << "manifest written: " << mf << "\n";
	}

	Exit(nrows ? 0 : 1);
}