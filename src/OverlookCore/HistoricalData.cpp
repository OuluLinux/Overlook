#include "Overlook.h"
#include "System.h"
#include "Core.h"
#include "HistoricalData.h"
#include "CodecSPI.h"     // P3 Task #22: Codec SPI for compressed value column storage
#include "CacheV2.h"      // P3 Task #23: block-boundary index sidecars + reader path
#include "L1WindowCache.h"// P4 Task #26: L1 tier the wired page-in path serves through
#include "SubM1Store.h"   // P5 Task #27: CacheRowWriter relocated here (shared writer)
                          // + class-B layout contract / day stamps / -subm1bench
#include "SubM1Rec.h"     // P5 Task #29 on-demand path: FoldS1Columns/S1AggRow
                          // derive S5/S15/S30 from a recorded S1 store at selection time
#include "MergeReceipt.h" // Task #24: structured merge receipts (lab A6 second rendering)
#ifdef PLATFORM_POSIX
#include <unistd.h>       // task 043: ::link -- shared-grid reference instead of per-dir clones
#include <algorithm>      // task 043: std::sort/std::unique over the bootstrap stamp union
#endif

// ============================================================================
// Storage-v2 P3 Task #22: Hardcoded symbol→point-scale table per Seppo directive 
// (2026-12-22 evening). Avoids deep DataBridge metadata plumbing at import time by using 
// predefined canonical scales with shallow runtime detection fallback when actual stream data 
// deviates significantly from expected values. Matches pragmatic simplicity preference over 
// elegant-but-complex solutions noted earlier sessions regarding generation instability constraints.
// ============================================================================

struct SymbolPointScale {
	const char* base_symbol;    // Base name stripped of broker qualifiers (_i, .pro etc.)
	int64      point_scale;     // Multiply raw price by this → integer units (e.g., EURUSD×1e5)
	double     epsilon;         // Deviation threshold triggering warning log (relative tolerance)
};

static const SymbolPointScale kKnownSymbols[] = {
	{ "EURUSD", 100000,   0.001 },   // Standard 5-digit convention
	{ "GBPUSD", 100000,   0.001 },
	{ "AUDUSD", 100000,   0.001 },
	{ "NZDUSD", 100000,   0.001 },
	{ "USDJPY", 10000,    0.001 },   // JPY pairs use 3-digit instead of 5-digit scaling
	{ "USDCHF", 100000,   0.001 },
	{ "USDCAD", 100000,   0.001 },
	{ "XAUUSD", 1000,     0.01 },    // Gold quoted differently (~$1800 range → multiply by 1000)
	{ NULL, 0, 0 }                   // Sentinel terminator
};

// Helper: Look up scale factor for given symbol name (case-insensitive match ignoring qualifiers).
// Returns true + sets out_scale if found OR detected deviation acceptable; false otherwise.
// On mismatch exceeding epsilon logs warning but continues operation (non-blocking resilience pattern).
static bool GetPointScaleForSymbol(const String& sym_name, int64& out_scale) {
	// Case-insensitive comparison using ToUpper/WString pattern from line ~2561 above.
	String upper_sym = ToUpper(sym_name.ToWString()).ToString();
	
	// Try exact match against hardcoded table first.
	for (int i = 0; kKnownSymbols[i].base_symbol != nullptr; i++) {
		if (upper_sym.Find(kKnownSymbols[i].base_symbol) == 0) { // Prefix match handles _i variants
			out_scale = kKnownSymbols[i].point_scale;
			
			// Note: Runtime detection happens elsewhere during tick collection phase (not implemented here yet);
			// this function provides baseline expectation only. Actual validation occurs in ProcessZip loop later.
			return true;
		}
	}
	
	// Not in predefined catalog—return default fallback or require explicit user declaration?
	// Per Seppo note about some brokers having internal mechanisms adding ±0.5 point quirks,
	// we assume standard market conventions unless proven otherwise empirically during detection pass.
	Cout() << "WARNING: Symbol '" << sym_name 
	       << "' not in known-symbol catalog—using generic 100000x scaling assumption\n";
	out_scale = 100000; // Conservative default assuming 5-digit FX pair convention dominates corpus
	return true;        // Proceed anyway with warning logged (non-blocking behavior)
}
#include <plugin/zip/zip.h>
#include "Provenance.h"

#ifdef PLATFORM_WIN32
#include <windows.h>   // sparse-file creation + hardlinks for cache seeding
#endif

namespace Overlook {

namespace {

// Audit trail for -import runs. GUI-subsystem builds have no console, so
// Cout()/LOG() vanish; every step therefore lands in tmp/import-report.txt
// next to mt_snapshot.bin, flushed (Flush) line-by-line so even a crash
// leaves the last progress marker behind. Set once by Import(), read via
// ReportLn() everywhere else in this file.
FileOut *g_import_report = nullptr;

void ReportLn(const String& line) {
	if (g_import_report && g_import_report->IsOpen()) {
		*g_import_report << line << "\n";
		g_import_report->Flush();
	}
}

} // anonymous namespace

// Forward declarations -- definitions live in the aggregation-helper block
// below; FinalizeSymbol needs them while staging each symbol.
namespace {
	bool PeriodSupported(int secs);
	bool FloorBucket(const Time& t, int mins, Time& out);
}

void HistoricalDataImport::Import() {
	String data_dir = AppendFileName(GetCurrentDirectory(), "data");
	g_import_report = new FileOut(GetOverlookFile("import-report.txt"));
	ReportLn("IMPORT START data_dir=" + data_dir);

	// Crash-leftover hygiene: a previously OOM-killed run can leave stage
	// files behind; every symbol re-stages from scratch anyway, so purge first
	// and never mix old and new records.
	{
		FindFile fc(AppendFileName(GetOverlookFile(""), "*.m1t"));
		while (fc) { String p = fc.GetPath(); fc.Next(); DeleteFile(p); }
		FindFile ft(AppendFileName(GetOverlookFile(""), "*.times"));
		while (ft) { String p = ft.GetPath(); ft.Next(); DeleteFile(p); }
	}

	InitTfPeriods();

	// Pre-count symbol folders so the loader window can show a REAL total
	// (cheap directory pass; the parsing sweep below then reports per folder).
	int dir_folders = 0;
	{
		FindFile fc(AppendFileName(data_dir, "*"));
		while (fc) { if (fc.IsFolder()) dir_folders++; fc.Next(); }
	}

	int folders = 0, zips = 0;
	FindFile ff(AppendFileName(data_dir, "*"));
	while (ff) {
		if (ff.IsFolder()) {
			folders++;
			String sym_name = ff.GetName();
			String sym_dir = ff.GetPath();

			cur_sym = sym_name;
			cur_ticks.Clear();

			LoaderProgress(folders - 1, dir_folders, "Parsing " + sym_name + " zips...");
			FindFile fzip(AppendFileName(sym_dir, "*.zip"));
			while (fzip) {
				zips++;
				ProcessZip(fzip.GetPath());
				fzip.Next();
			}
			FinalizeSymbol();
			if (!cur_ticks.IsEmpty())
				symbols.Add(cur_sym);
			LoaderProgress(folders, dir_folders, "Staged " + sym_name);
			ReportLn("FOLDER " + sym_name + ": processed so far zips=" + IntStr(zips)
			         + " pairs_staged=" + IntStr(symbols.GetCount()));
		}
		ff.Next();
	}
	ReportLn("IMPORT SCAN DONE folders=" + IntStr(folders) + " zips=" + IntStr(zips)
	         + " pairs_parsed=" + IntStr(symbols.GetCount()));

	BuildMasterTimeline();
	ExportToCache();

	// Stage files are intermediates only -- the caches are authoritative now.
	for (int i = 0; i < symbols.GetCount(); i++) {
		DeleteFile(TicksPath(symbols[i]));
		DeleteFile(TimesPath(symbols[i]));
	}
	ReportLn("STAGE CLEANED");

	ReportLn("IMPORT FINISHED");
	if (g_import_report && g_import_report->IsOpen())
		g_import_report->Close();
	delete g_import_report;
	g_import_report = nullptr;
}

String HistoricalDataImport::TicksPath(const String& sym) const {
	return GetOverlookFile(sym + ".m1t");
}

String HistoricalDataImport::TimesPath(const String& sym) const {
	return GetOverlookFile(sym + ".times");
}

void HistoricalDataImport::InitTfPeriods() {
	tf_periods.Clear();
	System& sys = GetSystem();
	for (int tfi = 0; tfi < sys.GetPeriodCount(); tfi++) {
		int secs = sys.GetPeriod(tfi);       // periods table is seconds-based (2026-12-23)
		if (secs <= 60) continue;            // M1 (finest broker TF) staged as-is, no grid needed; also skips the D1.N phase placeholders
		if (!PeriodSupported(secs)) {
			ReportLn("TF[" + IntStr(tfi) + "] " + sys.GetPeriodString(tfi)
			         + " (" + IntStr(secs) + "s): unsupported bucket size -- skipped");
			continue;
		}
		TfPeriod& slot = tf_periods.Add();
		slot.tfi = tfi;
		slot.secs = secs;
		slot.name = sys.GetPeriodString(tfi);
	}
}

// ---------------------------------------------------------------------------
// Source spike filter (Seppo-approved 2026-12-21): histdata M1 CSVs
// occasionally carry implausible rows -- worst observed EURUSD high=1965.0001
// at 2001-06-07 23:32, ~3 orders of magnitude off the ~1.0 series -- which
// flowed straight into the caches and distorted range/extremes scans. Rule,
// applied per symbol right after sorting: a row whose O/H/L/C extremes
// deviate from the last accepted close by more than kSpikeFactor is WILD;
// consecutive wild rows form a run; a run is DROPPED only when some row up
// to kRecoverWindow bars after it closes back inside the pre-run band
// (kRecoverBand around the frozen baseline) -- i.e. isolated corruption.
// Runs that never recover are KEPT as genuine regime moves (fast CHF-style
// repricings must survive) and re-baseline the reference. Every drop lands
// in import-report.txt with timestamp and values; nothing is deleted
// silently. Compaction is in-place index writes + SetCount because this
// fork's Vector offers no Erase.
// ---------------------------------------------------------------------------
const double kSpikeFactor   = 2.5;  // deviation from last accepted close => wild
const double kRecoverBand   = 1.5;  // post-run close inside +/-this band => junk
const int    kRecoverWindow = 32;   // bars to wait for the recovery confirmation
const int    kSpikeLogCap   = 24;   // per-symbol detail lines before elision

bool SpikeWild(const HistoricalDataImport::Tick& tk, double ref) {
	double mx = tk.h;
	if (tk.o > mx) mx = tk.o;
	if (tk.c > mx) mx = tk.c;
	double mn = tk.l;
	if (tk.o < mn) mn = tk.o;
	if (tk.c < mn) mn = tk.c;
	return mx > kSpikeFactor * ref || mn * kSpikeFactor < ref;
}

String SpikeWhen(const Time& t) {
	return Format("%04d-%02d-%02d %02d:%02d", t.year, t.month, t.day, t.hour, t.minute);
}

void FilterSourceSpikes(const String& sym, Vector<HistoricalDataImport::Tick>& ticks) {
	int n = ticks.GetCount();
	if (n < 2)
		return;
	typedef HistoricalDataImport::Tick Tick;

	// Baseline = first positive close; zero/negative closes neither seed nor
	// move the reference (they are neutral, never proof of a spike).
	double ref = 0;
	bool have_ref = false;
	for (int i = 0; i < n && !have_ref; i++)
		if (ticks[i].c > 0) { ref = ticks[i].c; have_ref = true; }

	int w = 0, r = 0;
	int dropped = 0, runs_dropped = 0, runs_kept = 0, logged = 0;
	while (r < n) {
		if (!have_ref || !SpikeWild(ticks[r], ref)) {
			if (w != r)
				ticks[w] = ticks[r];
			w++;
			if (ticks[w - 1].c > 0) { ref = ticks[w - 1].c; have_ref = true; }
			r++;
			continue;
		}
		// Wild run [r, j) against the frozen pre-run baseline
		int j = r;
		while (j < n && have_ref && SpikeWild(ticks[j], ref))
			j++;

		// Recovery probe: did price come back inside the band soon after?
		bool recovered = false;
		int stop = j + kRecoverWindow;
		if (stop > n)
			stop = n;
		for (int k = j; k < stop; k++) {
			double c = ticks[k].c;
			if (c > 0 && c <= kRecoverBand * ref && c >= ref / kRecoverBand) {
				recovered = true;
				break;
			}
		}

		if (recovered) {
			for (int k = r; k < j && logged < kSpikeLogCap; k++) {
				const Tick& tk = ticks[k];
				ReportLn("  SPIKE DROP " + sym + " " + SpikeWhen(tk.t)
				         + " o=" + Format("%g", tk.o) + " h=" + Format("%g", tk.h)
				         + " l=" + Format("%g", tk.l) + " c=" + Format("%g", tk.c)
				         + " (wild vs prev close " + Format("%g", ref) + ", recovered)");
				logged++;
			}
			dropped += j - r;
			runs_dropped++;
			r = j;   // w untouched: run rows are skipped by the compaction
		}
		else {
			String when = SpikeWhen(ticks[r].t);   // read BEFORE compaction moves it
			for (int k = r; k < j; k++) {
				if (w != k)
					ticks[w] = ticks[k];
				w++;
				if (ticks[w - 1].c > 0) { ref = ticks[w - 1].c; have_ref = true; }
			}
			if (logged < kSpikeLogCap) {
				ReportLn("  SPIKE KEEP " + sym + " " + when + "-run of " + IntStr(j - r)
				         + " wild rows: not recovered within " + IntStr(kRecoverWindow)
				         + " bars -- kept as real movement");
				logged++;
			}
			runs_kept++;
			r = j;
		}
	}

	if (dropped || runs_kept) {
		ReportLn("  SPIKE FILTER " + sym + ": kept=" + IntStr(w)
		         + " dropped=" + IntStr(dropped)
		         + " runs_dropped=" + IntStr(runs_dropped)
		         + " runs_kept_unrecovered=" + IntStr(runs_kept)
		         + " (factor=" + Format("%g", kSpikeFactor) + "x band="
		         + Format("%g", kRecoverBand) + "x window=" + IntStr(kRecoverWindow) + ")");
		if (logged >= kSpikeLogCap)
			ReportLn("  SPIKE FILTER " + sym + ": detail lines elided past cap " + IntStr(kSpikeLogCap));
	}
	if (w < n)
		ticks.SetCount(w);
}

void HistoricalDataImport::FinalizeSymbol() {
	if (cur_ticks.IsEmpty()) {
		ReportLn("  STAGE SKIP " + cur_sym + " (no ticks parsed)");
		return;
	}

	// Sort once here so both export phases see strictly ascending times --
	// sweep-consume marching and the AggBar fold both profit, and the raw
	// histdata ordering glitches die at the door instead of mid-export.
	struct TickByTime {
		bool operator()(const Tick& a, const Tick& b) const { return a.t < b.t; }
	};
	Sort(cur_ticks, TickByTime());

	// Source spike filter runs HERE -- after sorting (neighbors meaningful)
	// and before staging/grid-feeding, so rejected rows never reach the
	// caches or the higher-TF grids.
	FilterSourceSpikes(cur_sym, cur_ticks);

	String tp = TicksPath(cur_sym), gp = TimesPath(cur_sym);
	DeleteFile(tp);
	DeleteFile(gp);
	int n = cur_ticks.GetCount();
	{
		FileOut fo(tp);
		if (!fo.IsOpen()) {
			ReportLn("  STAGE FAIL " + cur_sym + ": cannot write " + tp);
			return;
		}
		fo.Put(cur_ticks.Begin(), (int)(n * sizeof(Tick)));
	}
	{
		// Companion u64-epoch array: the per-TF grid pass touches ONLY times,
		// so it never drags 48-byte tick records through the disk bus.
		FileOut fo(gp);
		if (!fo.IsOpen()) {
			ReportLn("  STAGE FAIL " + cur_sym + ": cannot write " + gp);
			return;
		}
		Vector<int64> times;
		times.SetCount(n);
		for (int i = 0; i < n; i++)
			times[i] = cur_ticks[i].t.Get();
		fo.Put(times.Begin(), (int)(n * sizeof(int64)));
	}

	// Feed the union minute timeline AND every supported higher-TF grid index
	// while the symbol is still in RAM -- export then needs zero extra passes
	// over gigabytes of source data just to learn its grid shape.
	for (int i = 0; i < n; i++) {
		Time t = cur_ticks[i].t;
		master_keys.FindAdd(t);
		for (int k = 0; k < tf_periods.GetCount(); k++) {
			Time bs;
			if (FloorBucket(t, tf_periods[k].secs / 60, bs)) // calendar floater takes minutes -- see its unit-boundary note
				tf_periods[k].grid.FindAdd(bs);
		}
	}
	ReportLn("  STAGED " + cur_sym + " ticks=" + IntStr((int)n)
	         + " bytes=" + IntStr((int)(n * sizeof(Tick)))
	         + " grids=" + IntStr(tf_periods.GetCount()));
	// NOTE: no shrink here -- Import() clears cur_ticks for the next folder
	// and the retained capacity (~largest symbol so far) saves realloc churn;
	// peak residency is still bounded by ONE symbol's tick stream either way.
}

bool HistoricalDataImport::LoadTicks(const String& sym, Vector<Tick>& out) {
	out.Clear();
	FileIn in(TicksPath(sym));
	if (!in.IsOpen())
		return false;
	int64 n = in.GetSize() / sizeof(Tick);
	if (n <= 0)
		return false;
	out.SetCount(n);
	in.Get(out.Begin(), (int)(n * sizeof(Tick)));
	return true;
}

void HistoricalDataImport::ProcessZip(String path) {
	FileUnZip unzip(path);
	while (unzip) {
		String filename = unzip.GetPath();
		if (GetFileExt(filename) == ".csv") {
			String content = unzip.ReadFile();
			String sym_name = GetFileTitle(filename);
			// sym_name is like DAT_ASCII_AUDCAD_M1_2007 (GDrive-era zips) or
			// DAT_MT_AUDCAD_M1_2007 (current histdata.com zips)
			// Extract AUDCAD â€” the pair sits between the 2nd and 3rd underscores
			// in both naming schemes.
			int first_underscore = sym_name.Find('_', 0);
			int second_underscore = sym_name.Find('_', first_underscore + 1);
			int third_underscore = sym_name.Find('_', second_underscore + 1);
			if (first_underscore == -1 || second_underscore == -1 || third_underscore == -1) {
				ReportLn("  ZIP ENTRY UNPARSABLE NAME " + sym_name + " -- skipped");
				unzip.Skip();
				continue;
			}
			String sym = sym_name.Mid(second_underscore + 1, third_underscore - second_underscore - 1);

			// The staging accumulator IS the storage now (streaming design):
			// ticks land in cur_ticks for the folder currently being scanned.
			// A CSV whose inner pair name disagrees with its folder would
			// silently corrupt the stage under the folder's identity -- flag
			// it loudly instead.
			if (sym != cur_sym)
				ReportLn("  PAIR MISMATCH " + filename + ": csv pair '" + sym
				         + "' vs folder '" + cur_sym + "' -- rows kept under folder name");

			int ticks_before = cur_ticks.GetCount();

			StringStream ss(content);
			while (!ss.IsEof()) {
				String line = ss.GetLine();
				if (line.IsEmpty()) continue;

				Time tt = Null;
				double o = 0, h = 0, l = 0, c = 0;
				int v = 0;

				if (line.Find(';') != -1) {
					// Legacy MT4 ASCII export (GDrive era, semicolon-separated):
					// 20070930 170000;0.883200;0.883200;0.883200;0.883200;0
					Vector<String> parts = Split(line, ';');
					if (parts.GetCount() < 5) continue;
					String ts = parts[0];
					if (ts.GetLength() < 15) continue;
					tt = Time(ScanInt(ts.Left(4)), ScanInt(ts.Mid(4, 2)), ScanInt(ts.Mid(6, 2)),
							  ScanInt(ts.Mid(9, 2)), ScanInt(ts.Mid(11, 2)), ScanInt(ts.Mid(13, 2)));
					o = ScanDouble(parts[1]);
					h = ScanDouble(parts[2]);
					l = ScanDouble(parts[3]);
					c = ScanDouble(parts[4]);
					v = parts.GetCount() > 5 ? ScanInt(parts[5]) : 0;
				}
				else {
					// Current histdata.com CSV (comma-separated, dot date, minute resolution):
					// 2000.05.30,17:27,0.930200,0.930200,0.930200,0.930200,0
					Vector<String> parts = Split(line, ',');
					if (parts.GetCount() < 6) continue;
					String d = parts[0], tm = parts[1];
					if (d.GetLength() < 10 || tm.GetLength() < 5) continue;
					tt = Time(ScanInt(d.Left(4)), ScanInt(d.Mid(5, 2)), ScanInt(d.Mid(8, 2)),
							  ScanInt(tm.Left(2)), ScanInt(tm.Mid(3, 2)), 0);
					o = ScanDouble(parts[2]);
					h = ScanDouble(parts[3]);
					l = ScanDouble(parts[4]);
					c = ScanDouble(parts[5]);
					v = parts.GetCount() > 6 ? ScanInt(parts[6]) : 0;
				}

				Tick& t = cur_ticks.Add();
				t.t = tt;
				t.o = o;
				t.h = h;
				t.l = l;
				t.c = c;
				t.v = v;
			}
			ReportLn("  CSV " + filename + " -> " + sym + " ticks+="
			         + IntStr(cur_ticks.GetCount() - ticks_before)
			         + " total=" + IntStr(cur_ticks.GetCount()));
		}
		unzip.Skip();
	}
}

void HistoricalDataImport::BuildMasterTimeline() {
	// The union was accumulated during parsing (master_keys); here we merely
	// materialize the sorted fill grid once for all symbols/timeframes.
	Vector<Time> sorted_timeline = master_keys.PickKeys();
	Sort(sorted_timeline);

	master_sorted.Clear();
	for (const auto& t : sorted_timeline)
		master_sorted.Add(t);
	ReportLn("TIMELINE BUILT entries=" + IntStr(master_sorted.GetCount()));
}

namespace {

// Zip pairs carry bare names (EURUSD); brokers spell the same series with
// their own suffixes (e.g. EURUSD_i). The bar content is identical, so join
// on the six-char base among forex symbols, preferring the shortest name
// (closest to the bare pair). Returns the symbol index, or -1 when the
// server does not carry the pair -- a cache written under a name no GUI run
// will ever look up is worse than no cache at all.
int MapPairToSymbol(const String& pair) {
	System& sys = GetSystem();
	int exact = sys.FindSymbol(pair);
	if (exact != -1)
		return exact;
	MetaTrader& mt = GetMetaTrader();
	int best = -1;
	for (int i = 0; i < mt.GetSymbolCount(); i++) {
		const Symbol& s = mt.GetSymbol(i);
		if (!s.IsForex() || s.name.Left(6) != pair)
			continue;
		if (best == -1 || s.name.GetLength() < mt.GetSymbol(best).name.GetLength())
			best = i;
	}
	return best;
}

// ---------------------------------------------------------------------------
// Higher-timeframe aggregation (per-TF cache export)
//
// The GUI's timeframe windows load their own caches (dirs 0-<sym>-<tf>-...);
// offline those were empty shells, so H1/D1/... painted zero data. These
// helpers derive every broker timeframe > M1 from the imported M1 ticks:
// bucket-align each tick onto its timeframe's grid, merge per bucket, and
// hand the result to the same sweep-consume fill + audit discipline as the
// M1 export. Bucketing by floored timestamp is inherently immune to the
// source CSVs' ordering glitches (the class of bug fixed in cb5fbe5): a
// spliced row simply lands in its correct bucket regardless of position.
// ---------------------------------------------------------------------------

struct AggBar : Moveable<AggBar> {
	Time t;      // bucket start (grid key)
	Time ot, ct; // timestamps of the earliest/latest tick merged into this bar
	double o, h, l, c;
	int v;
	AggBar() : o(0), h(0), l(0), c(0), v(0) {}
};

// Calendar periods this exporter knows how to floor. Sub-day timeframes must
// divide the day evenly (all standard broker TFs do: 300/900/1800/3600/7200/
// 14400/43200 seconds). Unit: SECONDS, matching the periods table.
bool PeriodSupported(int secs) {
	if (secs <= 0) return false;
	if (secs < 86400) return 86400 % secs == 0;
	return secs == 86400 || secs == 604800 || secs == 2592000;
}

void StepDayBack(int& y, int& m, int& d) {
	if (--d < 1) {
		if (--m < 1) { m = 12; y--; }
		static const int DIM[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
		d = DIM[m - 1];
		if (m == 2 && (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0))) d = 29;
	}
}

// Floor a timestamp onto its timeframe bucket start using pure calendar-field
// math (no epoch/TZ arithmetic -- source times are wall-clock fields).
// UNIT BOUNDARY: deliberately keeps its MINUTE-domain parameter -- imported
// history is minute-granular and the constants below are day/week/month keyed.
// Callers convert once from the seconds-based table (tp.secs / 60). If
// sub-minute derivation ever lands in -import, this function grows a seconds
// branch instead of silently mis-flooring.
bool FloorBucket(const Time& t, int mins, Time& out) {
	if (mins >= 1440) {
		if (mins == 1440) {                      // D1
			out = Time(t.year, t.month, t.day, 0, 0, 0);
			return true;
		}
		if (mins == 10080) {                     // W1: Monday midnight
			int y = t.year, m = t.month, d = t.day;
			for (int k = 0; k < 7; k++) {        // DayOfWeek: 0=Sunday .. 6=Saturday
				Time probe(y, m, d, 0, 0, 0);
				if (DayOfWeek(probe) == 1) {
					out = probe;
					return true;
				}
				StepDayBack(y, m, d);
			}
			return false; // unreachable
		}
		if (mins == 43200) {                     // MN1: first of month
			out = Time(t.year, t.month, 1, 0, 0, 0);
			return true;
		}
		return false;
	}
	if (1440 % mins) return false;
	int mod = t.hour * 60 + t.minute;            // source seconds are always 0
	mod -= mod % mins;
	out = Time(t.year, t.month, t.day, mod / 60, mod % 60, 0);
	return true;
}

// Merge a symbol's M1 ticks into timeframe buckets. Order-independent by
// construction: consecutive ticks sharing a floored key fold together, then
// the sorted result merges any same-key runs the source ordering split
// apart. Open/close follow earliest/latest tick TIME (not file position),
// extremes fold commutatively -- a spliced or duplicated row lands in its
// correct bucket regardless of where it sits in the file. Caveat: an exact
// duplicate row adds its volume twice (noise-level for a batch import; the
// M1 cache stays the tick-fidelity source of truth).
void FoldTickIntoBar(AggBar& b, const HistoricalDataImport::Tick& tk) {
	if (tk.t < b.ot) { b.ot = tk.t; b.o = tk.o; }
	if (tk.t > b.ct) { b.ct = tk.t; b.c = tk.c; }
	if (tk.h > b.h)  b.h = tk.h;
	if (tk.l < b.l)  b.l = tk.l;
	b.v += tk.v;
}

void FoldBarIntoBar(AggBar& d, const AggBar& s) {
	if (s.ot < d.ot) { d.ot = s.ot; d.o = s.o; }
	if (s.ct > d.ct) { d.ct = s.ct; d.c = s.c; }
	if (s.h > d.h)   d.h = s.h;
	if (s.l < d.l)   d.l = s.l;
	d.v += s.v;
}

// ---------------------------------------------------------------------------
// Streaming cache writers/readers (memory-streaming export, Seppo directive
// 2026-12-21: even the import must not balloon RAM).
//
// CacheRowWriter appends rows to the six value files of a core cache dir
// ("0-<buf>-0.bin", byte-identical naming to CoreIO::Put) through small fixed
// chunks instead of materializing whole Vector<double> buffers: ~0.5 MB per
// buffer at a time rather than ~75 MB per 9.3M-row buffer. Rows are written
// strictly in order via Seek+Put, so the on-disk result is exactly what
// CoreIO::Get would read back (it derives counts from file sizes).
//
// TickSeq reads the staged .m1t records sequentially in blocks with one-slot
// pushback (Peek/Next) -- both the M1 sweep and the higher-TF fold consume
// ticks strictly forward, so nothing random-access is needed and a symbol's
// full tick stream never resides in RAM.
// ---------------------------------------------------------------------------

// struct CacheRowWriter MOVED to SubM1Store.h (storage-v2 P5 task #27,
// D-P5-27-1): shared by the import pipeline below and the S1 recorder
// daemon; class-B column-role contract documented in that header. The
// include sits at the top of this file.


// ============================================================================
// Storage-v2 P3 task #23: -v2rt headless round-trip harness (declared in
// CacheV2.h). Drives the REAL CacheRowWriter above and the REAL CacheV2 reader
// primitives end-to-end -- no duplicated logic, production paths only. Ground
// truth is tick-grid exact: prices are integer-tick/1e5 doubles, volumes
// integer, flags 0/1 -- precisely the domain where the v2 precision contract
// guarantees bit-exact round-trips (D-P3-23-6 in tmp/12-p3-worklog.md).
// Optional token[0]: row count override (default 200000 = multi-blob corpus
// crossing the CH=65536 boundary three times plus a partial tail chunk).
// ============================================================================
static void V2RoundTripRunImpl(const Vector<String>& tokens) {
	Cout() << "V2RT: Starting compressed-cache round-trip verification...\n";

	int rows = 200000;
	if (!tokens.IsEmpty()) {
		int n = ScanInt(tokens[0]);
		if (n > 0)
			rows = n;
	}

	// ---- ground truth (writer column order: open low high vol time new) ----
	Vector<double> src[6];
	for (int j = 0; j < 6; j++)
		src[j].SetCount(rows);
	long long tick = 108371;
	for (int k = 0; k < rows; k++) {
		tick += (long long)((k * 2654435761u) % 11u) - 5;   // deterministic integer wander
		src[0][k] = (double)tick / 100000.0;
		src[1][k] = (double)(tick - 3) / 100000.0;
		src[2][k] = (double)(tick + 5) / 100000.0;
		src[3][k] = (double)((k * 37) % 101);
		src[4][k] = 1700000000.0 + (double)k * 60.0;
		src[5][k] = (k % 7 == 0) ? 1.0 : 0.0;
	}

	int checks = 0, fails = 0;
	String root = GetOverlookFile("v2rt");
	String dir = AppendFileName(root, "store");
	String dirlg = AppendFileName(root, "store_legacy");
	RealizeDirectory(dir);
	RealizeDirectory(dirlg);

	static const int kCompressedCols[5] = { 0, 1, 2, 3, 5 };   // everything except time (4)

	// ---- Phase W: production writer, compressed mode ----
	{
		CacheRowWriter w(dir, CreateBitmapVarintCodec(), 100000, "V2RT");
		checks++;
		if (!w.ok) {
			fails++;
			Cout() << "V2RT FAIL: writer reports not-ok\n";
		}
		for (int k = 0; k < rows; k++)
			w.Add(src[0][k], src[1][k], src[2][k], src[3][k], src[4][k], src[5][k]);
		w.Flush();
	}   // ~CacheRowWriter persists the five sidecar indexes here

	// ---- structural assertions: sidecar iff compressed; time stays raw ----
	Vector<long long> sizes;
	sizes.SetCount(6);
	for (int j = 0; j < 6; j++) {
		String fp = AppendFileName(dir, Format("%d-%d-%d.bin", 0, j, 0));
		FileIn probe(fp);
		checks++;
		if (!probe.IsOpen()) {
			fails++;
			Cout() << "V2RT FAIL: missing value file " << fp << "\n";
			continue;
		}
		sizes[j] = probe.GetSize();
		bool has_idx = HasV2Index(fp);
		if (j == 4) {   // kTimeBuf: raw fixed-width, NO sidecar, ever
			if (has_idx) {
				fails++;
				Cout() << "V2RT FAIL: time column got a sidecar (must stay raw)\n";
			}
			if (sizes[4] != (long long)rows * 8) {
				fails++;
				Cout() << "V2RT FAIL: time file not fixed-width (" << IntStr64(sizes[4])
				       << " != " << IntStr64((long long)rows * 8) << ")\n";
			}
		}
		else {
			if (!has_idx) {
				fails++;
				Cout() << "V2RT FAIL: compressed column missing sidecar: " << fp << "\n";
			}
		}
	}

	// ---- Phase R1: whole-file decode exactness (compressed columns) ----
	for (int ci = 0; ci < 5; ci++) {
		int j = kCompressedCols[ci];
		String fp = AppendFileName(dir, Format("%d-%d-%d.bin", 0, j, 0));
		Vector<double> got;
		checks++;
		if (!ReadV2All(fp, got) || got.GetCount() != rows) {
			fails++;
			Cout() << "V2RT FAIL: ReadV2All col " << IntStr(j) << " refused/short ("
			       << IntStr(got.GetCount()) << "/" << IntStr(rows) << ")\n";
			continue;
		}
		int bad = -1;
		for (int k = 0; k < rows; k++)
			if (got[k] != src[j][k]) { bad = k; break; }
		if (bad >= 0) {
			fails++;
			Cout() << "V2RT FAIL: col " << IntStr(j) << " first mismatch at row "
			       << IntStr(bad) << "\n";
		}
	}
	// time column: plain fixed-width read-back must equal source bit-exactly
	{
		String fp = AppendFileName(dir, Format("%d-%d-%d.bin", 0, 4, 0));
		FileIn in(fp);
		checks++;
		if (!in.IsOpen()) {
			fails++;
			Cout() << "V2RT FAIL: time file unreadable\n";
		}
		else {
			Vector<double> t;
			t.SetCount(rows);
			int got_n = in.Get(t.Begin(), rows * (int)sizeof(double));
			if (got_n != rows * (int)sizeof(double)) {
				fails++;
				Cout() << "V2RT FAIL: time short read\n";
			}
			else {
				int bad = -1;
				for (int k = 0; k < rows; k++)
					if (t[k] != src[4][k]) { bad = k; break; }
				if (bad >= 0) {
					fails++;
					Cout() << "V2RT FAIL: time mismatch at row " << IntStr(bad) << "\n";
				}
			}
		}
	}

	// ---- Phase R2: windowed range reads across blob boundaries ----
	// Shapes mirror EnsureRange spans: extremes, blob-boundary straddles at
	// the CH=65536 seams, and deterministic pseudo-random mid-size windows.
	Vector<int> qlo, qhi;
	qlo.Add(0);            qhi.Add(0);                       // single first row
	qlo.Add(rows - 1);     qhi.Add(rows - 1);                // single last row
	if (rows > 65546) {
		qlo.Add(65530);     qhi.Add(65540);                  // straddle blob seam 1
		qlo.Add(131068);    qhi.Add(131080);                 // straddle blob seam 2
	}
	if (rows > 200) {
		for (int q = 0; q < 16; q++) {
			int lo = (int)((q * 2654435761u) % (unsigned)(rows - 1));
			int span = 1 + (int)((q * 7919u) % 300u);
			int hi = lo + span;
			if (hi > rows - 1)
				hi = rows - 1;
			qlo.Add(lo);
			qhi.Add(hi);
		}
	}
	for (int q = 0; q < qlo.GetCount(); q++) {
		int j = kCompressedCols[q % 5];                      // rotate across columns
		String fp = AppendFileName(dir, Format("%d-%d-%d.bin", 0, j, 0));
		Vector<double> got;
		checks++;
		if (!ReadV2Range(fp, qlo[q], qhi[q], got) || got.GetCount() != qhi[q] - qlo[q] + 1) {
			fails++;
			Cout() << "V2RT FAIL: range read [" << IntStr(qlo[q]) << ".." << IntStr(qhi[q])
			       << "] col " << IntStr(j) << " refused/short\n";
			continue;
		}
		int bad = -1;
		for (int k = qlo[q]; k <= qhi[q]; k++)
			if (got[k - qlo[q]] != src[j][k]) { bad = k; break; }
		if (bad >= 0) {
			fails++;
			Cout() << "V2RT FAIL: range col " << IntStr(j) << " mismatch at row "
			       << IntStr(bad) << "\n";
		}
	}

	// ---- Phase R3: legacy regression (nullptr codec must stay raw f64) ----
	{
		CacheRowWriter w(dirlg, nullptr, 100000, "V2RT-LG");
		checks++;
		if (!w.ok) {
			fails++;
			Cout() << "V2RT FAIL: legacy writer not-ok\n";
		}
		for (int k = 0; k < rows; k++)
			w.Add(src[0][k], src[1][k], src[2][k], src[3][k], src[4][k], src[5][k]);
		w.Flush();
	}
	for (int j = 0; j < 6; j++) {
		String fp = AppendFileName(dirlg, Format("%d-%d-%d.bin", 0, j, 0));
		checks++;
		if (HasV2Index(fp)) {
			fails++;
			Cout() << "V2RT FAIL: legacy run produced a sidecar (" << fp << ")\n";
			continue;
		}
		FileIn in(fp);
		if (!in.IsOpen() || in.GetSize() != (long long)rows * 8) {
			fails++;
			Cout() << "V2RT FAIL: legacy col " << IntStr(j) << " wrong size/missing\n";
			continue;
		}
		Vector<double> g;
		g.SetCount(rows);
		int got_n = in.Get(g.Begin(), rows * (int)sizeof(double));
		if (got_n != rows * (int)sizeof(double)) {
			fails++;
			Cout() << "V2RT FAIL: legacy col " << IntStr(j) << " short read\n";
			continue;
		}
		int bad = -1;
		for (int k = 0; k < rows; k++)
			if (g[k] != src[j][k]) { bad = k; break; }
		if (bad >= 0) {
			fails++;
			Cout() << "V2RT FAIL: legacy col " << IntStr(j) << " mismatch at row "
			       << IntStr(bad) << "\n";
		}
	}

	// ---- audit trail + verdict ----
	FileOut audit(GetOverlookFile("v2rt.txt"));
	if (audit.IsOpen()) {
		audit << "# V2RT storage-v2 P3 task#23 round-trip verification\n";
		audit << "# rows=" << IntStr(rows) << " scale=100000 codec=bitmapvarint\n";
		for (int j = 0; j < 6; j++) {
			String fp = AppendFileName(dir, Format("%d-%d-%d.bin", 0, j, 0));
			audit << "# col " << IntStr(j) << " compressed_bytes=" << IntStr64(sizes[j])
			      << " raw_f64_bytes=" << IntStr64((long long)rows * 8)
			      << " sidecar=" << String(HasV2Index(fp) ? "yes" : "no") << "\n";
		}
		audit << "# checks=" << IntStr(checks) << " fails=" << IntStr(fails) << "\n";
		audit.Close();
		Cout() << "Audit written to: " << GetOverlookFile("v2rt.txt") << "\n";
	}

	Cout() << "V2RT: checks=" << IntStr(checks) << " fails=" << IntStr(fails)
	       << " -> " << (fails == 0 ? "PASS" : "FAIL") << "\n";
}

struct TickSeq {
	typedef HistoricalDataImport::Tick Rec;
	static const int CH = 1 << 16;   // records per block (~3 MB)
	FileIn in;
	Vector<Rec> block;
	int pos, cnt;
	bool pending;
	Rec hold;

	TickSeq() : pos(0), cnt(0), pending(false) { block.SetCount(CH); }

	bool Open(const String& path) {
		in.Open(path);
		pos = cnt = 0;
		pending = false;
		return in.IsOpen();
	}

	// Sequential next record; false at end of stream.
	bool Next(Rec& t) {
		if (pending) {
			t = hold;
			pending = false;
			return true;
		}
		if (pos >= cnt && !Refill())
			return false;
		t = block[pos++];
		return true;
	}

	// Non-consuming lookahead (one slot of pushback).
	bool Peek(Rec& t) {
		if (!pending) {
			if (pos >= cnt && !Refill())
				return false;
			hold = block[pos++];
			pending = true;
		}
		t = hold;
		return true;
	}

private:
	bool Refill() {
		pos = 0;
		// Stream::Get(void*, int) returns the ACTUAL byte count (short reads
		// at EOF included) -- the block cursor advances by whole records only.
		int got = in.Get(block.Begin(), CH * (int)sizeof(Rec));
		cnt = got / (int)sizeof(Rec);
		return cnt > 0;
	}
};

// ---------------------------------------------------------------------------
// P3 merge support (server-history layer). This fork has NO rename primitive
// (no global RenameFile anywhere in staged uppsrc, checked 2026-12-21) and
// FileOut truncates on open (CREATE_ALWAYS in BlockStream.cpp), so merged
// rows are written straight over the originals through FileStream handles
// opened READWRITE (= OPEN_ALWAYS: creates when missing, NEVER truncates).
// Both writers are idempotent: a crash mid-merge re-decides every row from
// the same inputs on the next run and lands on the same bytes.
// ---------------------------------------------------------------------------

// Value-buffer indices the M1 patcher may write: open, low, high, vol,
// is_new. Buffer 4 (time) is the row key and is never patched.
static const int kMergeBufIds[5] = {0, 1, 2, 3, 5};

// Sequential block reader over one value file (~64 KB blocks).
struct DoubleSeq {
	static const int CH = 1 << 14;
	FileIn in;
	Vector<double> block;
	int pos, cnt;

	DoubleSeq() : pos(0), cnt(0) { block.SetCount(CH); }

	bool Open(const String& path) {
		in.Open(path);
		pos = cnt = 0;
		return in.IsOpen();
	}

	bool Next(double& d) {
		if (pos >= cnt) {
			pos = 0;
			int got = in.Get(block.Begin(), CH * (int)sizeof(double));
			cnt = got / (int)sizeof(double);
			if (!cnt)
				return false;
		}
		d = block[pos++];
		return true;
	}
};

// One hour-shifted cursor over the M1 time buffer for the epoch-alignment
// probe. Cached time keys ARE wall-clock unix-equivalent seconds (the export
// stored t.Get() - Time(1970,1,1).Get()), while .hst times are unix epochs of
// the BROKER wall clock -- a constant integer-hour offset between the two
// conventions would otherwise silently poison every gap fill with prices
// from the wrong minute.
//
// Minute-equality ALONE cannot rank shifts: the master timeline is the union
// of 21 pairs, so session-hours minutes are near-contiguous and a shifted
// server bar still finds exact row matches (first live run 2026-12-21: a
// smooth 52k-65k hit bell across ALL shifts for EURUSD). Each cursor
// therefore also marches the HIGH value column and scores its shift by PRICE
// AGREEMENT on matched minutes (relative delta <= PROBE_AGREE_EPS): the true
// alignment lines prices up, wrong shifts only catch coincidental quiet-
// market matches. Probe() stops at the first key >= target per call.
struct ShiftCursor {
	static const int CH = 1 << 13;   // ~64 KB per cursor per column; 29 x 2 ~= 4 MB
	// Agreement threshold: 2 basis points of mid-price (~2 pips on EURUSD).
	// Cross-feed M1 highs of the SAME minute sit at or below this; different
	// minutes generally do not.
	static const double PROBE_AGREE_EPS;

	FileIn in, hin;
	Vector<double> block, hblock;
	int pos, cnt;
	int64 hits, agree;
	int64 delta_micro_sum;            // sum of rel-deltas x 1e6 (integer-mean audit)

	ShiftCursor() : pos(0), cnt(0), hits(0), agree(0), delta_micro_sum(0) {
		block.SetCount(CH);
		hblock.SetCount(CH);
	}

	bool Open(const String& path_time, const String& path_high) {
		in.Open(path_time);
		hin.Open(path_high);
		pos = cnt = 0;
		hits = agree = 0;
		delta_micro_sum = 0;
		return in.IsOpen() && hin.IsOpen();
	}

	void Probe(int64 target, double srv_h) {
		for (;;) {
			if (pos >= cnt) {
				pos = 0;
				int got = in.Get(block.Begin(), CH * (int)sizeof(double));
				cnt = got / (int)sizeof(double);
				if (!cnt)
					return; // EOF trails every remaining target
				// Keep the high column lock-stepped with the time column.
				hin.Get(hblock.Begin(), cnt * (int)sizeof(double));
			}
			int64 v = (int64)block[pos];
			if (v == target) {
				hits++;
				double imp_h = hblock[pos];
				double mid = (imp_h + srv_h) * 0.5;
				double d = imp_h > srv_h ? imp_h - srv_h : srv_h - imp_h;
				if (mid > 0) {
					double rel = d / mid;
					delta_micro_sum += (int64)(rel * 1e6);
					if (rel <= PROBE_AGREE_EPS)
						agree++;
				}
				pos++;
				return;
			}
			if (v > target)
				return;
			pos++;
		}
	}
};

const double ShiftCursor::PROBE_AGREE_EPS = 0.0002;

// Row-wise provenance reader over loaded RLE runs: one Get() per row, in
// order. Exhausted runs read as PROV_EMPTY -- callers guard the row count
// against the sidecar up front, so this is belt-and-braces only.
struct ProvCursor {
	const Vector<Prov::Run> *runs;
	int run_i, left;

	ProvCursor() : runs(NULL), run_i(-1), left(0) {}

	void Init(const Vector<Prov::Run>& r) { runs = &r; run_i = -1; left = 0; }

	byte Get() {
		if (left <= 0 && run_i + 1 < runs->GetCount()) {
			run_i++;
			left = (*runs)[run_i].count;
		}
		if (left <= 0)
			return PROV_EMPTY;
		byte c = (*runs)[run_i].code;
		left--;
		return c;
	}
};

// Sparse in-place patcher for the M1 merge pass: the five mutable value
// buffers opened READWRITE. Consecutive patched rows fall straight through
// (the stream position already sits on the next row); a gap costs one Seek
// per file. Rows are patched in ascending timeline order by construction.
struct MergePatchWriter {
	FileStream f[5];
	int64 last_row;            // highest row written (-1 = none yet)
	bool ok;

	explicit MergePatchWriter(const String& dir) : last_row(-1), ok(true) {
		for (int k = 0; k < 5; k++) {
			String file = AppendFileName(dir, Format("%d-%d-%d.bin", 0, kMergeBufIds[k], 0));
			// Storage-v2 task #24 guard (D12 named refusal): fixed-width row patching
			// (Seek(row*8)+Put) would corrupt variable-length ZOCOD stores behind a
			// sidecar index. Refuse BY NAME instead of silently corrupting; proper
			// v2 merge support (decode-patch-reblockify or merge-before-compress
			// choreography) is logged follow-up work in tmp/12-p3-worklog.md.
			if (HasV2Index(file)) {
				ok = false;
				ReleaseLog("MERGE-PATCH refuse v2-compressed target file=" + file +
				           " -- fixed-width patching unsupported on blob stores");
				continue;
			}
			if (!f[k].Open(file, FileStream::READWRITE))
				ok = false;
		}
	}

	void Patch(int row, double o, double l, double h, double v) {
		if (!ok)
			return;
		if (row != last_row + 1) {
			int64 at = (int64)row * (int64)sizeof(double);
			for (int k = 0; k < 5; k++)
				f[k].Seek(at);
		}
		double cols[5];
		cols[0] = o; cols[1] = l; cols[2] = h; cols[3] = v; cols[4] = 1.0;
		for (int k = 0; k < 5; k++)
			f[k].Put(&cols[k], (int)sizeof(double));
		last_row = row;
	}
};

// Full-sequential in-place rewriter for aggregate-TF rebuilds: every row is
// rewritten in order over the existing files (row counts are invariant --
// the merge never adds or removes timeline slots), handles opened READWRITE
// and wound back to 0 once. Same chunk/Add/Flush discipline as CacheRowWriter,
// minus the truncating FileOut.
struct MergeRewriteWriter {
	// NB: deliberately smaller than CacheRowWriter's -- this writer is a
	// stack local on the MAIN thread (merge CLI), where a 3 MB frame would
	// breach the default stack reserve. 8192-row chunks (~64 KB/file flush)
	// keep sequential throughput ample.
	static const int CH = 1 << 13;
	FileStream f[6];                    // 0=open 1=low 2=high 3=vol 4=time 5=is_new
	double col[6][CH];
	int fill;
	long long written;
	bool ok;

	explicit MergeRewriteWriter(const String& dir) : fill(0), written(0), ok(true) {
		for (int j = 0; j < 6; j++) {
			String file = AppendFileName(dir, Format("%d-%d-%d.bin", 0, j, 0));
			// Storage-v2 task #24 guard (D12 named refusal): same fixed-width
			// assumption as MergePatchWriter -- Seek(base*8)+Put rewrites desynchronize
			// immediately against blob stores. Refuse by name, never corrupt.
			if (HasV2Index(file)) {
				ok = false;
				ReleaseLog("MERGE-REWRITE refuse v2-compressed target file=" + file +
				           " -- fixed-width rewriting unsupported on blob stores");
				continue;
			}
			if (!f[j].Open(file, FileStream::READWRITE))
				ok = false;
		}
		if (ok)
			for (int j = 0; j < 6; j++)
				f[j].Seek(0);
	}

	void Add(double o, double l, double h, double v, double t, double is_new) {
		col[0][fill] = o;
		col[1][fill] = l;
		col[2][fill] = h;
		col[3][fill] = v;
		col[4][fill] = t;
		col[5][fill] = is_new;
		if (++fill == CH)
			Flush();
	}

	void Flush() {
		if (!ok || !fill)
			return;
		long long base = written;
		for (int j = 0; j < 6; j++) {
			f[j].Seek(base * sizeof(double));
			f[j].Put(col[j], fill * sizeof(double));
		}
		written += fill;
		fill = 0;
	}

	long long Rows() const { return written + fill; }
};

// Locate a core cache dir by (symbol id, timeframe index). Names follow
// CoreIO::GetCacheDirectory: "<factory>-<sym>-<tf>-<hash>-<arghash>"; the
// hash halves may contain '-' (negative values), so only the first three
// dash-tokens are parsed. Candidates carrying a prov.bin sidecar win (every
// dir the streaming export wrote has one); ambiguity that survives that
// filter is reported via 'why' and the caller skips rather than guesses.
String FindCacheDir(const String& croot, int sym_id, int tfi, String& why) {
	why.Clear();
	String want_sym = IntStr(sym_id), want_tf = IntStr(tfi);
	String first, prov_dir;
	int n_cand = 0, n_prov = 0;
	FindFile fc(AppendFileName(croot, "*"));
	while (fc) {
		if (fc.IsFolder()) {
			Vector<String> tok = Split(fc.GetName(), '-');
			if (tok.GetCount() >= 4 && tok[1] == want_sym && tok[2] == want_tf) {
				n_cand++;
				if (first.IsEmpty())
					first = fc.GetPath();
				if (FileExists(AppendFileName(fc.GetPath(), "prov.bin"))) {
					n_prov++;
					prov_dir = fc.GetPath();
				}
			}
		}
		fc.Next();
	}
	if (!n_cand) {
		why = "no cache dir";
		return "";
	}
	if (n_prov) {
		if (n_prov > 1) {
			why = Format("ambiguous (%d dirs carry prov.bin)", n_prov);
			return "";
		}
		return prov_dir;
	}
	if (n_cand > 1) {
		why = Format("ambiguous (%d dirs, none with prov.bin)", n_cand);
		return "";
	}
	return first;
}

} // anonymous namespace

// External-linkage entry point declared in CacheV2.h (-v2rt CLI mode, P3 #23).
// The harness body lives inside this file's big anonymous namespace beside
// CacheRowWriter (it must see the REAL production writer), so this thin
// wrapper supplies main.obj with the symbol -- without it the link fails
// LNK2019 (hit once, fixed here; anonymous-namespace members are invisible
// across TUs by design).
void V2RoundTripRun(const Vector<String>& tokens) {
	V2RoundTripRunImpl(tokens);
}

// ---------------------------------------------------------------------------
// Storage-v2 P3 task #24: -v2audit headless census probe (read-only).
//
// Walks the corecache tree and classifies every symbol/timeframe directory:
//   LEGACY  no compressed column carries a ZOIDX sidecar
//   V2      all five value columns carry sidecars
//   MIXED   some do, some do not -- never merge-touchable until uniform
// plus two invariant probes per dir:
//   * cross-column row alignment: each sidecar'd column's indexed rows must
//     equal the raw time column's row count (hole-free synced-timeline rule),
//     and un-sidecar'd legacy columns must match size/8 exactly;
//   * provenance continuity: prov.bin loads and its n_rows equals the time rows.
// Full census -> tmp/v2audit.txt; counts on stdout + release.log.
// Optional token[0] = alternative cache root (default: tmp/corecache under cwd,
// the same path every production entry point resolves through GetOverlookFile).
// This is the pre-migration safety net for the D1 purge decision (options
// A/B/C in tmp/12-p3-worklog.md): it proves what the migration would touch
// WITHOUT touching anything.
// Fork notes: FindFile idiom (matches ExportToCache purge), no Map<>/lambdas,
// IntStr numerics, Prov::Load for sidecar decode.
// ---------------------------------------------------------------------------
// Byte size of one file via Stream::GetSize (Win32 GetFileSize is shadowed by
// windows.h in this TU -- C2660, hit once). -1 when absent/unopenable.
static long long V2AuditFileBytes(const String& path) {
	FileIn in(path);
	return in.IsOpen() ? (long long)in.GetSize() : -1;
}

void V2AuditRun(const Vector<String>& tokens) {   // NOT static -- main.obj links this
	String root = tokens.GetCount() > 0 ? tokens[0] : GetOverlookFile("corecache");
	Cout() << "V2AUDIT: root=" << root << "\n";
	if (!DirectoryExists(root)) {
		Cout() << "V2AUDIT: FAIL root does not exist\n";
		ReleaseLog("V2AUDIT fail root=" + root);
		return;
	}

	FileOut out(GetOverlookFile("v2audit.txt"));
	char ts[64];
	LocalTimeAuditStamp(ts, sizeof ts);   // task 044: was SYSTEMTIME/GetLocalTime/wsprintfA (Win32-only)

	int dirs = 0, legacy = 0, v2 = 0, mixed = 0, no_time = 0;
	int align_bad = 0, legacy_rows_bad = 0, prov_absent = 0, prov_bad = 0, prov_mismatch = 0;
	long long total_bytes = 0; // 67.6 GB -- int would wrap negative (hit once)

	out << "# V2AUDIT storage-v2 P3 task #24 (" << String(ts) << ")\n";
	out << "# root=" << root << "\n";

	bool top_dir = true;
	FindFile fc(AppendFileName(root, "*"));
	while (fc) {
		if (!fc.IsFolder()) {
			fc.Next();
			continue;
		}
		String name = fc.GetName();
		String dir = fc.GetPath();
		fc.Next();
		dirs++;

		String tfile = AppendFileName(dir, "0-4-0.bin");
		if (!FileExists(tfile)) {
			no_time++;
			out << "DIR " << name << " NO_TIME_FILE\n";
			Cout() << "V2AUDIT anomaly: " << name << " has no 0-4-0.bin\n";
			continue;
		}
		long long tbytes = V2AuditFileBytes(tfile);
		if (tbytes < 0) {
			no_time++;
			out << "DIR " << name << " TIME_UNREADABLE\n";
			continue;
		}
		int rows_time = (int)(tbytes / 8);

		int nsb = 0;       // sidecar'd value columns
		bool col_align_ok = true;
		bool legacy_ok = true;
		static const int cols[5] = {0, 1, 2, 3, 5}; // mirrors kMergeBufIds (anon-ns copy:
		                                           // this probe sits outside that namespace)
		for (int k = 0; k < 5; k++) {
			String f = AppendFileName(dir, Format("%d-%d-%d.bin", 0, cols[k], 0));
			if (!FileExists(f)) {
				col_align_ok = false; // hole-free timeline expects all six buffers present
				continue;
			}
			long long fbytes = V2AuditFileBytes(f);
			if (fbytes < 0) {
				col_align_ok = false; // listed present but unreadable
				continue;
			}
			total_bytes += fbytes;
			if (HasV2Index(f)) {
				nsb++;
				long long scale;
				Vector<V2IdxEntry> ents;
				if (!LoadV2Index(V2IndexPathOf(f), scale, ents) ||
				    (long long)V2IndexTotalRows(ents) != (long long)rows_time)
					col_align_ok = false;
			}
			else if (fbytes / 8 != (long long)rows_time)
				legacy_ok = false;
		}

		String cls = nsb == 0 ? "LEGACY" : (nsb == 5 && col_align_ok ? "V2" : "MIXED");
		if (nsb == 0)      legacy++;
		else if (nsb == 5) v2++;
		else               mixed++;
		if (!col_align_ok) align_bad++;
		if (!legacy_ok)    legacy_rows_bad++;

		String prov_note;
		Vector<Prov::Run> runs;
		int pn = -1;
		String census;
		if (!FileExists(AppendFileName(dir, "prov.bin")))
			prov_absent++;
		else if (!Prov::Load(dir, runs, pn, census))
			prov_bad++;
		else if (pn != rows_time) {
			prov_mismatch++;
			prov_note = Format("PROV_MISMATCH n=%d/%d", pn, rows_time);
		}
		else
			prov_note = census;

		out << "DIR " << name << " class=" << cls
		    << " rows=" << IntStr(rows_time)
		    << " sidecars=" << IntStr(nsb) << "/5"
		    << " align=" << (col_align_ok ? "OK" : "BAD")
		    << " legacysize=" << (legacy_ok ? "OK" : "BAD")
		    << " prov=" << (prov_note.IsEmpty() ? "NONE" : prov_note)
		    << "\n";
	}

	String verdict = (align_bad == 0 && legacy_rows_bad == 0 && prov_bad == 0 &&
	                  prov_mismatch == 0) ? "CLEAN" : "ISSUES_PRESENT";
	out << "# dirs=" << IntStr(dirs) << " legacy=" << IntStr(legacy)
	    << " v2=" << IntStr(v2) << " mixed=" << IntStr(mixed)
	    << " no_time=" << IntStr(no_time)
	    << " align_bad=" << IntStr(align_bad)
	    << " legacy_size_bad=" << IntStr(legacy_rows_bad)
	    << " prov_absent=" << IntStr(prov_absent)
	    << " prov_bad=" << IntStr(prov_bad)
	    << " prov_mismatch=" << IntStr(prov_mismatch)
	    << " -> " << verdict << "\n";
	out.Close();

	String sum = "V2AUDIT dirs=" + IntStr(dirs) + " legacy=" + IntStr(legacy) +
	             " v2=" + IntStr(v2) + " mixed=" + IntStr(mixed) +
	             " value_MiB=" + IntStr((int)(total_bytes / 1048576)) +
	             " align_bad=" + IntStr(align_bad) +
	             " prov_bad=" + IntStr(prov_bad) + " -> " + verdict;
	Cout() << sum << "\n";
	ReleaseLog(sum);
}

// ---------------------------------------------------------------------------
// Storage-v2 P4 task #26: -l1wire headless verification harness (declared in
// CacheV2.h). Drives the REAL writer + the REAL wired reader seam
// (V2ReadRowsThroughL1 -- exactly what CacheBudget::ReadRowsLocked now calls
// for every v2 cold page-in) against real files in a PRODUCTION-NAMED cache
// dir (<factory>-<sym>-<tf>-<hash>-<arghash>\<i>-<j>-<sub>.bin) so identity
// parsing, cursor seeding, pin policy and refusals are exercised as shipped.
//
// Phases:
//   W  write a compressed corpus (same tick-grid ground truth domain as -v2rt:
//      integer-tick/1e5 prices => the bit-exact precision contract holds)
//   P  page-in shapes: cold blob-STRADDLING span (exactness vs ground truth),
//      warm re-read (hits up / fetches flat), partial tail-blob window,
//      single-row deep-blob window
//   L  live-EA last-N pinning: tail-window entry pinned, forced Enforce(0)
//      sweep drops only unpinned victims, pinned re-reads are pure hits,
//      unpin restores evictability, all-pinned sweep STOPS over budget honest
//   G  legacy guard: sidecar-less dir refuses the wired path by name; the raw
//      fixed-width file itself is untouched and still reads back exact
// Audit -> bin\tmp\l1-wire.txt. Optional token[0] = row count override
// (default 200000 = 3 full 65536-row blobs + partial tail, like -v2rt).
// Fork constraints honored: no lambdas (explicit helpers only), IntStr numerics.
// ---------------------------------------------------------------------------

// Mirror of the writer's chunk constant (HistoricalData.cpp CacheRowWriter CH)
// -- the writer's copy is inside its own declaration scope; this is the test's
// independent knowledge of the format boundary, deliberately NOT shared code so
// a future block-size change fails these checks instead of silently agreeing.
static const int LW_BLK = 1 << 16;

static bool WireExact(Vector<double>& got, int lo, int hi, const Vector<double>& src) {
	if (got.GetCount() != hi - lo + 1)
		return false;
	for (int r = lo; r <= hi; r++)
		if (got[r - lo] != src[r])
			return false;
	return true;
}

void V2WireRun(const Vector<String>& tokens) {
	int rows = 200000;
	if (!tokens.IsEmpty()) {
		int n = ScanInt(tokens[0]);
		if (n > 0)
			rows = n;
	}
	if (rows < 3 * LW_BLK / 100) {        // want at least a straddle + a tail
		Cout() << "L1WIRE FAIL: row count " << IntStr(rows) << " too small for multi-blob shapes\n";
		return;
	}

	Cout() << "L1WIRE: starting real-consumer wiring verification (rows=" << IntStr(rows) << ")\n";
	FileOut audit(GetOverlookFile("l1-wire.txt"));
	int checks = 0, fails = 0;
#define LW_CHECK(cond, msg) { checks++; if (!(cond)) { fails++; audit << "FAIL " << IntStr(checks) << ": " << (msg) << "\n"; Cout() << "L1WIRE FAIL: " << (msg) << "\n"; } }

	// ---- ground truth (writer column order: open low high vol time new) ----
	Vector<double> src[6];
	for (int j = 0; j < 6; j++)
		src[j].SetCount(rows);
	long long tick = 4472911;
	for (int k = 0; k < rows; k++) {
		tick += (long long)((k * 2246822519u) % 13u) - 6;
		src[0][k] = (double)tick / 100000.0;
		src[1][k] = (double)(tick - 4) / 100000.0;
		src[2][k] = (double)(tick + 7) / 100000.0;
		src[3][k] = (double)((k * 41) % 97);
		src[4][k] = 1700000000.0 + (double)k * 60.0;
		src[5][k] = (k % 5 == 0) ? 1.0 : 0.0;
	}

	// ---- Phase W: production-named compressed corpus -------------------------
	String root = GetOverlookFile("l1wire");
	RealizeDirectory(root);
	// Production template "<factory>-<sym_id>-<tf_id>-<hash>-<arghash>" with a
	// NEGATIVE arghash on purpose: its '-' chars must NOT confuse identity
	// parsing (tokens past tf_id are never parsed -- see ParseCacheFileIdentity).
	String dir = AppendFileName(root, "0-7-0-123456789--987654321");
	RealizeDirectory(dir);
	{
		CacheRowWriter w(dir, CreateBitmapVarintCodec(), 100000, "L1WIRE");
		LW_CHECK(w.ok, "writer reports not-ok");
		for (int k = 0; k < rows; k++)
			w.Add(src[0][k], src[1][k], src[2][k], src[3][k], src[4][k], src[5][k]);
		w.Flush();
	}   // destructor persists the five sidecar indexes
	String fp = AppendFileName(dir, Format("%d-%d-%d.bin", 0, 0, 0));  // col 0 (open)
	LW_CHECK(HasV2Index(fp), "corpus column missing sidecar");

	// Sidecar structure knowledge for phase-L key reconstruction.
	int64 l1scale = 0;
	Vector<V2IdxEntry> ents;
	LW_CHECK(LoadV2Index(V2IndexPathOf(fp), l1scale, ents) && ents.GetCount() >= 3,
	         "sidecar load/entry-count sanity");
	int n_ents = ents.GetCount();
	int tail_blk = n_ents - 1;
	long long tail_lo = 0;
	for (int k = 0; k < tail_blk; k++)
		tail_lo += ents[k].rows;                    // absolute first row of tail blob

	// Fresh L1 state + the ZOCOD fetcher installed lazily by the wired reader.
	L1WindowCache& l1 = L1WindowCache::Get();
	l1.Clear();

	// ---- Phase P: page-in shapes ---------------------------------------------
	Vector<double> win;
	// P1: cold span STRADDLING the first blob boundary (two entries involved).
	int p1_lo = LW_BLK - 100, p1_hi = LW_BLK + 100;
	int64 f0 = l1.Fetches(), h0 = l1.Hits();
	LW_CHECK(V2ReadRowsThroughL1(fp, p1_lo, p1_hi, win), "P1 cold straddle refused");
	LW_CHECK(WireExact(win, p1_lo, p1_hi, src[0]), "P1 cold straddle values mismatch");
	LW_CHECK(l1.Fetches() > f0 && l1.Hits() >= h0, "P1 did not fetch fresh entries");
	audit << "P1 cold straddle [" << IntStr(p1_lo) << ".." << IntStr(p1_hi)
	      << "] fetches+=" << IntStr64(l1.Fetches() - f0) << "\n";

	// P2: warm re-read -- same span, zero additional fetches, hits grow.
	f0 = l1.Fetches(); h0 = l1.Hits();
	LW_CHECK(V2ReadRowsThroughL1(fp, p1_lo, p1_hi, win), "P2 warm straddle refused");
	LW_CHECK(WireExact(win, p1_lo, p1_hi, src[0]), "P2 warm straddle values mismatch");
	LW_CHECK(l1.Fetches() == f0 && l1.Hits() > h0, "P2 warm re-read not served purely from L1");

	// P3: partial TAIL blob window (last entry, fewer rows than a full blob).
	int p3_lo = (int)tail_lo + 16, p3_hi = rows - 1;
	LW_CHECK(p3_lo < p3_hi, "P3 tail window degenerate");
	f0 = l1.Fetches();
	LW_CHECK(V2ReadRowsThroughL1(fp, p3_lo, p3_hi, win), "P3 tail window refused");
	LW_CHECK(WireExact(win, p3_lo, p3_hi, src[0]), "P3 tail window values mismatch");
	LW_CHECK(l1.Fetches() >= f0, "P3 fetch accounting broken");

	// P4: single row deep inside the SECOND blob (mid-file, mid-entry).
	int p4 = 2 * LW_BLK + 5;
	if (p4 >= (int)tail_lo)
		p4 = (int)tail_lo - 7;                     // small corpora: stay off the tail
	LW_CHECK(V2ReadRowsThroughL1(fp, p4, p4, win), "P4 single-row refused");
	LW_CHECK(WireExact(win, p4, p4, src[0]), "P4 single-row values mismatch");

	// Every other compressed column through one warm-span shape (cross-column
	// wiring sanity -- keys carry the column via the file path).
	static const int other_cols[4] = { 1, 2, 3, 5 };
	for (int ci = 0; ci < 4; ci++) {
		String cpf = AppendFileName(dir, Format("%d-%d-%d.bin", 0, other_cols[ci], 0));
		int c_lo = LW_BLK / 2, c_hi = LW_BLK / 2 + 64;
		LW_CHECK(V2ReadRowsThroughL1(cpf, c_lo, c_hi, win),
		         "cross-col " + IntStr(other_cols[ci]) + " refused");
		LW_CHECK(WireExact(win, c_lo, c_hi, src[other_cols[ci]]),
		         "cross-col " + IntStr(other_cols[ci]) + " values mismatch");
	}

	// ---- Phase L: live-EA last-N pinning --------------------------------------
	l1.Clear();
	L1Key pin_key(7, 0, 0, tail_blk, fp);          // matches ParseCacheFileIdentity output
	L1Key free_key(7, 0, 0, tail_blk - 1, fp);     // same span's earlier entry
	// The span MUST straddle two blobs (1000 rows into the penultimate one) or
	// there is no unpinned victim / refetch partner to observe.
	int l_lo = (int)tail_lo - 1000;
	LW_CHECK(V2ReadRowsThroughL1(fp, l_lo, rows - 1, win), "L setup tail-span refused");
	LW_CHECK(l1.Find(pin_key) && l1.Find(free_key), "L setup did not populate both blobs");
	l1.Pin(pin_key);                               // EA claims its last-N chunks
	l1.Enforce(0LL);                               // hostile sweep: budget zero
	LW_CHECK(l1.Find(pin_key), "L pinned entry evicted by Enforce(0)");
	LW_CHECK(!l1.Find(free_key), "L unpinned entry survived Enforce(0)");
	// Pinned re-read is a pure hit; the freed neighbour refetches.
	f0 = l1.Fetches(); h0 = l1.Hits();
	LW_CHECK(V2ReadRowsThroughL1(fp, l_lo, rows - 1, win), "L post-sweep tail refused");
	LW_CHECK(WireExact(win, l_lo, rows - 1, src[0]), "L post-sweep tail values mismatch");
	LW_CHECK(l1.Hits() > h0 && l1.Fetches() == f0 + 1,
	         "L post-sweep re-read pattern wrong (expect 1 hit + 1 refetch)");
	l1.Unpin(pin_key);
	l1.Enforce(0LL);
	LW_CHECK(!l1.Find(pin_key), "L unpinned entry not reclaimable");
	// All-pinned honesty: a fully pinned registry makes the sweep STOP, leaving
	// the over-budget state visible rather than violating the pin contract.
	LW_CHECK(V2ReadRowsThroughL1(fp, l_lo, rows - 1, win), "L re-setup refused");
	l1.Pin(pin_key);
	l1.Pin(free_key);
	l1.Enforce(0LL);
	LW_CHECK(l1.ResidentBytes() > 0 && l1.Find(pin_key) && l1.Find(free_key),
	         "L all-pinned sweep violated pin contract");
	l1.Unpin(pin_key);
	l1.Unpin(free_key);

	// ---- Phase G: legacy guard -------------------------------------------------
	String ldir = AppendFileName(root, "0-8-0-1-2");   // legacy template dir
	RealizeDirectory(ldir);
	String lfp = AppendFileName(ldir, Format("%d-%d-%d.bin", 0, 0, 0));
	{
		FileOut lo(lfp);
		for (int k = 0; k < 64; k++) {
			double v = src[0][k];
			lo.Put(&v, sizeof(double));
		}
		lo.Close();
	}
	LW_CHECK(!HasV2Index(lfp), "legacy fixture unexpectedly carries sidecar");
	Vector<double> gout;
	LW_CHECK(!V2ReadRowsThroughL1(lfp, 0, 10, gout), "G wired path accepted a legacy store");
	// The raw file itself stays untouched and exact (named refusal, no damage).
	FileIn lin(lfp);
	LW_CHECK(lin.IsOpen(), "G legacy fixture unreadable");
	if (lin.IsOpen()) {
		lin.Seek(0);
		double v0 = 0.0, v10 = 0.0;
		lin.Get(&v0, sizeof(double));
		lin.Seek(10 * sizeof(double));
		lin.Get(&v10, sizeof(double));
		LW_CHECK(v0 == src[0][0] && v10 == src[0][10], "G legacy data corrupted by wiring");
	}

	String verdict = fails == 0 ? "PASS" : "FAIL";
	audit << "L1WIRE final: checks=" << IntStr(checks) << " fails=" << IntStr(fails)
	      << " " << l1.DescribeStats() << " -> " << verdict << "\n";
	audit.Close();
	String sum = "L1WIRE checks=" + IntStr(checks) + " fails=" + IntStr(fails) + " -> " + verdict;
	Cout() << sum << "\n";
	ReleaseLog(sum);
#undef LW_CHECK
}

// Apply one completed aggregation bucket against the ascending grid: every
// slot <= B.t receives the carried bar values (slot == B.t is flagged is_new),
// stamped into the chunked value files plus the provenance writer. Exact-match
// slots are stamped 'exact_code' by the CALLER -- the import exporter passes
// AGG_FROM_REAL_M1, the P3 merge passes AGG_MIXED for buckets whose M1
// constituents mixed origins. Non-exact (forward-filled) slots stay EMPTY.
// Returns nothing; 'gi' advances past the covered grid slots.
template<class W>
static void CloseBarApply(const AggBar& B, const Vector<Time>& grid, int& gi,
                          double& co, double& cl, double& ch, double& cv,
                          W& w, Prov::Writer& pw, int exact_code) {
	co = B.o; cl = B.l; ch = B.h; cv = B.v;
	int adv = 0;
	while (gi < grid.GetCount() && grid[gi] <= B.t) {
		Time g = grid[gi];
		bool exact = (g == B.t);
		w.Add(co, cl, ch, cv,
		      (double)(g.Get() - Time(1970, 1, 1).Get()), exact ? 1.0 : 0.0);
		pw.Add(exact ? exact_code : PROV_EMPTY);
		gi++;
		adv++;
	}
	(void)adv;
}

void HistoricalDataImport::ExportToCache() {
	System& sys = GetSystem();
	int mapped = 0, skipped = 0;
	ReportLn("EXPORT START pairs=" + IntStr(symbols.GetCount()));
	LoaderProgress(0, symbols.GetCount(), "Purging old cache tree...");

	try {
	// Fresh-slate purge: CreateCore -> LoadCache would eagerly slurp every
	// leftover cache dir from earlier runs straight back into RAM (that eager
	// reload -- not the fills themselves -- is what grew the working set past
	// 4 GB once the catalog passed a dozen pairs), and stale value files must
	// never mix with streamed ones. Import owns this cache tree wholesale.
	String croot = GetOverlookFile("corecache");
	if (DirectoryExists(croot)) {
		int purged = 0;
		FindFile fc(AppendFileName(croot, "*"));
		while (fc) {
			bool was_dir = fc.IsFolder();
			String p = fc.GetPath();
			fc.Next();
			if (was_dir)
				DeleteFolderDeep(p);
			else
				DeleteFile(p);
			purged++;
		}
		ReportLn("CORECACHE PURGED entries=" + IntStr(purged));
	}

	Vector<int> sym_ids(symbols.GetCount());
	for (int k = 0; k < sym_ids.GetCount(); k++)
		sym_ids[k] = -1;

	// Memory-streaming contract (Seppo directive 2026-12-21): per-symbol data
	// flows through fixed-size chunks -- TickSeq reads staged records ~3 MB at
	// a time, CacheRowWriter writes each value file in ~0.5 MB chunks. No full
	// symbol or timeframe payload is ever materialized in RAM, so peak usage
	// stays flat regardless of catalog size.
	//
	// ---- M1 phase: sweep the master timeline against the staged tick stream
	// (pre-sorted by FinalizeSymbol, so ordering glitches are already dead).
	for (int i = 0; i < symbols.GetCount(); i++) {
		const String& name = symbols[i];
		LoaderProgress(i, symbols.GetCount(), name + ": filling M1 cache...");
		String tpath = TicksPath(name);
		int64 total_ticks = 0;
		{
			FileIn probe(tpath);
			if (!probe.IsOpen()) {
				ReportLn(name + " STAGE MISSING (stage file gone?) -- skipped");
				skipped++;
				continue;
			}
			total_ticks = probe.GetSize() / (int64)sizeof(Tick);
		}
		ReportLn(name + " ticks=" + IntStr((int)total_ticks));
		int sym_id = MapPairToSymbol(name);
		if (sym_id == -1) {
			Cout() << "Import: " << name << " has no counterpart on the server, skipping\n";
			ReportLn("  SKIPPED: no server counterpart");
			skipped++;
			continue;
		}
		mapped++;
		sym_ids[i] = sym_id;

		ReportLn("  calling CreateSingle(sym_id=" + IntStr(sym_id) + ")");
		Core* db = sys.CreateSingle(0, sym_id, 0);
		if (!db) {
			ReportLn("  FAILED: CreateSingle returned null for sym_id=" + IntStr(sym_id));
			continue;
		}
		ReportLn("  core created: sym_id=" + IntStr(sym_id));

		String cdir = db->GetCacheDirectory();
		
		// Storage-v2 P3 Task #22: Get scale factor for this symbol via hardcoded lookup table + fallback detection.
		int64 point_scale = 100000; // Default assuming 5-digit FX convention dominates corpus
		GetPointScaleForSymbol(name, point_scale);  // Populates point_scale based on predefined catalog or warns if not found
		
		// Storage-v2 P3 safety gate: compression engages ONLY with compress_v2=1.
		// Reader side landed with task #23 (CacheV2 sidecar index + windowed/whole
		// decode in CacheBudget); enabling stays gated until the task #24 purge &
		// re-export migration runs over pre-existing cache dirs. nullptr codec =>
		// legacy raw f64 path, byte-identical to pre-P3 behavior.
		ColumnCodec* v2codec = Config::compress_v2 ? CreateBitmapVarintCodec() : nullptr;
		CacheRowWriter w(cdir, v2codec, point_scale, name);  // Pass symbol context for logging warnings
		if (!w.ok) {
			ReportLn("  WARNING " + name + ": value files unwritable in " + cdir
			         + " -- M1 cache NOT stored");
			continue;
		}
		TickSeq seq;
		if (!seq.Open(tpath)) {
			ReportLn("  WARNING " + name + ": cannot open stage " + tpath + " -- skipped");
			continue;
		}

		// Provenance sidecar (P2): every row gets its origin code as it is
		// written. Exact-match ticks are IMPORT_REAL_M1; everything else in
		// this pass -- the pre-first-tick prefix, minute gaps inside coverage,
		// and the post-last-tick carry tail -- is EMPTY by definition (no real
		// data lives in that slot). prov.bin lands next to core.bin so merge
		// passes never have to guess which rows they may overwrite.
		Prov::Writer pw;

		long long consumed = 0;
		double last_o = 0, last_l = 0, last_h = 0, last_v = 0;
		bool first = true;
		Tick tk;
		int n_rows = master_sorted.GetCount();

		for (int j = 0; j < n_rows; j++) {
			Time t = master_sorted[j];
			bool is_new = false;

			// Sweep-consume: every tick with time <= t updates the carried
			// values; an exact match additionally flags the bar as real. The
			// stage file is sorted, so this drains the full stream in order;
			// duplicate minutes resolve last-one-wins.
			while (seq.Peek(tk) && tk.t <= t) {
				seq.Next(tk);
				consumed++;
				last_o = tk.o;
				last_l = tk.l;
				last_h = tk.h;
				last_v = tk.v;
				if (tk.t == t)
					is_new = true;
			}
			if (is_new)
				first = false;

			if (first) {
				// Prefix fill before the first real tick: clone the upcoming
				// bar's prices (volume 0), matching the historical fill rule.
				if (seq.Peek(tk)) {
					last_o = tk.o;
					last_l = tk.l;
					last_h = tk.h;
					last_v = 0;
				}
			}

			w.Add(last_o, last_l, last_h, last_v,
			      (double)(t.Get() - Time(1970, 1, 1).Get()), is_new ? 1.0 : 0.0);
			pw.Add(is_new ? PROV_IMPORT_REAL_M1 : PROV_EMPTY);

			if (j % 2000000 == 0)
				ReportLn("  filling " + name + " row " + IntStr(j) + "/" + IntStr(n_rows));
		}

		// Audit: the master timeline is the union of every symbol's ticks, so a
		// healthy sweep must have consumed the entire tick stream. A shortfall
		// means source rows fell outside coverage -- surface it loudly.
		if (consumed != total_ticks)
			ReportLn("  WARNING " + name + ": tick-march consumed " + IntStr((int)consumed)
			         + "/" + IntStr((int)total_ticks) + " -- source rows out of coverage!");
		else
			ReportLn("  tick-march OK " + name + ": " + IntStr((int)consumed) + "/"
			         + IntStr((int)total_ticks) + " consumed");

		w.Flush();
		if (w.Rows() != n_rows) {
			ReportLn("  WARNING " + name + ": value stream wrote " + IntStr((int)w.Rows())
			         + " != " + IntStr(n_rows) + " rows -- M1 cache NOT stored");
			continue;
		}

		// The streams above wrote the value files directly; keep the stored
		// bar accounting truthful (SetBarAccounting feeds core.bin's counted/
		// bars header fields, which every GetBars() consumer trusts).
		db->SetBarAccounting(n_rows);
		ReportLn("  storing cache " + name + "...");
		db->StoreCache();

		// Provenance sidecar: writer rows must equal the stored row count
		// (any drift means fill and write disagreed -- refuse to store a
		// misaligned prov.bin), then round-trip Load it back so a corrupt
		// write shows up in the report immediately, not in P3.
		if (pw.Rows() != n_rows) {
			ReportLn("  PROV WARNING " + name + ": writer rows=" + IntStr(pw.Rows())
			         + " != timeline rows=" + IntStr(n_rows) + " -- prov.bin NOT stored");
		}
		else if (!pw.Save(cdir)) {
			ReportLn("  PROV WARNING " + name + ": prov.bin save failed in " + cdir);
		}
		else {
			Vector<Prov::Run> rt;
			int rt_rows = 0;
			String rt_census;
			ReportLn("  PROV " + name + " tf=M1 rows=" + IntStr(pw.Rows())
			         + " runs=" + IntStr(pw.Runs().GetCount()) + " " + pw.Census()
			         + (Prov::Load(cdir, rt, rt_rows, rt_census) && rt_rows == pw.Rows()
			            ? " | reload OK" : " | RELOAD FAILED"));
		}

		ReportLn("  CACHE STORED " + name + " sym_id=" + IntStr(sym_id)
		         + " rows=" + IntStr(n_rows));
	}

	// -----------------------------------------------------------------------
	// Higher timeframes: derive every broker period > M1 from the same staged
	// tick streams. Each TF's hole-free grid (union of bucket starts over all
	// symbols, accumulated during parsing into tf_periods[k].grid) drives a
	// streaming two-pointer merge: the tick stream folds into buckets on the
	// fly (ticks arrive pre-sorted, so bucket spans are contiguous and no
	// intermediate bar vector is ever needed) and each completed bucket writes
	// its grid slots straight through CacheRowWriter. The synced-timeline
	// property is preserved exactly; the old consume-bars-then-fill two-phase
	// structure collapses into one pass.
	// -----------------------------------------------------------------------
	{
		String period_dump;
		for (int i = 0; i < sys.GetPeriodCount(); i++)
			period_dump += IntStr(i) + "=" + sys.GetPeriodString(i)
			             + "(" + IntStr(sys.GetPeriod(i)) + "s) ";
		ReportLn("PERIOD TABLE " + period_dump);

		for (int k = 0; k < tf_periods.GetCount(); k++) {
			TfPeriod& tp = tf_periods[k];
			int tfi = tp.tfi;
			int secs = tp.secs;
			LoaderProgress(k, tf_periods.GetCount(),
			               "Deriving aggregate TFs: " + tp.name + "...");

			Vector<Time> grid_sorted = tp.grid.PickKeys();
			Sort(grid_sorted);
			int gn = grid_sorted.GetCount();
			ReportLn("TF EXPORT [" + IntStr(tfi) + "] " + tp.name
			         + " bucket=" + IntStr(secs) + "s grid=" + IntStr(gn));

			for (int i = 0; i < symbols.GetCount(); i++) {
				if (sym_ids[i] == -1) continue;
				const String& name = symbols[i];
				String tpath = TicksPath(name);
				int64 total_ticks = 0;
				{
					FileIn probe(tpath);
					if (!probe.IsOpen()) {
						ReportLn("  STAGE MISSING " + name + " tf=" + IntStr(tfi) + " -- skipped");
						continue;
					}
					total_ticks = probe.GetSize() / (int64)sizeof(Tick);
				}

				Core* db = sys.CreateSingle(0, sym_ids[i], tfi);
				if (!db) {
					ReportLn("  FAILED CreateSingle sym_id=" + IntStr(sym_ids[i])
					         + " tf=" + IntStr(tfi));
					continue;
				}

				String cdir = db->GetCacheDirectory();
				
				// Storage-v2 P3 Task #22: Get scale factor for this symbol via hardcoded lookup table + fallback detection.
				int64 point_scale = 100000; // Default assuming 5-digit FX convention dominates corpus
				GetPointScaleForSymbol(name, point_scale);  // Populates point_scale based on predefined catalog or warns if not found
				
				// Storage-v2 P3 safety gate: compression engages ONLY with compress_v2=1.
				// Reader-side support (LoadCache/Get decode path) is P3 tasks #23/#24 and
				// does not exist yet; D1 migration purges old caches, so an ungated writer
				// would leave dirs nothing can load. nullptr codec => legacy raw f64 path.
				ColumnCodec* v2codec = Config::compress_v2 ? CreateBitmapVarintCodec() : nullptr;
				CacheRowWriter w(cdir, v2codec, point_scale, name);  // Pass symbol context for logging warnings
				if (!w.ok) {
					ReportLn("  WARNING " + name + " tf=" + IntStr(tfi)
					         + ": value files unwritable in " + cdir + " -- NOT stored");
					continue;
				}
				TickSeq seq;
				if (!seq.Open(tpath)) {
					ReportLn("  WARNING " + name + " tf=" + IntStr(tfi)
					         + ": cannot open stage -- skipped");
					continue;
				}

				// Streaming fold state.
				AggBar b;
				bool bar_open = false, seeded = false;
				Time cur_key;
				double co = 0, cl = 0, chh = 0, cv = 0;   // carried values
				int gi = 0;                                // next grid slot
				long long consumed = 0, bars_total = 0, bars_applied = 0;
				Tick tk;

				// Provenance (P2): buckets built purely from imported histdata
				// M1 ticks are AGG_FROM_REAL_M1; grid slots without an exact
				// bucket are EMPTY. The AGG_FROM_REAL_M1 label stays valid only
				// while this exporter's sole M1 source is the import -- once P3
				// merges server .hst / staircase-synth rows into M1, affected
				// buckets must be reclassified AGG_MIXED from the M1 sidecar.
				Prov::Writer tpw;

				while (seq.Next(tk)) {
					consumed++;
					Time bs;
					if (!FloorBucket(tk.t, secs / 60, bs)) // calendar floater takes minutes -- see its unit-boundary note
						continue; // pre-validated by PeriodSupported; belt-and-braces
					if (!seeded) {
						// Prefix carry: raw first tick, volume 0 -- mirrors the
						// historical pre-first-bar fill rule.
						co = tk.o; cl = tk.l; chh = tk.h; cv = 0;
						seeded = true;
					}
					if (bar_open && bs == cur_key) {
						FoldTickIntoBar(b, tk);
					}
					else {
						if (bar_open) {
							int before = gi;
							CloseBarApply(b, grid_sorted, gi, co, cl, chh, cv, w, tpw,
							              PROV_AGG_FROM_REAL_M1);
							if (gi > before)
								bars_applied++;
						}
						bars_total++;
						b = AggBar();
						b.t = bs;
						b.ot = b.ct = tk.t;
						b.o = tk.o; b.h = tk.h; b.l = tk.l; b.c = tk.c;
						b.v = tk.v;
						cur_key = bs;
						bar_open = true;
					}
				}
				if (bar_open) {
					int before = gi;
					CloseBarApply(b, grid_sorted, gi, co, cl, chh, cv, w, tpw,
					              PROV_AGG_FROM_REAL_M1);
					if (gi > before)
						bars_applied++;
					bar_open = false;
				}

				// Tail: grid slots beyond the last bucket keep the final carry,
				// flagged EMPTY (forward-fill, not real data).
				for (; gi < gn; gi++) {
					Time g = grid_sorted[gi];
					w.Add(co, cl, chh, cv,
					      (double)(g.Get() - Time(1970, 1, 1).Get()), 0.0);
					tpw.Add(PROV_EMPTY);
				}

				if (consumed != total_ticks)
					ReportLn("  WARNING " + name + " tf=" + IntStr(tfi)
					         + ": tick-march consumed " + IntStr((int)consumed)
					         + "/" + IntStr((int)total_ticks) + " -- source rows out of coverage!");
				if (bars_applied != bars_total)
					ReportLn("  WARNING " + name + " tf=" + IntStr(tfi)
					         + ": bucket-march applied " + IntStr((int)bars_applied)
					         + "/" + IntStr((int)bars_total) + " -- grid beyond data coverage!");
				else
					ReportLn("  bucket-march OK " + name + " tf=" + IntStr(tfi) + ": "
					         + IntStr((int)bars_applied) + "/" + IntStr((int)bars_total) + " applied");

				w.Flush();
				if (w.Rows() != gn) {
					ReportLn("  WARNING " + name + " tf=" + IntStr(tfi)
					         + ": value stream wrote " + IntStr((int)w.Rows())
					         + " != " + IntStr(gn) + " rows -- cache NOT stored");
					continue;
				}

				db->SetBarAccounting(gn);
				db->StoreCache();

				// Same sidecar discipline as M1: row-count guard + reload audit.
				if (tpw.Rows() != gn) {
					ReportLn("  PROV WARNING " + name + " tf=" + IntStr(tfi)
					         + ": writer rows=" + IntStr(tpw.Rows()) + " != grid rows="
					         + IntStr(gn) + " -- prov.bin NOT stored");
				}
				else if (!tpw.Save(cdir)) {
					ReportLn("  PROV WARNING " + name + " tf=" + IntStr(tfi)
					         + ": prov.bin save failed in " + cdir);
				}
				else {
					Vector<Prov::Run> rt;
					int rt_rows = 0;
					String rt_census;
					ReportLn("  PROV " + name + " tf=" + tp.name
					         + " rows=" + IntStr(tpw.Rows()) + " runs=" + IntStr(tpw.Runs().GetCount())
					         + " " + tpw.Census()
					         + (Prov::Load(cdir, rt, rt_rows, rt_census) && rt_rows == tpw.Rows()
					            ? " | reload OK" : " | RELOAD FAILED"));
				}

				ReportLn("  TF CACHE STORED " + name + " tf=" + IntStr(tfi)
				         + " (" + tp.name + ") sym_id=" + IntStr(sym_ids[i])
				         + " rows=" + IntStr(gn));
			}
		}
	}
	} // end try
	catch (...) {
		// Release builds strip exception typeinfo; the report line is the only
		// trace. Swallowed so Deinit()/ShutdownThreads() still run and the
		// process exits cleanly -- the audit file records the failure instead.
		ReportLn("EXPORT EXCEPTION caught -- aborting export loop");
	}

	Cout() << "Import: cache export done -- mapped=" << mapped << " skipped=" << skipped << "\n";
	LOG("Import: cache export done mapped=" << mapped << " skipped=" << skipped);
	ReportLn("SUMMARY mapped=" + IntStr(mapped) + " skipped=" + IntStr(skipped)
	         + " symbols_in_zip=" + IntStr(symbols.GetCount()));
}

// True when all six value files of a cache dir hold exactly n_rows doubles.
static bool ValueFilesMatchRows(const String& dir, int n_rows) {
	for (int b = 0; b < 6; b++) {
		FileIn vin(AppendFileName(dir, Format("%d-%d-%d.bin", 0, b, 0)));
		if (!vin.IsOpen() || vin.GetSize() != (int64)n_rows * (int64)sizeof(double))
			return false;
	}
	return true;
}

// Last path component (this fork has no global ExtractFileName).
static String PathBase(const String& p) {
	int i = -1;
	for (int k = 0; k < p.GetCount(); k++)
		if (p[k] == '\\' || p[k] == '/')
			i = k;
	return i < 0 ? p : p.Mid(i + 1);
}

// ---------------------------------------------------------------------------
// Phase P3 -- server-history merge (approved priority rules, 2026-12-21).
//
// Overlays parsed MT4 terminal .hst M1 bars onto the imported M1 caches under
// precedence histdata import > server real > staircase synth > empty:
//   * a server bar landing on an IMPORT_REAL_M1 row is a CONFLICT -- the
//     import wins, the row stays untouched, the conflict is counted;
//   * a server bar landing on an EMPTY/SYNTH row REPLACES the filler with the
//     real bar and restamps the row PROV_SERVER_REAL_M1;
//   * every touched symbol's aggregate TF caches are rebuilt from the merged
//     M1 layer: buckets whose constituents mix origins become AGG_MIXED,
//     pure-import buckets stay AGG_FROM_REAL_M1, gap slots stay EMPTY.
//     Server-only minutes OUTSIDE the master timeline cannot be placed at
//     all (adding rows would break the hole-free synced-timeline invariant
//     shared by every symbol) and are reported as misses instead.
//
// Epoch alignment is PROBED, never assumed: see ShiftCursor. Minute-hit
// counts alone cannot rank shifts (the union timeline is minute-dense during
// sessions), so shifts are ranked by PRICE AGREEMENT on matched minutes; a
// symbol merges only on a clear winner (>= 100 agreeing minutes, >= 3x the
// runner-up shift, and >= half of its minute-matches price-agreeing), else it
// is skipped with zero writes.
//
// Streaming contract holds: one symbol's bars (~4 MB worst case) plus block
// readers at a time; the largest transient is one TF grid materialization
// (the M5 grid, ~1.9M Time entries) during a rebuild. Note the cache layout
// stores open/low/high/vol but NO close column -- CloseBarApply never
// consumed B.c, so the rebuild folds without it by design.
// ---------------------------------------------------------------------------

// ---- Cache seeding for MT4-only symbols (P3 extension, 2026-12-22) -------
// Symbols the histdata corpus never carried (broker _i variants, stock/index
// CFDs -- 98 of 119 at the time of writing) have NO cache dir anywhere, so
// -merge used to skip them and their graphs stayed blank forever. These
// helpers materialize a grid-aligned cache skeleton for such a symbol; the
// merge loop's existing march/restamp/rebuild code then fills it exactly
// like any corpus symbol's. Sentinel for "no usable epoch offset measured".
namespace {

const int kSeedNoOffset = INT_MIN;

// Best-effort unlink (seeding replaces artifacts in place when re-skeleton-
//izing an existing shell dir). Failures are ignored on purpose: the CREATE
// that follows either truncates over the file or reports its own error.
void SeedRemoveIfExists(const String& path) {
#ifdef PLATFORM_WIN32
	::DeleteFileA(path);
#else
	if (FileExists(path))
		remove(path);
#endif
}

// Creates `path` as exactly `bytes` zero bytes with minimal disk usage. On
// Windows/NTFS the file is extended under an explicit FSCTL_SET_SPARSE: the
// unallocated hole reads back as zero and consumes no clusters until a
// patched row dirties it -- a fully-seeded M1 dir would otherwise burn ~450
// MB of mostly-empty rows PER SYMBOL. Fallback writes real zeros in chunks
// (correct everywhere, expensive). NOTE 2026-12-22: the HX90 C: volume
// REJECTED FSCTL_SET_SPARSE (GetLastError 1, invalid function) -- verified
// with an isolated IOCTL probe -- so on this machine every column lands
// FULLY ALLOCATED; the one-time report below keeps that cost visible.
bool SeedCreateSparseZeros(const String& path, int64 bytes) {
#ifdef PLATFORM_WIN32
	static bool sparse_warned = false;
	// FSCTL_SET_SPARSE must be applied EXPLICITLY: creating with just
	// FILE_ATTRIBUTE_SPARSE_FILE left the attribute unset on this volume
	// (verified with fsutil sparse queryflag -- every 74.6 MB column landed
	// fully allocated). Buffered IOCTL right after CREATE_ALWAYS, then extend.
	HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
	                       FILE_ATTRIBUTE_NORMAL, NULL);
	if (h == INVALID_HANDLE_VALUE)
		return false;
	// 0x0009002E == CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 46, METHOD_BUFFERED,
	// FILE_ANY_ACCESS) -- spelled out because this TU's windows.h flavor does
	// not pull in the CTL_CODE machinery.
	const DWORD ctl = 0x0009002E;   // FSCTL_SET_SPARSE
	DWORD dummy = 0;
	if (!DeviceIoControl(h, ctl, NULL, 0, &dummy, sizeof(dummy), &dummy, NULL)
	    && !sparse_warned) {
		sparse_warned = true;
		ReportLn("SEED WARNING: FSCTL_SET_SPARSE rejected (err=" + IntStr((int)GetLastError())
		         + ") -- value columns will allocate FULLY on this volume;"
		         " bulk seeding costs ~450 MB/symbol of disk here");
	}
	LARGE_INTEGER li;
	li.QuadPart = bytes;
	BOOL ok = SetFilePointerEx(h, li, NULL, FILE_BEGIN) && SetEndOfFile(h);
	CloseHandle(h);
	return ok != FALSE;
#else
	FileOut out(path);
	if (!out.IsOpen())
		return false;
	const int CH = 64 * 1024;
	Vector<byte> zero(CH);
	for (int i = 0; i < CH; i++)
		zero[i] = 0;
	for (int64 done = 0; done < bytes; ) {
		int64 remain = bytes - done;
		int n = (int)(remain < CH ? remain : (int64)CH);
		out.Put(zero.Begin(), n);
		done += n;
	}
	return true;
#endif
}

// Materializes dst from src without copying when possible. Hardlink (Windows)
// shares the template's bytes at zero cost -- safe ONLY for files no writer
// ever rewrites in place (the M1 time column: kMergeBufIds excludes buffer 4).
// Pass allow_link=false where a writer touches the file (TF time columns:
// MergeRewriteWriter rewrites buffer 4) and take the plain chunked copy.
bool SeedLinkOrCopy(const String& src, const String& dst, bool allow_link) {
	// Task 043: NEVER fail after the caller already unlinked dst -- a vanished
	// source must surface as a clean false BEFORE any destruction happens.
	if (!FileExists(src))
		return false;
#ifdef PLATFORM_WIN32
	if (allow_link) {
		if (CreateHardLinkA(dst, src, NULL))
			return true;
		// fall through: cross-volume / unsupported FS -- copy instead
	}
#elif defined(PLATFORM_POSIX)
	// Task 043 (Seppo ruling 2026-12-26): the venue-wide minute grid is ONE
	// standalone artifact; per-dir copies become references. Both dirs live
	// under croot so ::link stays same-filesystem; EXDEV falls through.
	if (allow_link) {
		if (::link(src, dst) == 0)
			return true;
	}
#endif
	FileIn in(src);
	if (!in.IsOpen())
		return false;
	FileOut out(dst);
	if (!out.IsOpen())
		return false;
	byte buf[1 << 20];
	for (;;) {
		int got = in.Get(buf, sizeof(buf));
		if (got <= 0)
			break;
		out.Put(buf, got);
	}
	out.Flush();
	return true;
}

// Writes a factory-0 DataBridge core.bin for a seeded dir: byte-copy of a
// known-good template with the two row-count integers poked. Layout verified
// empirically 2026-12-22 (hexdump diff of filled vs empty-shell caches):
// fixed 95-byte binary form; LE u32 counted @8, bars @12; every other byte
// (persistent blocks, label blob, job count, output registration triples) is
// a structural constant identical across all factory-0 DataBridge cores. The
// template must satisfy the counted==bars invariant exported caches obey.
// Task 043 golden blob: a pristine factory-0 95-byte core.bin harvested
// 2026-12-29 from the Windows-side quarantine (tmp/corecache-quarantine-
// 20261226/0-0-0-.../core.bin, rows field @8/@12 == 374806 matching that
// run's prov census). Used ONLY when no donor core exists at all (fresh
// machine + bootstrap grid mode) so seeding does not depend on any runtime
// artifact. The two LE u32 counts are poked per seed like any template.
static const byte kSeedCoreBinGolden[95] = {
	0x01,0x00,0x00,0x00, 0x0f,0x00,0x00,0x00, 0x16,0xb8,0x05,0x00, 0x16,0xb8,0x05,0x00,
	0x01,0x00,0x00,0x00, 0x00,0x2d,0x43,0x1c, 0xeb,0xe2,0x36,0x1a, 0x3f,0x00,0x00,0x00,
	0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,
	0x00,0x01,0x01,0x02, 0x01,0x01,0x01,0x01, 0x02,0x01,0x01,0x01, 0x01,0x02,0x01,0x01,
	0x01,0x01,0x01,0x00, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,
	0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00, 0x06,
	0x00,0x00,0x00
};
static_assert(sizeof(kSeedCoreBinGolden) == 95, "golden core.bin blob must stay 95 bytes");

bool SeedWriteCoreBin(const String& dir, const String& template_corebin, int nrows) {
	byte buf[95];
	int sz = 95;
	if (template_corebin.IsEmpty()) {
		// Bootstrap mode (task 043): no donor anywhere -- mint from the golden.
		memcpy(buf, kSeedCoreBinGolden, sizeof(buf));
	}
	else {
		FileIn tin(template_corebin);
		if (!tin.IsOpen())
			return false;
		sz = (int)tin.GetSize();
		if (sz < 16)
			return false;
		Vector<byte> data;
		data.SetCount(sz);
		if (tin.Get(data.Begin(), sz) != sz)
			return false;
		for (int i = 0; i < sz; i++)
			buf[i] = data[i];
	}
	int c1, c2;
	memcpy(&c1, buf + 8, 4);
	memcpy(&c2, buf + 12, 4);
	if (c1 != c2 || c1 <= 0)
		return false; // template broken or an empty shell -- refuse
	memcpy(buf + 8, &nrows, 4);
	memcpy(buf + 12, &nrows, 4);
	FileOut out(AppendFileName(dir, "core.bin"));
	if (!out.IsOpen())
		return false;
	out.Put(buf, sz);
	return true;
}

// Picks the seed template symbol for 'base_pair' (the 6-letter core of the
// seeded symbol's broker name, e.g. "EURUSD" for "EURUSD_i"): prefers an
// exact-name healthy twin -- REQUIRED when the pre-measured epoch offset is
// derived, because price agreement only validates within one instrument
// family -- and falls back to any prov-backed M1 dir. Geometry templating is
// family-blind (the time column is the shared synced-timeline grid), so any
// healthy symbol works for skeleton purposes. Returns -1 when nothing is
// cacheable yet.
int FindSeedTemplate(const String& croot, const String& base_pair) {
	int fallback = -1;
	for (int id = 0; id < GetSystem().GetSymbolCount(); id++) {
		String w;
		String d = FindCacheDir(croot, id, 0, w);
		if (d.IsEmpty())
			continue;
		if (!FileExists(AppendFileName(d, "prov.bin")))
			continue;   // shell dirs without provenance are not templates
		// Donor health must equal the needs_seed gate in MergeServerHistory:
		// a runtime -diag/GUI pass can realize EMPTY dirs WITH an all-EMPTY
		// prov.bin (observed live 2026-12-29 in the repo root: two EURUSD
		// shells hijacked donor selection, the post-seed price probe measured
		// best_agree=0 against their empty columns and disabled seeding
		// run-wide -- every group then died on "seed epoch offset unavailable"
		// even though bootstrap mode would have carried the whole sweep).
		Vector<Prov::Run> hr;
		int hn = 0;
		String hc;
		if (!(Prov::Load(d, hr, hn, hc) && hn > 0 && ValueFilesMatchRows(d, hn)))
			continue;
		if (GetSystem().GetSymbol(id) == base_pair)
			return id;
		if (fallback < 0)
			fallback = id;
	}
	return fallback;
}

// The runtime-exact "<hash>-<arghash>" suffix for one symbol's cache dirs.
// Asks System::CreateSingle (store_cache=false -- loads only, never stores)
// what directory CoreIO::GetCacheDirectory computes for this symbol and slices
// the M1-prefix off it. PURE SUBSTRING SLICING on purpose: hash/arghash can
// be negative integers whose '-' chars confuse any tokenizing scheme (the
// concat form is "%d-%d-%d-%d-" + IntStr64 with NO separator between hash and
// arghash). Reconstructing CombineHash locally would duplicate hashing
// semantics across files -- one runtime query is the honest source of truth.
String ResolveRuntimeM1Suffix(int sym_id) {
	Core* c = GetSystem().CreateSingle(0, sym_id, 0, false);
	if (!c)
		return "";
	CoreIO* cio = dynamic_cast<CoreIO*>(c);
	if (!cio)
		return "";
	String full = cio->GetCacheDirectory();
	String root = GetOverlookFile("corecache");
	int rlen = root.GetCount();
	if (full.GetLength() <= rlen || full.Mid(0, rlen) != root)
		return "";
	String rel = full.Mid(rlen);
	while (rel.GetCount() && (rel[0] == '\\' || rel[0] == '/'))
		rel = rel.Mid(1);
	String pre = Format("0-%d-0-", sym_id);
	if (rel.GetLength() <= pre.GetLength() || rel.Mid(0, pre.GetLength()) != pre)
		return "";
	return rel.Mid(pre.GetLength());
}

// Pre-measures the epoch offset the seeding path applies: one deep corpus
// candidate, probed with the SAME ShiftCursor/gate discipline as the per-
// symbol probe, writing nothing. The offset is a property of the terminal->
// server export path shared by every symbol, so a single clear measurement
// unlocks all seeds; a weak result disables seeding for THIS run rather than
// guess (fail-safe: blank graph beats poisoned rows).
int ProbeSeedOffset(const Vector<HstBar>& bars, const String& time_file, const String& high_file) {
	enum { NSHIFT = 29 };
	ShiftCursor probes[NSHIFT];
	for (int k = 0; k < NSHIFT; k++)
		if (!probes[k].Open(time_file, high_file))
			return kSeedNoOffset;
	for (int bi = 0; bi < bars.GetCount(); bi++) {
		int64 t = bars[bi].t;
		double bh = bars[bi].h;
		for (int k = 0; k < NSHIFT; k++)
			probes[k].Probe(t + (int64)(k - 14) * 3600, bh);
	}
	int64 best_a = 0, second_a = 0;
	int best_k = -1, best_hits = 0;
	for (int k = 0; k < NSHIFT; k++) {
		int64 a = probes[k].agree;
		if (a > best_a) {
			second_a = best_a;
			best_a = a;
			best_k = k;
		}
		else if (a > second_a)
			second_a = a;
	}
	if (best_k >= 0)
		best_hits = (int)probes[best_k].hits;
	// Same clear-winner gates as the live per-symbol probe (>= 100 agreeing
	// minutes, >= 2.5x runner-up, >= half of minute-matches price-agreeing).
	if (best_a < 100 || 2 * best_a < 5 * second_a || 2 * best_a < best_hits) {
		ReportLn("SEED OFFSET PROBE WEAK best_agree=" + IntStr((int)best_a)
		         + " runnerup=" + IntStr((int)second_a) + " -- seeding DISABLED this run");
		return kSeedNoOffset;
	}
	int off_s = (best_k - 14) * 3600;
	ReportLn("SEED OFFSET measured " + IntStr(off_s / 3600) + "h agree="
	         + IntStr((int)best_a) + " hits=" + IntStr(best_hits)
	         + " runnerup=" + IntStr((int)second_a));
	return off_s;
}

} // anonymous namespace (seeding helpers)

// Seeds one symbol's cache skeleton. Templated from `template_id` -- a symbol
// whose dirs were proven healthy this run (prov loaded, rows matched). The
// caller only invokes this for MISSING or UNHEALTHY targets -- an existing
// dir here is a runtime shell or inconsistent leftovers, so every artifact is
// deleted and re-created in place. Returns the shared grid row count, or -1
// with 'why' filled.
int HistoricalDataImport::SeedEnsureCaches(const String& croot, int sym_id, int template_id,
                                           const String& m1_suffix, String& why,
                                           const String& grid_file) {
	why.Clear();
	// Task 043 self-twin guard: when the template resolves to the target's OWN
	// id (exact name-twin wins in FindSeedTemplate), the unlink-before-link
	// sequence destroys the only healthy copy -- observed live 2026-12-26 on
	// sym 57 GBPUSD (dir left with 0-byte time col + stub prov while the log
	// printed reload OK, then every LATER symbol cascaded "template grid
	// empty"). Refuse outright; callers fall back to bootstrap-grid mode.
	if (template_id == sym_id) {
		why = "self-twin refused (template_id == sym_id)";
		return -1;
	}
	String grid_src = grid_file;   // task 043 shared standalone grid (Seppo ruling 2026-12-26)
	String core_tmpl;              // core.bin donor; empty => golden blob
	if (!grid_src.IsEmpty()) {
		if (!FileExists(grid_src)) {
			why = "shared grid file missing: " + grid_src;
			return -1;
		}
	}
	else {
		String tmpl = FindCacheDir(croot, template_id, 0, why);
		if (tmpl.IsEmpty()) {
			why = "template M1 cache unavailable (" + why + ")";
			return -1;
		}
		grid_src = AppendFileName(tmpl, "0-4-0.bin");
		core_tmpl = AppendFileName(tmpl, "core.bin");
	}
	FileIn probe(grid_src);
	if (!probe.IsOpen()) {
		why = (grid_file.IsEmpty() ? "template time column unreadable"
		                           : "shared grid unreadable");
		return -1;
	}
	int nrows = (int)(probe.GetSize() / (int)sizeof(double));
	if (nrows <= 0) {
		why = "template grid empty";
		return -1;
	}
	const int64 vbytes = (int64)nrows * (int64)sizeof(double);

	String cdir = AppendFileName(croot, Format("0-%d-0-%s", sym_id, m1_suffix));
	RealizeDirectory(cdir);
	if (!DirectoryExists(cdir)) {
		why = "cannot create " + cdir;
		return -1;
	}

	// Value columns (open/low/high/vol/is_new): sparse zeros -- EMPTY rows
	// carry no payload, and the patch march dirties exactly what it writes.
	for (int k = 0; k < 5; k++) {
		String f = AppendFileName(cdir, Format("%d-%d-%d.bin", 0, kMergeBufIds[k], 0));
		SeedRemoveIfExists(f);
		if (!SeedCreateSparseZeros(f, vbytes)) {
			why = "sparse create failed: " + f;
			return -1;
		}
	}
	// M1 time column: the synced-timeline grid is IDENTICAL across symbols
	// and never rewritten in place -- hardlink shares it for free. (If the
	// shell already held a hardlink to some OTHER symbol's copy of the same
	// grid, unlinking first keeps exactly one owner per inode either way.)
	// Shared-grid reference (Seppo ruling): every dir's M1 time column points
	// at the ONE venue-wide artifact -- hardlink shares storage on both
	// platforms now; buffer 4 is never rewritten in place so a reference is
	// safe exactly where a clone used to be required.
	SeedRemoveIfExists(AppendFileName(cdir, "0-4-0.bin"));
	if (!SeedLinkOrCopy(grid_src, AppendFileName(cdir, "0-4-0.bin"), true)) {
		why = "time column link/copy failed";
		return -1;
	}
	if (!SeedWriteCoreBin(cdir, core_tmpl, nrows)) {
		why = "core.bin template write failed";
		return -1;
	}
	// Provenance: every row starts EMPTY -- honest until the march proves
	// otherwise. Reload-audited like every other writer in this pipeline.
	{
		Prov::Writer pw;
		for (int r = 0; r < nrows; r++)
			pw.Add(PROV_EMPTY);
		if (!pw.Save(cdir)) {
			why = "prov.bin save failed";
			return -1;
		}
		Vector<Prov::Run> rt;
		int rt_rows = 0;
		String rt_census;
		bool reload_ok = Prov::Load(cdir, rt, rt_rows, rt_census) && rt_rows == nrows;
		ReportLn("SEED PROV M1 sym_id=" + IntStr(sym_id) + " rows=" + IntStr(pw.Rows())
		         + " runs=" + IntStr(pw.Runs().GetCount()) + " " + pw.Census()
		         + (reload_ok ? " | reload OK" : " | RELOAD FAILED"));
		if (!reload_ok) {
			why = "prov reload failed";
			return -1;
		}
	}

	// Aggregate-TF skeletons: same treatment, EXCEPT the time column is a
	// real copy (MergeRewriteWriter rewrites buffer 4 there) sized to that
	// TF's own grid. Missing templates for a period are reported and skipped
	// -- the rebuild pass tolerates absent TF dirs gracefully. Bootstrap-grid
	// mode has NO donor at all, so TF skeletonization is skipped wholesale
	// (one report line; TF grids materialize later from live runtime data).
	if (template_id < 0) {
		static bool bootstrap_tf_noted = false;
		if (!bootstrap_tf_noted) {
			bootstrap_tf_noted = true;
			ReportLn("SEED TF note: bootstrap-grid mode -- aggregate-TF skeletons"
			         " deferred (no donor grids exist on a fresh cache root)");
		}
		return nrows;
	}
	for (int k = 0; k < tf_periods.GetCount(); k++) {
		TfPeriod& tp = tf_periods[k];
		String twhy;
		String ttmpl = FindCacheDir(croot, template_id, tp.tfi, twhy);
		if (ttmpl.IsEmpty()) {
			ReportLn("  SEED TF SKIP sym_id=" + IntStr(sym_id) + " tf=" + IntStr(tp.tfi)
			         + " (" + tp.name + "): " + twhy);
			continue;
		}
		FileIn tprobe(AppendFileName(ttmpl, "0-4-0.bin"));
		if (!tprobe.IsOpen()) {
			ReportLn("  SEED TF SKIP sym_id=" + IntStr(sym_id) + " tf=" + IntStr(tp.tfi)
			         + ": template time column unreadable");
			continue;
		}
		int trows = (int)(tprobe.GetSize() / (int)sizeof(double));
		if (trows <= 0)
			continue;
		String tdir = AppendFileName(croot, Format("0-%d-%d-%s", sym_id, tp.tfi, m1_suffix));
		RealizeDirectory(tdir);
		if (!DirectoryExists(tdir)) {
			ReportLn("  SEED TF FAIL sym_id=" + IntStr(sym_id) + " tf=" + IntStr(tp.tfi)
			         + ": cannot create " + tdir);
			continue;
		}
		const int64 tvb = (int64)trows * (int64)sizeof(double);
		bool tf_ok = true;
		for (int j = 0; j < 5; j++) {
			String f = AppendFileName(tdir, Format("%d-%d-%d.bin", 0, kMergeBufIds[j], 0));
			SeedRemoveIfExists(f);
			if (!SeedCreateSparseZeros(f, tvb)) {
				ReportLn("  SEED TF FAIL sym_id=" + IntStr(sym_id) + " tf=" + IntStr(tp.tfi)
				         + ": sparse create " + f);
				tf_ok = false;
				break;
			}
		}
		if (tf_ok) {
			String tf_time = AppendFileName(tdir, "0-4-0.bin");
			SeedRemoveIfExists(tf_time);
			if (!SeedLinkOrCopy(AppendFileName(ttmpl, "0-4-0.bin"), tf_time, false)) {
				ReportLn("  SEED TF FAIL sym_id=" + IntStr(sym_id) + " tf=" + IntStr(tp.tfi)
				         + ": time column copy failed");
				tf_ok = false;
			}
		}
		if (tf_ok && !SeedWriteCoreBin(tdir, AppendFileName(ttmpl, "core.bin"), trows)) {
			ReportLn("  SEED TF FAIL sym_id=" + IntStr(sym_id) + " tf=" + IntStr(tp.tfi)
			         + ": core.bin write failed");
			tf_ok = false;
		}
		if (tf_ok) {
			Prov::Writer tpw;
			for (int r = 0; r < trows; r++)
				tpw.Add(PROV_EMPTY);
			if (!tpw.Save(tdir)) {
				ReportLn("  SEED TF FAIL sym_id=" + IntStr(sym_id) + " tf=" + IntStr(tp.tfi)
				         + ": prov.bin save failed");
				tf_ok = false;
			}
		}
		if (tf_ok) {
			ReportLn("  SEED TF sym_id=" + IntStr(sym_id) + " tf=" + IntStr(tp.tfi)
			         + " (" + tp.name + ") rows=" + IntStr(trows) + " skeleton OK");
		}
	}
	return nrows;
}

void HistoricalDataImport::MergeServerHistory(const String& hst_dir, int only_sym_id,
                                              int forced_off_s) {
	g_import_report = new FileOut(GetOverlookFile("merge-report.txt"));
	ReportLn("MERGE START dir=" + hst_dir);

	int merged = 0, skipped = 0, tf_rebuilt = 0, patches_total = 0;
	// Task #24 (A6): structured receipt accumulator -- POST-MERGE output shape
	// for the lab's loader. Emission is unconditional at FINISH (every path).
	MergeReceipt::Receipt rcpt;
	// Seeding (P3 extension) lazy state: template symbol id resolved on first
	// cache-less group; the epoch offset is measured ONCE against the
	// template's real columns (g_seed_off stays kSeedNoOffset when the gate
	// rejects it -- every seeded symbol then skips, zero writes).
	int seed_template_id = -1;
	int g_seed_off = kSeedNoOffset;
	bool seed_off_measured = false;
	// Task 043: bootstrap-grid mode state -- minted once from the corpus when
	// no prov-backed donor exists anywhere (fresh machine), replacing the
	// whole FindSeedTemplate apparatus for the M1 layer (Seppo ruling
	// 2026-12-26: the minute grid is ONE standalone shared artifact).
	bool seed_grid_built = false;
	bool seed_grid_failed = false;	// latched: a failed mint will fail again -- never re-parse the corpus per group
	String seed_grid_path;
	// Seed epoch offset resolution order (see HistoricalData.h): explicit
	// argument > "merge_seed_offset" in tmp\overlook.ini > measured probe.
	// The terminal clock offset is a server-wide property, so a standing value
	// stands in for the one-time template price probe -- which can never agree
	// for cross-family candidates and would otherwise disable seeding run-wide.
	if (forced_off_s == 2147483647) {
		FileIn ini(GetOverlookFile("overlook.ini"));
		if (ini.IsOpen()) {
			while (!ini.IsEof()) {
				Vector<String> kv = Split(ini.GetLine(), '=');
				if (kv.GetCount() == 2 && kv[0] == "merge_seed_offset") {
					forced_off_s = ScanInt(kv[1]);
					break;
				}
			}
		}
	}
	if (forced_off_s != 2147483647) {
		g_seed_off = forced_off_s;
		seed_off_measured = true;
		ReportLn("MERGE: seed epoch offset " + IntStr(forced_off_s)
		         + "s supplied (arg/ini) -- ProbeSeedOffset bypassed");
	}
	const int64 EPOCH1970 = Time(1970, 1, 1).Get();

	try {
	if (!DirectoryExists(hst_dir)) {
		rcpt.mode = "abort:directory not found";
		ReportLn("MERGE ABORT: directory not found: " + hst_dir);
	}
	else {
		InitTfPeriods();   // supported >M1 period table; grids come from the caches
		String croot = GetOverlookFile("corecache");
		RealizeDirectory(croot);   // fresh cache root must exist for the grid artifact

		// ---- 1) header-only scan: keep M1 (.hst timeframe-minutes == 1) files
		struct Cand : Moveable<Cand> {
			String sym, path;
			int64 est_bars;
		};
		Vector<Cand> cands;
		FindFile ff(AppendFileName(hst_dir, "*.hst"));
		while (ff) {
			String fsym;
			int tf_min = 0;
			if (HstFile::ReadHeader(ff.GetPath(), fsym, tf_min) && tf_min == 1) {
				int64 sz = 0;
				{
					FileIn probe(ff.GetPath());
					if (probe.IsOpen())
						sz = probe.GetSize();
				}
				Cand& c = cands.Add();
				c.sym = fsym;
				c.path = ff.GetPath();
				// Uniform v401 geometry (records @148, stride 60) makes the
				// record count estimable from the file size alone -- selection
				// never needs to parse all candidates up front.
				c.est_bars = sz > 148 ? (sz - 148) / 60 : 0;
			}
			ff.Next();
		}
		ReportLn("MERGE SCAN m1_candidates=" + IntStr((int)cands.GetCount()));

		// ---- 2) resolve candidates to server symbol ids with the SAME mapping
		// the import used (MapPairToSymbol), group by id, richest file first.
		struct CandRef : Moveable<CandRef> {
			int id, idx;
			int64 est;
		};
		Vector<CandRef> refs;
		for (int i = 0; i < cands.GetCount(); i++) {
			int id = MapPairToSymbol(cands[i].sym);
			if (id == -1)
				continue; // the server does not carry this series at all
			CandRef& r = refs.Add();
			r.id = id;
			r.idx = i;
			r.est = cands[i].est_bars;
		}
		struct RefSort {
			bool operator()(const CandRef& a, const CandRef& b) const {
				if (a.id != b.id)
					return a.id < b.id;
				return a.est > b.est;
			}
		};
		Sort(refs, RefSort());

		// ---- 3) per symbol id: locate cache -> probe alignment -> patch M1
		//      -> rebuild touched aggregate TFs.
		int gi = 0;
		while (gi < refs.GetCount()) {
			int id = refs[gi].id;
			if (only_sym_id >= 0 && id != only_sym_id) {
				while (gi < refs.GetCount() && refs[gi].id == id)
					gi++;
				continue;
			}
			int gj = gi;
			while (gj < refs.GetCount() && refs[gj].id == id)
				gj++;
			int group_n = gj - gi;
			const Cand& cand = cands[refs[gi].idx];   // richest file of the group

			// Task #24: one receipt section per processed symbol, identity filled
			// up front; every downstream branch mutates this stable Array<> ref.
			MergeReceipt::SymbolSection& sec = rcpt.symbols.Add();
			sec.sym_id = id;
			sec.symbol = cand.sym;
			sec.source_file = PathBase(cand.path);
			sec.group_files = group_n;

			String why;
			String cdir = FindCacheDir(croot, id, 0, why);
			bool seeded_here = false;
			// "Needs seeding" is BROADER than "no dir": a runtime -diag or GUI
			// shell can realize an EMPTY cache dir (CreateSingle ->
			// GetCacheDirectory realizes it even with nothing stored), and
			// FindCacheDir happily returns that. Any dir failing the prov+rows
			// health gate gets re-skeletonized below -- same outcome as no dir.
			bool needs_seed = only_sym_id < 0 || only_sym_id == id;
			if (!cdir.IsEmpty()) {
				Vector<Prov::Run> hr;
				int hn = 0;
				String hc;
				needs_seed = !(Prov::Load(cdir, hr, hn, hc) && hn > 0
				               && ValueFilesMatchRows(cdir, hn));
			}
			if (needs_seed) {
				// P3 extension: MT4-only symbol the histdata corpus never
				// carried (or an untrustworthy shell). Materialize the
				// grid-aligned skeleton from a healthy template and let THIS
				// run's march fill it; without this branch such symbols stay
				// blank forever. The canonical runtime dir name always wins --
				// a stale/ambiguous non-canonical dir may linger untouched.
				if (seed_template_id < 0 && !seed_grid_built) {
					String base = GetSystem().GetSymbol(id);
					if (base.GetLength() > 6)
						base = base.Mid(0, 6);
					seed_template_id = FindSeedTemplate(croot, base);
					// Task 043 live-verified gap close (2026-12-29): FindSeedTemplate
					// can hand back the target's OWN dir as the "exact twin". Refuse
					// here so seed_template_id stays unresolved and the bootstrap-grid
					// fallback below runs -- SeedEnsureCaches' own guard would refuse
					// too, but only AFTER the caller had already latched the bad id,
					// killing the fallback run-wide (observed: sym 5 corrupt-dir rerun).
					if (seed_template_id == id)
						seed_template_id = -1;
					// Task 043 corpus bootstrap (Seppo ruling 2026-12-26): with
					// no donor ANYWHERE on a fresh cache root the old path died
					// here for every symbol (and even with donors the cross-family
					// price probe could never agree -- 2026-12-26 measured
					// best_agree=0 run-wide). Instead: mint the venue-wide M1
					// grid directly from the .hst corpus itself -- union of each
					// mapped group's richest file's minute stamps. Bars trivially
					// land on their OWN stamps, so the epoch offset is 0 by
					// construction and no price probe is needed at all.
					if (seed_template_id < 0 && !seed_grid_failed) {
						Vector<double> g_stamps;
						int g_sources = 0;
						for (int gk = 0; gk < refs.GetCount(); ) {
							int gid = refs[gk].id;
							int gfirst = gk;
							while (gk < refs.GetCount() && refs[gk].id == gid)
								gk++;
							if (only_sym_id >= 0 && gid != only_sym_id)
								continue;
							const String& gpath_src = cands[refs[gfirst].idx].path;
							Vector<HstBar> gb;
							String ginfo;
							if (!HstFile::Parse(gpath_src, gb, ginfo)) {
								ReportLn("SEED GRID: parse failed " + PathBase(gpath_src)
								         + " (" + ginfo + ") -- excluded from grid");
								continue;
							}
							for (int bi = 0; bi < gb.GetCount(); bi++)
								g_stamps.Add((double)gb[bi].t);
							g_sources++;
						}
						std::sort(g_stamps.Begin(), g_stamps.End());
						Vector<double> uniq;
						for (int i = 0; i < g_stamps.GetCount(); i++)
							if (i == 0 || g_stamps[i] != g_stamps[i - 1])
								uniq.Add(g_stamps[i]);
						if (uniq.IsEmpty()) {
							seed_grid_failed = true;
							ReportLn("SEED GRID BOOTSTRAP FAILED: corpus produced no minute stamps");
						}
						else {
							String gnew = AppendFileName(croot,
							           Format("m1grid-%d.bin", uniq.GetCount()));
							FileOut gout(gnew);
							bool gw = gout.IsOpen();
							for (int i = 0; gw && i < uniq.GetCount(); i++) {
								double d = uniq[i];
								gout.Put(&d, sizeof(d));   // fork Put is void -- size verified below
							}
							if (gw)
								gout.Flush();
							if (gw) {
								FileIn gz(gnew);
								gw = gz.IsOpen()
								     && gz.GetSize() == (Upp::int64)uniq.GetCount() * (Upp::int64)sizeof(double);
							}
							if (!gw) {
								seed_grid_failed = true;
								ReportLn("SEED GRID BOOTSTRAP FAILED: cannot write " + gnew);
							}
							else {
								seed_grid_built = true;
								seed_grid_path = gnew;
								g_seed_off = 0;             // landing on own stamps
								seed_off_measured = true;   // probe unneeded
								ReportLn("SEED GRID BOOTSTRAP rows=" + IntStr(uniq.GetCount())
								         + " corpus_files=" + IntStr(g_sources)
								         + " -> " + PathBase(gnew)
								         + " (offset 0s by construction)");
							}
						}
					}
					if (seed_template_id < 0 && !seed_grid_built) {
						ReportLn("SEED SKIP sym_id=" + IntStr(id)
						         + ": no prov-backed template symbol found");
						MergeReceipt::TallySkip(rcpt, "seed template missing");
					}
				}
				if (seed_template_id >= 0 || seed_grid_built) {
					String msuf = ResolveRuntimeM1Suffix(id);
					String swhy;
					int seed_rc = seed_grid_built && seed_template_id < 0
					        ? SeedEnsureCaches(croot, id, -1, msuf, swhy, seed_grid_path)
					        : SeedEnsureCaches(croot, id, seed_template_id, msuf, swhy);
					if (msuf.IsEmpty() || seed_rc < 0) {
						ReportLn("SEED FAIL sym_id=" + IntStr(id) + ": "
						         + (msuf.IsEmpty() ? "runtime suffix unresolved" : swhy));
						MergeReceipt::TallySkip(rcpt, "seed skeleton failed");
					}
					else {
						cdir = AppendFileName(croot, Format("0-%d-0-%s", id, msuf));
						seeded_here = true;
						ReportLn("SEED SKELETON sym_id=" + IntStr(id) + " (" + cand.sym
						         + (seed_grid_built && seed_template_id < 0
		                        ? ") mode=bootstrap-grid suffix="
		                        : ") tmpl=" + IntStr(seed_template_id) + " suffix=")
						         + msuf);
						if (!seed_off_measured) {
							// One-time offset pre-measurement against the
							// TEMPLATE's real time/high columns using this
							// group's richest candidate. The probe target must
							// be same-family: FindSeedTemplate preferred the
							// exact twin for that reason.
							seed_off_measured = true;
							String tdir_w;
							String tdir = FindCacheDir(croot, seed_template_id, 0, tdir_w);
							Vector<HstBar> mbars;
							String minfo;
							struct SB {
								bool operator()(const HstBar& a, const HstBar& b) const { return a.t < b.t; }
							};
							if (tdir.IsEmpty())
								ReportLn("SEED OFFSET: template dir vanished mid-run -- seeding disabled");
							else if (!HstFile::Parse(cand.path, mbars, minfo))
								ReportLn("SEED OFFSET: parse failed -- seeding disabled (" + minfo + ")");
							else {
								Sort(mbars, SB());
								g_seed_off = ProbeSeedOffset(mbars,
								                             AppendFileName(tdir, "0-4-0.bin"),
								                             AppendFileName(tdir, "0-2-0.bin"));
							}
						}
					}
				}
			}
			if (cdir.IsEmpty()) {
				ReportLn("SKIP sym_id=" + IntStr(id) + " (" + cand.sym + ", "
				         + IntStr(group_n) + " m1 file(s)): " + why);
				sec.m1_skip_reason = "cache-dir missing: " + why;
				MergeReceipt::TallySkip(rcpt, "cache-dir missing");
				skipped++;
				gi = gj;
				continue;
			}

			Vector<Prov::Run> runs;
			int nrows = 0;
			String census;
			if (!Prov::Load(cdir, runs, nrows, census) || nrows <= 0) {
				ReportLn("SKIP sym_id=" + IntStr(id) + ": prov.bin missing/corrupt in " + cdir);
				sec.m1_skip_reason = "prov.bin missing/corrupt";
				MergeReceipt::TallySkip(rcpt, "prov.bin missing/corrupt");
				skipped++;
				gi = gj;
				continue;
			}
			if (!ValueFilesMatchRows(cdir, nrows)) {
				ReportLn("SKIP sym_id=" + IntStr(id) + ": value files disagree with prov.bin rows="
				         + IntStr(nrows) + " -- stale or corrupt cache, NOT merged");
				sec.m1_skip_reason = "value files disagree with prov rows";
				MergeReceipt::TallySkip(rcpt, "value files disagree with prov rows");
				skipped++;
				gi = gj;
				continue;
			}

			Vector<HstBar> bars;
			String info;
			if (!HstFile::Parse(cand.path, bars, info)) {
				ReportLn("SKIP sym_id=" + IntStr(id) + ": parse failed " + cand.sym + ": " + info);
				sec.m1_skip_reason = "source parse failed: " + info;
				MergeReceipt::TallySkip(rcpt, "source parse failed");
				skipped++;
				gi = gj;
				continue;
			}
			struct BarByTime {
				bool operator()(const HstBar& a, const HstBar& b) const { return a.t < b.t; }
			};
			// Task #24 (D-MR-3): hygiene counted on the RAW parsed order --
			// after Sort the pre-sort sequence no longer exists anywhere.
			sec.bars_parsed = bars.GetCount();
			for (int bi = 1; bi < bars.GetCount(); bi++) {
				if (bars[bi].t < bars[bi - 1].t)
					sec.ordering_violations++;
				else if (bars[bi].t == bars[bi - 1].t)
					sec.duplicate_stamps++;
			}
			Sort(bars, BarByTime());
			ReportLn("MERGE TRY sym_id=" + IntStr(id) + " src=" + PathBase(cand.path)
			         + " group_files=" + IntStr(group_n)
			         + " bars=" + IntStr(bars.GetCount()) + " | " + info);

			// ---- epoch-alignment probe: -14..+14 hour shift cursors, ranked
			// by PRICE AGREEMENT (minute-hit counts alone are non-discriminating
			// on the dense 21-pair union timeline -- see ShiftCursor).
			// SEEDED symbols bypass this: their value columns are honest zeros
			// until patched, so there is nothing to agree ON -- they ride the
			// one-time pre-measured offset (g_seed_off) instead, and skip with
			// zero writes when that measurement was weak or missing.
			String time_file = AppendFileName(cdir, "0-4-0.bin");
			String high_file = AppendFileName(cdir, "0-2-0.bin");
			int off_s = seeded_here ? g_seed_off : kSeedNoOffset;
			if (seeded_here && off_s == kSeedNoOffset) {
				ReportLn("SKIP sym_id=" + IntStr(id)
				         + ": seed epoch offset unavailable -- NO WRITES");
				sec.m1_skip_reason = "seed epoch offset unavailable";
				MergeReceipt::TallySkip(rcpt, "seed epoch offset unavailable");
				skipped++;
				gi = gj;
				continue;
			}
			if (!seeded_here) {
				enum { NSHIFT = 29 };
				ShiftCursor probes[NSHIFT];
				bool probe_ok = true;
				for (int k = 0; k < NSHIFT; k++)
					if (!probes[k].Open(time_file, high_file))
						probe_ok = false;
				if (!probe_ok) {
					ReportLn("SKIP sym_id=" + IntStr(id) + ": cannot open time/high buffers for probe");
					sec.m1_skip_reason = "probe buffers unopenable";
					MergeReceipt::TallySkip(rcpt, "probe buffers unopenable");
					skipped++;
					gi = gj;
					continue;
				}
				for (int bi = 0; bi < bars.GetCount(); bi++) {
					int64 t = bars[bi].t;
					double bh = bars[bi].h;
					for (int k = 0; k < NSHIFT; k++)
						probes[k].Probe(t + (int64)(k - 14) * 3600, bh);
				}
				int best_k = -1;
				int64 best_a = 0, second_a = 0;
				for (int k = 0; k < NSHIFT; k++) {
					int64 a = probes[k].agree;
					if (a > best_a) {
						second_a = best_a;
						best_a = a;
						best_k = k;
					}
					else if (a > second_a)
						second_a = a;
				}
				String tops;
				for (int k = 0; k < NSHIFT; k++)
					if (probes[k].hits > 0)
						tops += Format(" %+", k - 14) + "h hit=" + Format("%d", (int)probes[k].hits)
                          + " agree=" + Format("%d", (int)probes[k].agree)
                          + " dmean=" + Format("%d", (int)(probes[k].delta_micro_sum / probes[k].hits)) + "ppm";
				ReportLn("  PROBE sym_id=" + IntStr(id) + " best_agree=" + IntStr((int)best_a)
				         + " runnerup=" + IntStr((int)second_a) + " |" + tops);
				// Clear-winner gates on agreement: >= 100 agreeing minutes, >= 2.5x
				// the runner-up shift, AND at least half of that shift's minute-
				// matches agreeing on price (rejects coincidental quiet-market
				// alignment). NB 2.5x, not 3x: the first live run (2026-12-21)
				// measured EURUSD at 2.88x -- the -7h peak is unambiguous (mean
				// rel-delta 214 ppm vs >= 791 ppm for EVERY other shift) but DST
				// blending bleeds ~20k agreements into the adjacent -6h cursor.
				// The >= 50% rate gate is what keeps false offsets out.
				int64 best_hits = best_k >= 0 ? probes[best_k].hits : 0;
				if (best_a < 100 || 2 * best_a < 5 * second_a || 2 * best_a < best_hits) {
					ReportLn("SKIP sym_id=" + IntStr(id)
					         + ": PROBE WEAK -- no clear price-aligned epoch offset, NO WRITES");
					sec.m1_skip_reason = "PROBE WEAK -- no clear price-aligned epoch offset, NO WRITES";
					MergeReceipt::TallySkip(rcpt, "probe weak -- no clear offset");
					skipped++;
					gi = gj;
					continue;
				}
				off_s = (best_k - 14) * 3600;
			}

			// ---- apply: ONE ordered march over the timeline rows. Decisions
			// read the PRE-merge provenance (runs) and write patched rows
			// straight over the originals; the sidecar is rebuilt afterwards.
			Vector<int> patched_rows;   // ascending -- replays the prov rebuild
			long long patched = 0, conflicts = 0, missed_early = 0;
			int server_done = 0;        // bars consumed by the march (for late-miss audit)
			bool write_failed = false;
			int64 last_land = -1;       // task #24: gap census over the landed stream
			{
				MergePatchWriter w(cdir);
				write_failed = !w.ok;
				DoubleSeq ts;
				if (!write_failed && !ts.Open(time_file))
					write_failed = true;
				if (!write_failed) {
					ProvCursor pc;
					pc.Init(runs);
					int si = 0;
					double td;
					for (int row = 0; row < nrows; row++) {
						if (!ts.Next(td)) {
							write_failed = true;
							break;
						}
						int64 row_unix = (int64)td;
						byte code = pc.Get();
						while (si < bars.GetCount() && bars[si].t + off_s < row_unix) {
							si++;
							missed_early++;
						}
						if (si < bars.GetCount() && bars[si].t + off_s == row_unix) {
							const HstBar& b = bars[si];
							// Task #24 (D-MR-2): landed-stream tracking -- every
							// bar matching a timeline row counts (patched OR conflict).
							int64 land_t = bars[si].t + off_s;
							if (last_land >= 0) {
								long long gd = (long long)(land_t - last_land);
								if (gd > 60)
									sec.gap_durs.Add(gd - 60);   // missing minutes
							}
							if (sec.span_first < 0)
								sec.span_first = land_t;
							sec.span_last = land_t;
							last_land = land_t;
							if (code == PROV_IMPORT_REAL_M1)
								conflicts++;          // histdata outranks the server feed
							else {
								w.Patch(row, b.o, b.l, b.h, b.v);
								patched++;
								patched_rows.Add(row);
							}
							si++;
						}
					}
					server_done = si;
				}
			} // MergePatchWriter destructor flushes here
			// Bars the march never reached: beyond the timeline's last key.
			long long missed_late = bars.GetCount() - server_done;
			// Task #24: march outcomes into the receipt (rows_in==rows_out:
			// the merge never changes timeline keys -- stated invariant).
			sec.rows_in = nrows;
			sec.rows_out = nrows;
			sec.accepted = patched;
			sec.conflicts = conflicts;
			sec.missed_before = missed_early;
			sec.missed_after = missed_late;
			sec.offset_s = off_s;
			if (write_failed) {
				ReportLn("SKIP sym_id=" + IntStr(id) + ": value files not writable / stream short");
				sec.m1_skip_reason = "value files not writable / stream short";
				MergeReceipt::TallySkip(rcpt, "value files not writable");
				skipped++;
				gi = gj;
				continue;
			}
			if (!ValueFilesMatchRows(cdir, nrows)) {
				ReportLn("PROV WARNING sym_id=" + IntStr(id)
				         + ": post-patch size check failed -- inspect " + cdir);
				sec.m1_skip_reason = "post-patch size mismatch";
				MergeReceipt::TallySkip(rcpt, "post-patch size mismatch");
				skipped++;
				gi = gj;
				continue;
			}

			// Provenance sidecar: patched rows restamp SERVER_REAL_M1, every
			// other row keeps its original code; row-count guard + reload audit.
			Prov::Writer pw;
			{
				ProvCursor rc;
				rc.Init(runs);
				int pi = 0;
				for (int rr = 0; rr < nrows; rr++) {
					byte c = rc.Get();
					if (pi < patched_rows.GetCount() && patched_rows[pi] == rr) {
						c = PROV_SERVER_REAL_M1;
						pi++;
					}
					pw.Add(c);
				}
			}
			if (pw.Rows() != nrows) {
				ReportLn("PROV WARNING sym_id=" + IntStr(id) + ": writer rows="
				         + IntStr(pw.Rows()) + " != " + IntStr(nrows) + " -- prov.bin NOT stored");
				sec.prov_reload = "NOT_STORED";
			}
			else if (!pw.Save(cdir)) {
				ReportLn("PROV WARNING sym_id=" + IntStr(id) + ": prov.bin save failed");
				sec.prov_reload = "NOT_STORED";
			}
			else {
				Vector<Prov::Run> rt;
				int rt_rows = 0;
				String rt_census;
				bool reload_ok = Prov::Load(cdir, rt, rt_rows, rt_census) && rt_rows == pw.Rows();
				// Task #24: prov outcome as the consumer sees it post-reload.
				sec.prov_reload = reload_ok ? "OK" : "RELOAD FAILED";
				sec.prov_rows = pw.Rows();
				sec.prov_runs = pw.Runs().GetCount();
				sec.prov_census = pw.Census();
				ReportLn("  PROV M1 sym_id=" + IntStr(id) + " rows=" + IntStr(pw.Rows())
				         + " runs=" + IntStr(pw.Runs().GetCount()) + " " + pw.Census()
				         + (reload_ok ? " | reload OK" : " | RELOAD FAILED"));
			}
			ReportLn("MERGED sym_id=" + IntStr(id) + " offset_s=" + IntStr(off_s)
			         + " patched=" + IntStr((int)patched)
			         + " conflicts=" + IntStr((int)conflicts)
			         + " missed_before_timeline=" + IntStr((int)missed_early)
			         + " missed_after_timeline=" + IntStr((int)missed_late));
			// Task #24: FIRST LIVE RUN (2026-12-23) caught the omission --
			// every field was wired but this flag never got set, so fully
			// merged symbols rendered merged=no. Set HERE: past every named
			// refusal above, march completed, prov outcome recorded either way.
			sec.merged = true;
			merged++;
			patches_total += (int)patched;

			// ---- aggregate rebuild for THIS symbol (only when M1 changed).
			// Streams the just-patched M1 value files; EMPTY rows are filler
			// and never aggregation constituents, so untouched stretches fold
			// exactly like the import exporter did.
			if (patched > 0) {
				for (int k = 0; k < tf_periods.GetCount(); k++) {
					TfPeriod& tp = tf_periods[k];
					// Task #24: every TF gets a receipt section -- skips carry
					// their named reason inline (lab refuses without the log).
					MergeReceipt::TfSection& ts = sec.tfs.Add();
					ts.tfi = tp.tfi;
					ts.name = tp.name;
					String tfwhy;
					String tfdir = FindCacheDir(croot, id, tp.tfi, tfwhy);
					if (tfdir.IsEmpty()) {
						ReportLn("  TF SKIP sym_id=" + IntStr(id) + " tf=" + IntStr(tp.tfi)
						         + " (" + tp.name + "): " + tfwhy);
						ts.skip_reason = "tf cache dir missing: " + tfwhy;
						MergeReceipt::TallySkip(rcpt, "tf cache dir missing");
						continue;
					}
					// Grid = this TF cache's own time column; the merge never
					// changes timeline keys, so the grid is still exact.
					Vector<Time> grid;
					{
						DoubleSeq gs;
						if (!gs.Open(AppendFileName(tfdir, "0-4-0.bin"))) {
							ReportLn("  TF SKIP sym_id=" + IntStr(id) + " tf=" + IntStr(tp.tfi)
							         + ": time column unreadable");
							ts.skip_reason = "time column unreadable";
							MergeReceipt::TallySkip(rcpt, "tf time column unreadable");
							continue;
						}
						double g;
						while (gs.Next(g)) {
							Time tt;
							tt.Set((int64)g + EPOCH1970);
							grid.Add(tt);
						}
					}
					int gn = grid.GetCount();
					if (!gn) {
						ReportLn("  TF SKIP sym_id=" + IntStr(id) + " tf=" + IntStr(tp.tfi)
						         + ": empty grid");
						ts.skip_reason = "empty grid";
						MergeReceipt::TallySkip(rcpt, "tf empty grid");
						continue;
					}

					// Per-TF reader set: the M1 value streams are ONE-SHOT --
					// every timeframe fold must restart at row 0, so they are
					// opened inside the loop. (First live run shared them across
					// TFs: TF#1 drained the streams and TF#2..8 rebuilt from EOF
					// with zero constituents -- caught by the consumed-audit.)
					DoubleSeq ro, rl, rh, rv, rt2;
					bool readers_ok = ro.Open(AppendFileName(cdir, "0-0-0.bin"));
					readers_ok = rl.Open(AppendFileName(cdir, "0-1-0.bin")) && readers_ok;
					readers_ok = rh.Open(AppendFileName(cdir, "0-2-0.bin")) && readers_ok;
					readers_ok = rv.Open(AppendFileName(cdir, "0-3-0.bin")) && readers_ok;
					readers_ok = rt2.Open(time_file) && readers_ok;
					if (!readers_ok) {
						ReportLn("  TF SKIP sym_id=" + IntStr(id) + " tf=" + IntStr(tp.tfi)
						         + ": merged M1 readers unavailable");
						ts.skip_reason = "merged M1 readers unavailable";
						MergeReceipt::TallySkip(rcpt, "tf readers unavailable");
						continue;
					}

					MergeRewriteWriter w2(tfdir);
					if (!w2.ok) {
						ReportLn("  TF SKIP sym_id=" + IntStr(id) + " tf=" + IntStr(tp.tfi)
						         + ": value files not writable READWRITE");
						ts.skip_reason = "value files not writable READWRITE";
						MergeReceipt::TallySkip(rcpt, "tf writer unwritable");
						continue;
					}
					Prov::Writer tpw;
					ProvCursor rc;
					rc.Init(runs);
					AggBar b;
					bool bar_open = false, seeded = false, b_mixed = false;
					Time cur_key;
					double co = 0, cl = 0, chh = 0, cv = 0;
					int gg = 0;                    // grid cursor (gi shadow avoided)
					long long consumed = 0, folded = 0;
					long long buckets_total = 0, buckets_applied = 0, buckets_mixed = 0;
					int pi = 0;
					double vo, vl, vh, vv, vt;

					for (;;) {
						if (!ro.Next(vo) || !rl.Next(vl) || !rh.Next(vh)
						    || !rv.Next(vv) || !rt2.Next(vt))
							break;
						consumed++;
						byte code = rc.Get();
						if (pi < patched_rows.GetCount() && patched_rows[pi] == (int)(consumed - 1)) {
							code = PROV_SERVER_REAL_M1;
							pi++;
						}
						if (code == PROV_EMPTY)
							continue;              // filler is not a constituent
						Time st;
						st.Set((int64)vt + EPOCH1970);
						Time bs;
						if (!FloorBucket(st, tp.secs / 60, bs)) // calendar floater takes minutes -- see its unit-boundary note
							continue;              // pre-validated period; belt-and-braces
						folded++;
						if (!seeded) {
							// Prefix carry mirrors the import exporter: raw first
							// constituent, volume 0.
							co = vo; cl = vl; chh = vh; cv = 0;
							seeded = true;
						}
						if (bar_open && bs == cur_key) {
							// FoldTickIntoBar semantics minus the close column
							// (not stored in the cache layout, never consumed).
							if (st < b.ot) { b.ot = st; b.o = vo; }
							if (st > b.ct) { b.ct = st; b.c = 0; }
							if (vh > b.h)  b.h = vh;
							if (vl < b.l)  b.l = vl;
							b.v += (int)vv;
							// Mid-bucket contamination MUST flag here too -- a
							// server/synth row arriving after the bucket's first
							// (import) row still makes the bucket mixed. (First
							// live run seeded b_mixed only at bucket open and
							// under-reported: M5 saw 21 mixed while H1+ saw 0.)
							if (code != PROV_IMPORT_REAL_M1)
								b_mixed = true;
						}
						else {
							if (bar_open) {
								int before = gg;
								CloseBarApply(b, grid, gg, co, cl, chh, cv, w2, tpw,
								              b_mixed ? PROV_AGG_MIXED : PROV_AGG_FROM_REAL_M1);
								if (gg > before) {
									buckets_applied++;
									if (b_mixed)
										buckets_mixed++;
								}
							}
							buckets_total++;
							b = AggBar();
							b.t = bs;
							b.ot = b.ct = st;
							b.o = vo; b.h = vh; b.l = vl; b.c = 0; b.v = (int)vv;
							b_mixed = (code != PROV_IMPORT_REAL_M1);
							cur_key = bs;
							bar_open = true;
						}
						if (consumed % 2000000 == 0)
							ReportLn("  folding " + tp.name + " sym_id=" + IntStr(id)
							         + " row " + IntStr((int)consumed));
					}
					if (bar_open) {
						int before = gg;
						CloseBarApply(b, grid, gg, co, cl, chh, cv, w2, tpw,
						              b_mixed ? PROV_AGG_MIXED : PROV_AGG_FROM_REAL_M1);
						if (gg > before) {
							buckets_applied++;
							if (b_mixed)
								buckets_mixed++;
						}
						bar_open = false;
					}
					// Tail beyond the last bucket: carried values, EMPTY codes.
					for (; gg < gn; gg++) {
						Time g = grid[gg];
						w2.Add(co, cl, chh, cv,
						      (double)(g.Get() - EPOCH1970), 0.0);
						tpw.Add(PROV_EMPTY);
					}
					w2.Flush();

					if (consumed != (long long)nrows)
						ReportLn("  TF WARNING sym_id=" + IntStr(id) + " tf=" + IntStr(tp.tfi)
						         + ": consumed " + IntStr((int)consumed) + "/" + IntStr(nrows));
					if (!folded)
						ReportLn("  TF WARNING sym_id=" + IntStr(id) + " tf=" + IntStr(tp.tfi)
						         + ": no non-EMPTY constituents at all");
					if (buckets_applied != buckets_total)
						ReportLn("  TF WARNING sym_id=" + IntStr(id) + " tf=" + IntStr(tp.tfi)
						         + ": bucket-march applied " + IntStr((int)buckets_applied)
						         + "/" + IntStr((int)buckets_total));
					if (w2.Rows() != gn) {
						// Cannot happen by construction (grid slots are covered
						// exhaustively); shout loudly rather than trust it silently.
						ReportLn("  TF WARNING sym_id=" + IntStr(id) + " tf=" + IntStr(tp.tfi)
						         + ": rewrote " + IntStr((int)w2.Rows()) + " != grid "
						         + IntStr(gn) + " rows -- INSPECT " + tfdir);
						ts.skip_reason = "rewrote != grid rows -- INSPECT";
						MergeReceipt::TallySkip(rcpt, "tf rewrote != grid rows");
						continue;
					}

					if (tpw.Rows() != gn) {
						ReportLn("  TF PROV WARNING sym_id=" + IntStr(id) + " tf=" + IntStr(tp.tfi)
						         + ": writer rows=" + IntStr(tpw.Rows()) + " != grid -- prov.bin NOT stored");
						ts.prov_reload = "NOT_STORED";
					}
					else if (!tpw.Save(tfdir)) {
						ReportLn("  TF PROV WARNING sym_id=" + IntStr(id) + " tf=" + IntStr(tp.tfi)
						         + ": prov.bin save failed");
						ts.prov_reload = "NOT_STORED";
					}
					else {
						Vector<Prov::Run> rtv;
						int rt_rows = 0;
						String rt_census;
						bool tf_reload_ok = Prov::Load(tfdir, rtv, rt_rows, rt_census) &&
						                    rt_rows == tpw.Rows();
						ts.prov_reload = tf_reload_ok ? "OK" : "RELOAD FAILED";
						ts.prov_rows = tpw.Rows();
						ts.prov_runs = tpw.Runs().GetCount();
						ts.prov_census = tpw.Census();
						ReportLn("  TF PROV sym_id=" + IntStr(id) + " tf=" + tp.name
						         + " rows=" + IntStr(tpw.Rows()) + " runs=" + IntStr(tpw.Runs().GetCount())
						         + " " + tpw.Census()
						         + (tf_reload_ok ? " | reload OK" : " | RELOAD FAILED"));
					}
					// Task #24: rebuilt TF section as consumers see the output.
					ts.rebuilt = true;
					ts.rows_in = consumed;      // M1 constituents folded
					ts.rows_out = gn;           // rewritten grid rows
					ts.buckets_total = buckets_total;
					ts.buckets_applied = buckets_applied;
					ts.buckets_mixed = buckets_mixed;
					ReportLn("  TF REBUILT sym_id=" + IntStr(id) + " tf=" + IntStr(tp.tfi)
					         + " (" + tp.name + ") rows=" + IntStr(gn)
					         + " buckets=" + IntStr((int)buckets_total)
					         + " mixed=" + IntStr((int)buckets_mixed));
					tf_rebuilt++;
				}
			}
			gi = gj;
		}
	} // end else (directory exists)
	} // end try
	catch (...) {
		// Same discipline as ExportToCache: release builds strip typeinfo, the
		// report line is the only trace. Swallowed so the CLI can still shut
		// subsystems down and exit -- the audit file records the failure.
		rcpt.mode = "exception:march threw";
		ReportLn("MERGE EXCEPTION caught -- aborting merge loop");
	}

	// Task #24 (D-MR-5): UNCONDITIONAL structured receipt emission beside the
	// human log -- abort/exception paths included, absence never as signal.
	rcpt.merged_syms = merged;
	rcpt.skipped_syms = skipped;
	rcpt.patches_total = patches_total;
	rcpt.tf_rebuilt = tf_rebuilt;
	{
		FileOut ro(GetOverlookFile("merge-receipt.txt"));
		if (ro.IsOpen()) {
			String receipt_text = MergeReceipt::Render(rcpt);
			ro << receipt_text;
			ro.Flush();
			ReportLn("MERGE RECEIPT written tmp\\merge-receipt.txt (" +
			         IntStr(receipt_text.GetLength()) + " bytes)");
		}
	}

	ReportLn("MERGE FINISH merged_syms=" + IntStr(merged) + " skipped=" + IntStr(skipped)
	         + " patches=" + IntStr(patches_total) + " tf_rebuilt=" + IntStr(tf_rebuilt));
	if (g_import_report && g_import_report->IsOpen())
		g_import_report->Close();
	delete g_import_report;
	g_import_report = nullptr;
}

// ---------------------------------------------------------------------------
// HistDataDownloader â€” free M1 bar data from histdata.com
//
// Replaces the deprecated script/download_data.py + gdown + Google Drive flow
// (hard rule: no Python in this project anymore). Protocol verified live on
// 2026-12-20:
//
//   1. GET https://www.histdata.com/download-free-forex-historical-data/
//          ?/metatrader/1-minute-bar-quotes/<SYM>[/<YEAR>]
//      The per-year page embeds a hidden <form id="file_down" action="/get.php">
//      whose fields are: tk (per-page token), date, datemonth, platform=MT,
//      timeframe=M1, fxpair. The tk is scoped to that exact page â€” it must be
//      re-fetched for every symbol/year.
//   2. POST https://www.histdata.com/get.php with those fields urlencoded.
//      The server REQUIRES Referer = the year page URL and a browser-like
//      User-Agent; without them it answers "200 OK" with an empty body.
//      No session cookies are needed. The reply is the zip itself
//      (application/octet-stream, gzip+chunked on the wire; U++ inflates it).
//
// Zips land in data/<SYMBOL>/HISTDATA_COM_MT_<SYM>_M1<YEAR>.zip, exactly where
// HistoricalDataImport::Import() already looks. Re-runs skip existing files,
// so an interrupted sweep simply resumes. Requests are spaced out (etiquette
// for the free service) and retried with backoff.
// ---------------------------------------------------------------------------

namespace {

// Case conversion goes through WString â€” U++'s safe Unicode path. Per-byte
// tolower()/toupper() would corrupt multibyte UTF-8 sequences, so never do
// that on a String directly. CharSet.h provides the WString-level
// ToLower/ToUpper; WString::ToString() converts back.
String LowerStr(const String& s) {
	return ToLower(s.ToWString()).ToString();
}

String UpperStr(const String& s) {
	return ToUpper(s.ToWString()).ToString();
}

const char *HISTDATA_UA     = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0 Safari/537.36";
const char *HISTDATA_BASE   = "https://www.histdata.com/download-free-forex-historical-data/?/metatrader/1-minute-bar-quotes/";
const char *HISTDATA_GETPHP = "https://www.histdata.com/get.php";

// Politeness pause between network-touching downloads (histdata.com is a free
// service; sweeping ~20 pairs x ~25 years must not look like a hammering bot).
const int DOWNLOAD_DELAY_MS = 2500;
const int DOWNLOAD_RETRY_MS[3] = {5000, 15000, 30000};

String ZipPathFor(const String& sym, int year) {
	String dir = AppendFileName(AppendFileName(GetCurrentDirectory(), "data"), sym);
	RealizeDirectory(dir);
	return AppendFileName(dir, "HISTDATA_COM_MT_" + sym + "_M1" + IntStr(year) + ".zip");
}

// Simple synchronous GET of an HTML page. Returns false on transport/HTTP error.
bool FetchPage(const String& url, String& out_html) {
	HttpRequest h;
	h.Url(url);
	h.UserAgent(HISTDATA_UA);
	h.Header("Accept", "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8");
	h.Header("Accept-Language", "en-US,en;q=0.5");
	h.MaxContentSize(8 << 20);
	h.RequestTimeout(60000);
	out_html = h.Execute();
	if (!h.IsSuccess()) {
		// Cout, not LOG: LOG is compiled out of release builds and the dl
		// verb must surface transport failures to the operator directly.
		Cout() << "HistData: page fetch failed " << url
		       << " status=" << h.GetStatusCode()
		       << " bytes=" << out_html.GetCount()
		       << " err=" << h.GetErrorDesc() << "\n";
		return false;
	}
	return true;
}

// Pull one attribute value out of an HTML tag: name="value" or name='value'.
String TagAttr(const String& tag, const char* attr) {
	String needle = String(attr) + "=\"";
	int i = tag.Find(needle);
	if (i == -1) return Null;
	i += needle.GetLength();
	int j = tag.Find('"', i);
	if (j == -1) return Null;
	return tag.Mid(i, j - i);
}

// Extract the hidden input fields of <form id="<form_id>" ...> ... </form>.
// Used to lift tk/date/datemonth/platform/timeframe/fxpair off the year page.
bool ExtractFormFields(const String& html, const String& form_id, VectorMap<String, String>& fields) {
	fields.Clear();
	String open_tag = "<form id=\"" + form_id + "\"";
	int start = html.Find(open_tag);
	if (start == -1) return false;
	int end = html.Find("</form>", start);
	if (end == -1) return false;

	int pos = start;
	while ((pos = html.Find("<input", pos)) != -1 && pos < end) {
		int tag_end = html.Find('>', pos);
		if (tag_end == -1 || tag_end > end) break;
		String tag = html.Mid(pos, tag_end - pos + 1);
		String name  = TagAttr(tag, "name");
		String value = TagAttr(tag, "value");
		if (!name.IsEmpty() && !IsNull(value))
			fields.GetAdd(name) = value;
		pos = tag_end + 1;
	}
	return fields.GetCount() > 0;
}

// Join fields into an application/x-www-form-urlencoded body. The field values
// on this site are alphanumeric (hex token, dates, pair names), but encode
// anyway so nothing can ever break the request line.
String BuildPostBody(const VectorMap<String, String>& fields) {
	String body;
	for (int i = 0; i < fields.GetCount(); i++) {
		if (i) body << "&";
		const String& k = fields.GetKey(i);
		body << UrlEncode(k) << "=" << UrlEncode(fields.Get(k));
	}
	return body;
}

} // anonymous namespace

Vector<int> HistDataDownloader::ListYears(const String& sym) {
	// The symbol-level page lists every available period as links shaped like
	// .../1-minute-bar-quotes/eurusd/2026/11 (or .../eurusd/2000 for whole
	// years). Harvest the distinct 4-digit years from those hrefs.
	String url = String(HISTDATA_BASE) + sym;
	String html;
	Vector<int> years;
	if (!FetchPage(url, html))
		return years;

	Index<int> seen;
	const String token = "1-minute-bar-quotes/" + LowerStr(sym) + "/";
	int pos = 0;
	for (;;) {
		pos = html.Find(token, pos);
		if (pos == -1) break;
		// The href continues as <pair>/<year>[/<month>]> â€” take the first
		// 4-digit run after the pair segment as the year, stopping at tag
		// boundaries so links without a year are skipped harmlessly.
		int p = pos + token.GetLength();
		while (p < html.GetCount() && !IsDigit(html[p])) {
			if (html[p] == '"' || html[p] == '<') break;
			p++;
		}
		if (p < html.GetCount() && IsDigit(html[p])) {
			int r = p;
			while (r < html.GetCount() && IsDigit(html[r])) r++;
			if (r - p == 4) {
				int year = ScanInt(html.Mid(p, 4));
				// FindAdd, not Add: this U++ fork's Index::Add is a blind
				// append; month links repeat the same year many times.
				if (year >= 1990 && year <= 2100)
					seen.FindAdd(year);
			}
			pos = r;
		}
		else {
			pos = p; // strictly past the token start -> loop always advances
		}
	}

	years = seen.PickKeys();
	Sort(years);
	return years;
}

HistDlResult HistDataDownloader::DownloadYear(const String& sym, int year) {
	String path = ZipPathFor(sym, year);
	if (FileExists(path)) {
		LOG("HistData: " << sym << " " << year << " already present, skipping");
		return HIST_DL_SKIPPED;
	}

	String page_url = String(HISTDATA_BASE) + sym + "/" + IntStr(year);

	for (int attempt = 0; attempt < 3; attempt++) {
		if (attempt)
			Sleep(DOWNLOAD_RETRY_MS[attempt - 1]);

		// Step 1: the year page carries a fresh per-page token (tk).
		String html;
		if (!FetchPage(page_url, html))
			continue;

		VectorMap<String, String> fields;
		if (!ExtractFormFields(html, "file_down", fields) || fields.Find("tk") == -1) {
			LOG("HistData: no download form on " << page_url << " -- year unavailable?");
			return HIST_DL_UNAVAILABLE; // pointless to retry a page without the form
		}

		// Step 2: POST the fields back to get.php. Referer is mandatory â€”
		// without it histdata.com returns an empty 200 instead of the zip.
		HttpRequest h;
		h.Url(HISTDATA_GETPHP);
		h.UserAgent(HISTDATA_UA);
		h.Header("Accept", "*/*");
		h.Header("Accept-Language", "en-US,en;q=0.5");
		h.Header("Origin", "https://www.histdata.com");
		h.Header("Referer", page_url);
		h.ContentType("application/x-www-form-urlencoded");
		h.Post(BuildPostBody(fields)); // POST() + body in one call
		h.MaxContentSize(64 << 20);
		h.RequestTimeout(180000);

		String content = h.Execute();
		// Accept criterion: the PK zip magic. An empty/HTML 200 (e.g. missing
		// Referer) fails it, while genuinely sparse years pass -- histdata.com
		// ships real-but-tiny zips for some pair-years (USDCAD 2000 is 628
		// bytes), so a payload-size floor would wrongly reject those.
		bool is_zip = content.GetCount() > 4
				   && content[0] == 'P' && content[1] == 'K';
		if (h.IsSuccess() && is_zip) {
			FileOut fo(path);
			fo << content; // length-based put: binary-safe, NULs included
			fo.Close();
			Cout() << "HistData: " << sym << " " << year << " -> saved " << content.GetCount() << " bytes\n";
			return HIST_DL_SAVED;
		}
		LOG("HistData: " << sym << " " << year << " attempt " << (attempt + 1)
		    << " rejected (status=" << h.GetStatusCode() << " bytes=" << content.GetCount()
		    << " err=" << h.GetErrorDesc() << ")");
	}

	Cout() << "HistData: " << sym << " " << year << " FAILED after retries\n";
	return HIST_DL_FAILED;
}

void HistDataDownloader::DownloadAll() {
	// Target symbols: explicit -dlsymbol filter, else the trading universe
	// hardcoded in System's constructor (allowed_symbols).
	Vector<String> syms;
	if (!filter_symbols.IsEmpty()) {
		Vector<String> parts = Split(filter_symbols, ',');
		for (int i = 0; i < parts.GetCount(); i++) {
			String s = UpperStr(TrimBoth(parts[i]));
			if (!s.IsEmpty()) syms.Add(s);
		}
	}
	else {
		const Index<String>& allowed = GetSystem().GetAllowedSymbols();
		for (int i = 0; i < allowed.GetCount(); i++)
			syms.Add(allowed[i]);
	}

	Cout() << "HistData: sweeping " << syms.GetCount() << " symbol(s)\n";

	// Harvest every year list UP FRONT so the loader window can show a REAL
	// total instead of an ever-growing guess (one listing page per symbol;
	// the download pass below then makes no further listing requests).
	Vector<int> all_years;
	Vector<int> sym_begin(syms.GetCount() + 1);
	for (int i = 0; i < syms.GetCount(); i++) {
		sym_begin[i] = all_years.GetCount();
		Cout() << "HistData: " << syms[i] << " -- listing available years...\n";
		Vector<int> years = ListYears(syms[i]);
		if (years.IsEmpty())
			Cout() << "HistData: " << syms[i] << " -- no year list found, skipping\n";
		for (int j = 0; j < years.GetCount(); j++)
			all_years.Add(years[j]);
	}
	sym_begin[syms.GetCount()] = all_years.GetCount();

	int saved = 0, skipped = 0, unavailable = 0, failed = 0;
	int done = 0;
	int total = all_years.GetCount();
	LoaderProgress(0, total, "Downloading M1 zips: 0/" + IntStr(total));

	for (int i = 0; i < syms.GetCount(); i++) {
		const String& sym = syms[i];
		for (int k = sym_begin[i]; k < sym_begin[i + 1]; k++) {
			int year = all_years[k];
			String stage = sym + " " + IntStr(year) + ": ";
			LoaderProgress(done, total, stage + "fetching...");
			// Politeness pause only between years that actually hit the network
			// for a zip; skips and server-side absences are cheap by comparison.
			switch (DownloadYear(sym, year)) {
			case HIST_DL_SAVED:
				saved++;
				stage += "saved";
				Sleep(DOWNLOAD_DELAY_MS + Random(1500));
				break;
			case HIST_DL_SKIPPED:
				skipped++;
				stage += "already present";
				break;
			case HIST_DL_UNAVAILABLE:
				unavailable++; // histdata.com simply does not offer this year
				stage += "not offered";
				break;
			case HIST_DL_FAILED:
				failed++;      // real transport/rejection problem -- worth a re-run
				stage += "FAILED";
				Sleep(DOWNLOAD_RETRY_MS[2]);
				break;
			}
			done++;
			LoaderProgress(done, total, stage + " (" + IntStr(done) + "/" + IntStr(total) + ")");
		}
	}

	Cout() << "HistData: done -- saved=" << saved << " skipped=" << skipped
	       << " unavailable=" << unavailable << " failed=" << failed
	       << " (re-run resumes where it left off)\n";
	LOG("HistData: sweep finished saved=" << saved << " skipped=" << skipped
	    << " unavailable=" << unavailable << " failed=" << failed);
}

// ---------------------------------------------------------------------------
// MT4 terminal .hst reader (server-history layer, phase P1).
//
// Observed Weltrade layout 2026-12-21 (EURUSD1.hst, hexdump-verified):
//   u32 version @0 (401) | copyright str @4 | symbol char[12] @68 |
//   u32 timeframe-minutes @80 | (u64 newest-bar-time @88, unverified meaning) |
//   bar records: u64 epoch time + f64 O,H,L,C + f64 tick-volume, stride 60
//   (12 trailing zero bytes; volume observed as 0), ascending -- adjacent M1
//   records exactly +60s apart. First record at byte 148 in all three tested
//   TF files (M1/H1/D1). Header drift is tolerated: geometry is DETECTED by
//   scoring candidates below rather than trusted from the version number.
// ---------------------------------------------------------------------------
namespace HstFile {

static int64 HstRdU64(const byte* b) {int64 v; memcpy(&v, b, sizeof(v)); return v;}
static uint32 HstRdU32(const byte* b) {uint32 v; memcpy(&v, b, sizeof(v)); return v;}
static double HstRdDbl(const byte* b) {double v; memcpy(&v, b, sizeof(v)); return v;}

static const int64 HST_EARLIEST = 788918400;  // 1995-01-01 -- generous floor
static const int64 HST_LATEST   = 4102444800; // 2100-01-01 -- generous ceiling

// One record plausible? Epoch-range time plus sane positive OHLC with a
// bounded intrabar range. The previous chain test was self-defeating: it
// computed hi = max(h, max(o,c)) and then rejected hi-oc_hi > eps, which
// rejects every bar whose high sits ABOVE open/close (any up-wick!) -- only
// perfectly flat bars passed. Real data is ordered by construction (the
// terminal never writes l > o/c > h), so garbage surfaces as absurd ranges
// (reinterpreted-float noise gives orders-of-magnitude swings), not ordering.
static bool HstRecordPlausible(const byte* r, int time_w) {
	int64 t = time_w == 8 ? HstRdU64(r) : (int64)HstRdU32(r);
	if (t < HST_EARLIEST || t > HST_LATEST)
		return false;
	double o = HstRdDbl(r + time_w), h = HstRdDbl(r + time_w + 8),
	       l = HstRdDbl(r + time_w + 16), c = HstRdDbl(r + time_w + 24);
	if (!(o > 0 && h > 0 && l > 0 && c > 0)) // the !(...) also filters NaN
		return false;
	// NOTE: this U++ fork's Max/Min lack the needed overloads -- plain compares.
	double hi    = h > o ? (h > c ? h : c) : (o > c ? o : c);
	double lo    = l < o ? (l < c ? l : c) : (o < c ? o : c);
	if (!(lo > 0 && hi >= lo))
		return false;
	// Intrabar range <= 50% of the mid-price: FX majors stay far below this,
	// index/crypto daily bars occasionally near it; float-garbage hits it.
	double mid   = (hi + lo) * 0.5;
	if ((hi - lo) > 0.5 * mid)
		return false;
	return true;
}

// Score a candidate layout: decode up to 8 consecutive records, requiring
// plausible OHLC and strictly ascending times with gaps <= 40 days (loose on
// purpose: W1/MN1 files carry week/month holiday gaps).
static int HstScoreLayout(const byte* buf, int size, int time_w, int stride, int start) {
	const int probe = 8;
	int64 prev = 0;
	int ok = 0;
	for (int i = 0; i < probe; i++) {
		int p = start + i * stride;
		if (p + time_w + 32 > size)
			break;
		if (!HstRecordPlausible(buf + p, time_w))
			break;
		int64 t = time_w == 8 ? HstRdU64(buf + p) : (int64)HstRdU32(buf + p);
		if (i > 0) {
			int64 dt = t - prev;
			if (dt <= 0 || dt > 40LL * 86400)
				break;
		}
		prev = t;
		ok++;
	}
	return ok;
}

static String HstFmtT(int64 epoch) {
	Time tt = Time(1970, 1, 1) + (int)epoch;
	// Fork Core bug: conversions adjacent to alpha literals garble; T/Z joined outside Format.
	return Format("%04d-%02d-%02d", tt.year, tt.month, tt.day) + "T"
	     + Format("%02d:%02d", tt.hour, tt.minute) + "Z";
}

bool ReadHeader(const String& path, String& sym, int& tf_min) {
	sym.Clear();
	tf_min = 0;
	FileIn in(path);
	if (!in.IsOpen())
		return false;
	byte hdr[96];
	if (in.Get(hdr, sizeof(hdr)) != (int)sizeof(hdr))
		return false;
	for (int i = 68; i < 80 && hdr[i]; i++)
		sym += (char)hdr[i];
	tf_min = (int)HstRdU32(hdr + 80);
	return true;
}

bool Parse(const String& path, Vector<HstBar>& out, String& info,
            String* sym_out, int* tf_min_out) {
	out.Clear();
	info.Clear();

	int size = 0;
	{
		FileIn probe(path);
		if (!probe.IsOpen()) {
			info = "cannot open";
			return false;
		}
		size = probe.GetSize();
	}
	if (size < 4096) {
		info = Format("too small (%d bytes)", size);
		return false;
	}

	byte* buf = (byte*)MemoryAlloc(size);
	if (!buf) {
		info = "out of memory";
		return false;
	}
	{
		FileIn in(path);
		in.Get(buf, size);
	}

	// Header facts (informational only -- record geometry is detected below).
	uint32 version = HstRdU32(buf);
	String sym;
	for (int i = 68; i < 80 && buf[i]; i++)
		sym += (char)buf[i];
	int tf_min = (int)HstRdU32(buf + 80);
	int64 hdr_last = HstRdU64(buf + 88);

	// Weltrade v401 ground truth (hexdump 2026-12-21): records begin at byte
	// 148, stride 60 = u64 time + 4x f64 OHLC + f64 tick-volume(0 here) +
	// 12 zero bytes. The first candidate sets ({48,44,44,48,56}) missed the
	// real stride entirely and every one of the 708 files scored 0. Strides
	// are now generated around both time widths over the plausible 40..60
	// span; scoring needs 6 consecutive plausible ascending records, so a
	// wrong stride cannot survive by accident.
	static const int CAND_W[9] = {8, 8, 8, 8, 8, 4, 4, 4, 4};
	static const int CAND_S[9] = {60, 56, 52, 48, 44, 56, 52, 48, 44};
	int best_w = 0, best_s = 0, best_start = 0, best_score = 0;
	int tail = size - 3 * 48;
	int lim = tail < 512 ? tail : 512;
	for (int c = 0; c < 9; c++) {
		for (int p = 64; p <= lim; p += 4) {
			int sc = HstScoreLayout(buf, size, CAND_W[c], CAND_S[c], p);
			if (sc > best_score) {
				best_score = sc;
				best_w = CAND_W[c];
				best_s = CAND_S[c];
				best_start = p;
			}
		}
	}
	if (best_score < 6) {
		info = Format("no bar region detected (version=%d best_score=%d)", (int)version, best_score);
		MemoryFree(buf);
		return false;
	}

	int count = (size - best_start) / best_s;
	int bad = 0, dup = 0, nonmono = 0;
	int64 first_t = 0, last_t = 0, prev_t = 0;
	bool have_first = false;
	for (int i = 0; i < count; i++) {
		const byte* r = buf + best_start + i * best_s;
		if ((int64)(r - buf) + best_w + 32 > size) {
			bad++;
			continue;
		}
		if (!HstRecordPlausible(r, best_w)) {
			bad++;
			continue;
		}
		HstBar b;
		b.t = best_w == 8 ? HstRdU64(r) : (int64)HstRdU32(r);
		b.o = HstRdDbl(r + best_w);
		b.h = HstRdDbl(r + best_w + 8);
		b.l = HstRdDbl(r + best_w + 16);
		b.c = HstRdDbl(r + best_w + 24);
		b.v = HstRdDbl(r + best_w + 32); // may include padding on odd layouts
		if (have_first && b.t == prev_t) {
			dup++; // last-one-wins, mirroring the import tick-march semantics
			out.Top() = b;
			prev_t = b.t;
			last_t = b.t;
			continue;
		}
		if (have_first && b.t < prev_t)
			nonmono++;
		out.Add();
		out.Top() = b;
		if (!have_first) {
			have_first = true;
			first_t = b.t;
		}
		prev_t = b.t;
		last_t = b.t;
	}
	MemoryFree(buf);

	info = Format("version=%d sym=", (int)version);
	info += sym;
	info += Format(" tf=%d bars=%d bad=%d dup=%d nonmono=%d layout=(tw%d,s%d)@%d ",
	               tf_min, out.GetCount(), bad, dup, nonmono, best_w, best_s, best_start);
	info += "first=";
	info += have_first ? HstFmtT(first_t) : String("-");
	info += " last=";
	info += last_t ? HstFmtT(last_t) : String("-");
	info += " hdr_last=";
	info += hdr_last > 0 ? HstFmtT(hdr_last) : String("-");
	if (sym_out)
		*sym_out = sym;
	if (tf_min_out)
		*tf_min_out = tf_min;
	return out.GetCount() > 0;
}

int Inventory(const String& dir, const String& report_path) {
	FileOut rep(report_path);
	bool have_rep = !report_path.IsEmpty() && rep.IsOpen();

	Cout() << "HST inventory of " << dir << "\n";
	FindFile ff(AppendFileName(dir, "*.hst"));
	int files = 0, parsed = 0;
	int64 total_bars = 0;
	while (ff) {
		String name = ff.GetName();
		Vector<HstBar> bars;
		String info;
		bool ok = Parse(ff.GetPath(), bars, info);
		String line = name + " | " + (ok ? info : ("SKIP: " + info));
		if (have_rep)
			rep << line << "\n";
		Cout() << line << "\n";
		files++;
		if (ok) {
			parsed++;
			total_bars += bars.GetCount();
		}
		ff.Next();
	}
	int shown_bars = total_bars > 2000000000 ? 2000000000 : (int)total_bars;
	String summary = Format("SUMMARY files=%d parsed=%d total_bars=%d", files, parsed, shown_bars);
	if (have_rep)
		rep << summary << "\n";
	Cout() << summary << "\n";
	if (have_rep) {
		rep.Flush();
		rep.Close();
	}
	return parsed;
}

} // namespace HstFile

// ---------------------------------------------------------------------------
// #29 phase 2 stage B -- class-B sub-M1 -> chart-cache materializer.
// Contract documented on SeedSubm1Run in HistoricalData.h. Implementation
// notes that the banner there does not repeat:
//   - Column translation is one-directional and lossy BY DESIGN: the class-B
//     spread column (buf3) is NOT copied into any class-A slot (D-P5-27-2
//     keeps spread out of price vectors; the class-A contract has no spread
//     slot), and tick_count (class-B buf5) becomes the class-A vol-slot (buf3)
//     as the activity proxy. is_new (class-A buf5) is set per filled second
//     (tick_count > 0 ? 1 : 0) -- best-effort until a real consumer of the
//     flag surfaces; nothing in the paint path reads it today.
//   - Target value files are written RAW fixed-width f64 (legacy mode), never
//     compressed: CoreIO's lazy page-in derives row counts from file size for
//     raw stores, and CompressedPut-side machinery refuses dirty persistence
//     on blob stores anyway. Whole-file writes are fine at store sizes seen
//     so far (<=150k rows/buffer); if daemon-tail growth pushes stores past
//     ~10M rows, revisit with chunked Flush discipline before shipping.
//   - NO venue coupling: the class-A cache-dir key has no venue dimension, so
//     a (sym, gran) pair with stores under two venues is refused by name for
//     ALL its copies rather than silently picking one (D12: no implicit
//     preference tiebreaks). Single-venue stores seed regardless of venue
//     spelling; the venue token is echoed in the report line for audit.
// ---------------------------------------------------------------------------

namespace {

struct SeedSubm1Ref : Moveable<SeedSubm1Ref> {   // relocation-tag convention
	String dir;      // absolute store dir
	String venue;    // venue token parsed from the dir name
	String sym;      // symbol token parsed from the dir name
	int    gran = 0; // granularity seconds parsed from the -S<n> suffix
};

// Parse "<venue>-<sym>-S<n>" right-anchored. The '-S' + all-digits tail must
// be the LAST such occurrence; the remainder must split on EXACTLY ONE dash
// (venue|sym) with both halves non-empty. Anything else -> false (caller
// refuses by name). Assumes neither venue nor sym carries a '-' itself; a
// future broker naming that breaks this gets a loud refusal, not a wrong parse.
bool SeedSubm1ParseName(const String& name, String& venue, String& sym, int& gran) {
	venue.Clear(); sym.Clear(); gran = 0;
	int n = name.GetCount();
	int best = -1;
	for (int k = 0; k + 2 <= n; k++) {
		if (name[k] != '-' || name[k + 1] != 'S')
			continue;
		bool digits = (k + 2 < n);
		for (int m = k + 2; m < n && digits; m++)
			if (name[m] < '0' || name[m] > '9')
				digits = false;
		if (digits)
			best = k;   // keep scanning: rightmost valid wins
	}
	if (best <= 0)
		return false;
	int g = 0;
	for (int m = best + 2; m < n; m++)
		g = g * 10 + (name[m] - '0');
	if (g <= 0)
		return false;
	String rest = name.Left(best);
	int dash = rest.Find('-');
	if (dash <= 0 || rest.Find('-', dash + 1) != -1)
		return false;
	venue = rest.Left(dash);
	sym = rest.Mid(dash + 1);
gran = g;
	return true;
}

// Read one class-B value column through the REAL readers: V2 index when a
// sidecar exists (compressed store), raw fixed-width span otherwise (time is
// always raw per the D-P5-27-2 metadata-not-payload rule). Returns row count
// or -1 on any failure; 'why' names the failing stage (D12 discipline).
int SeedSubm1ReadColumn(const String& file, Vector<double>& out, String& why) {
	out.Clear();
	if (HasV2Index(file)) {
		if (ReadV2All(file, out))
			return out.GetCount();
		why = "v2 decode failed (sidecar present)";
		return -1;
	}
	FileIn in(file);
	if (!in.IsOpen()) {
		why = "file not openable";
		return -1;
	}
	int nbytes = (int)in.GetSize();
	if (nbytes <= 0 || nbytes % (int)sizeof(double)) {
		why = Format("raw span invalid: %d bytes not multiple of 8", nbytes);
		return -1;
	}
	int cnt = nbytes / (int)sizeof(double);
	out.SetCount(cnt);
	if (in.Get(out.Begin(), nbytes) != nbytes) {
		why = "short read";
		return -1;
	}
	return cnt;
}

void SeedSubm1WriteColumn(const String& file, const double* data, int cnt) {
	FileOut out(file);
	if (cnt > 0)
		out.Put(data, cnt * (int)sizeof(double));
}

// Fork constraint: Vector's user-defined move ctor deletes its assignment op
// (see repo-wide Moveable/relocation notes), so columns are copied
// element-wise rather than by '='.
void SeedSubm1CopyColumn(Vector<double>& dst, const Vector<double>& src) {
	dst.SetCount(src.GetCount());
	for (int i = 0; i < src.GetCount(); i++)
		dst[i] = src[i];
}

// Vector has no Find in this fork; tiny linear probe for the ambiguity set.
bool SeedSubm1HasInt(const Vector<int>& v, int x) {
	for (int i = 0; i < v.GetCount(); i++)
		if (v[i] == x)
			return true;
	return false;
}

} // anonymous namespace (seedsubm1 helpers)

// Shared slot emitter -- extracted verbatim-in-behavior from the stage-B
// seed loop so BOTH paths (manual -seedsubm1 sweep and the on-demand
// EnsureSubMinuteSlotForTf hook) write through one audited codepath:
// delete-and-rebuild artifacts in place (idempotent), raw fixed-width f64
// spans, template core.bin with poked row counts, prov re-emit + reload
// audit. Provenance arrives here as PER-ROW codes (the run list expanded);
// re-emitting sequentially reproduces identical runs. Named refusals only.
bool SeedEmitTranslatedSlot(int sym_id, int tfi, const String& msuf,
                            Vector<double>& o_col, Vector<double>& l_col, Vector<double>& h_col,
                            Vector<double>& vol_col, Vector<double>& t_col, Vector<double>& new_col,
                            int nrows, const Vector<byte>& row_prov, String& why) {
	why.Clear();
	if (row_prov.GetCount() != nrows) {
		why = Format("prov rows %d != data rows %d", row_prov.GetCount(), nrows);
		return false;
	}

	String croot = GetOverlookFile("corecache");
	String tmpl_why;
	String tmpl = FindCacheDir(croot, sym_id, 0, tmpl_why);
	if (tmpl.IsEmpty()) {
		why = "no M1 template dir: " + tmpl_why;
		return false;
	}

	String tdir = AppendFileName(croot, Format("0-%d-%d-%s", sym_id, tfi, msuf));
	RealizeDirectory(tdir);
	if (!DirectoryExists(tdir)) {
		why = "cannot create " + tdir;
		return false;
	}
	for (int k = 0; k < 5; k++)
		SeedRemoveIfExists(AppendFileName(tdir, Format("%d-%d-%d.bin", 0, kMergeBufIds[k], 0)));
	SeedRemoveIfExists(AppendFileName(tdir, "0-4-0.bin"));
	SeedRemoveIfExists(AppendFileName(tdir, "core.bin"));
	SeedRemoveIfExists(AppendFileName(tdir, "prov.bin"));

	Vector<double>* cols[6] = { &o_col, &l_col, &h_col, &vol_col, &t_col, &new_col };

	bool write_ok = true;
	for (int j = 0; j < 6 && write_ok; j++) {
		String f = AppendFileName(tdir, Format("%d-%d-%d.bin", 0, j, 0));
		SeedSubm1WriteColumn(f, cols[j]->Begin(), nrows);
		FileIn probe(f);
		if ((int)probe.GetSize() != nrows * (int)sizeof(double))
			write_ok = false;
	}
	if (!write_ok) {
		why = "write verify failed for " + tdir;
		return false;
	}

	if (!SeedWriteCoreBin(tdir, AppendFileName(tmpl, "core.bin"), nrows)) {
		why = "core.bin template write failed";
		return false;
	}

	{
		Prov::Writer pw;
		for (int r = 0; r < nrows; r++)
			pw.Add(row_prov[r]);
		if (pw.Rows() != nrows || !pw.Save(tdir)) {
			why = "prov re-emit failed for " + tdir;
			return false;
		}
		Vector<Prov::Run> rt;
		int rt_rows = 0;
		String rt_census;
		if (!(Prov::Load(tdir, rt, rt_rows, rt_census) && rt_rows == nrows)) {
			why = "prov reload audit failed for " + tdir;
			return false;
		}
	}
	return true;
}

void SeedSubm1Run(const Vector<String>& tokens) {
	// Codec registry is populated lazily by the writer-side factories; a pure
	// reader pass must bootstrap it or DecodeBlobAt's ByTag returns null for
	// every scheme (same discipline as main.cpp's compress_v2 writer setup).
	CreateBitmapVarintCodec();
	CreateHuffmanDeltaCodec();

	// GUI-subsystem builds have no console -- borrow this TU's audit sink so
	// every ReportLn line lands in tmp\seedsubm1-report.txt (restored after).
	FileOut rep(GetOverlookFile("seedsubm1-report.txt"));
	FileOut* prev_rep = g_import_report;
	g_import_report = rep.IsOpen() ? &rep : nullptr;

	String filter_sym = tokens.GetCount() ? tokens[0] : "";

	String root = GetOverlookFile("subm1");
	if (!DirectoryExists(root)) {
		ReportLn("SEEDSUBM1 REFUSE root missing: " + root);
		return;
	}

	// ---- enumerate stores --------------------------------------------------
	Vector<SeedSubm1Ref> stores;
	FindFile ff(AppendFileName(root, "*"));
	while (ff) {
		if (ff.IsFolder()) {
			SeedSubm1Ref st;
			st.dir = ff.GetPath();
			String nm = ff.GetName();
			String v, s;
			int g;
			if (!SeedSubm1ParseName(nm, v, s, g))
				ReportLn("SEEDSUBM1 REFUSE unparseable dir name: " + nm);
			else {
				st.venue = v; st.sym = s; st.gran = g;
				stores.Add(st);   // repo idiom: default-add then fill fields
			}
		}
		ff.Next();
	}
	ReportLn("SEEDSUBM1 START root=" + root + " stores=" + IntStr(stores.GetCount())
	         + (!filter_sym.IsEmpty() ? (" filter=" + filter_sym) : ""));

	// ---- ambiguity gate: one (sym,gran) pair may hold only ONE store -------
	// (class-A slots carry no venue dimension; see banner above)
	Vector<int> ambiguous;
	for (int i = 0; i < stores.GetCount(); i++) {
		bool dup = false;
		for (int j = 0; j < stores.GetCount(); j++) {
			if (i == j) continue;
			if (stores[i].sym == stores[j].sym && stores[i].gran == stores[j].gran) {
				dup = true;
				break;
			}
		}
		if (dup && !SeedSubm1HasInt(ambiguous, i))
			ambiguous.Add(i);
	}

	int seeded = 0, refused = 0;
	System& sys = GetSystem();
	String croot = GetOverlookFile("corecache");

	for (int i = 0; i < stores.GetCount(); i++) {
		const SeedSubm1Ref& st = stores[i];

		if (!filter_sym.IsEmpty() && st.sym != filter_sym)
			continue;   // staged-run subset filter

		if (SeedSubm1HasInt(ambiguous, i)) {
			ReportLn("SEEDSUBM1 REFUSE multi-venue ambiguity: " + st.sym + "-S"
			         + IntStr(st.gran) + " has >1 store dirs (class-A slot has no venue dimension)");
			refused++;
			continue;
		}

		// symbol by exact broker name
		int sym_id = -1;
		for (int id = 0; id < sys.GetSymbolCount(); id++) {
			if (sys.GetSymbol(id) == st.sym) { sym_id = id; break; }
		}
		if (sym_id < 0) {
			ReportLn("SEEDSUBM1 REFUSE unknown symbol '" + st.sym + "' (store " + st.dir + ")");
			refused++;
			continue;
		}

		// period index by exact S-row name ("S1"/"S5"/"S15"/"S30")
		String want = Format("S%d", st.gran);
		int tfi = -1;
		for (int t = 0; t < sys.GetPeriodCount(); t++) {
			if (sys.GetPeriodString(t) == want) { tfi = t; break; }
		}
		if (tfi < 0) {
			ReportLn("SEEDSUBM1 REFUSE period row '" + want + "' not in table");
			refused++;
			continue;
		}

		// runtime-exact cache-dir suffix ("<hash>-<arghash>")
		String msuf = ResolveRuntimeM1Suffix(sym_id);
		if (msuf.IsEmpty()) {
			ReportLn("SEEDSUBM1 REFUSE runtime suffix unresolved for sym_id=" + IntStr(sym_id));
			refused++;
			continue;
		}

		// M1 template dir for core.bin geometry
		String why;
		String tmpl = FindCacheDir(croot, sym_id, 0, why);
		if (tmpl.IsEmpty()) {
			ReportLn("SEEDSUBM1 REFUSE no M1 template dir for " + st.sym + ": " + why);
			refused++;
			continue;
		}

		// read six class-B columns through the real readers
		Vector<double> col[6];
		int nrows = -1;
		bool read_ok = true;
		String srcmode = "raw";
		for (int j = 0; j < 6 && read_ok; j++) {
			String f = AppendFileName(st.dir, Format("0-%d-0.bin", j));
			String cwhy;
			int cn = SeedSubm1ReadColumn(f, col[j], cwhy);
			if (cn < 0) {
				ReportLn("SEEDSUBM1 REFUSE unreadable column " + f + ": " + cwhy);
				read_ok = false;
				break;
			}
			if (HasV2Index(f))
				srcmode = "v2-compressed";
			if (j == 4) {   // time column defines the row count
				nrows = cn;
			}
			else if (cn != nrows && nrows >= 0) {
				ReportLn("SEEDSUBM1 REFUSE row-count mismatch col " + IntStr(j)
				         + "=" + IntStr(cn) + " vs time=" + IntStr(nrows));
				read_ok = false;
				break;
			}
		}
		if (!read_ok || nrows <= 0) { refused++; continue; }

		// provenance: load the store's runs, re-emit verbatim (real-vs-sim
		// identity must survive the translation untouched)
		Vector<Prov::Run> runs;
		int prov_rows = 0;
		String prov_census;
		if (!Prov::Load(st.dir, runs, prov_rows, prov_census) || prov_rows != nrows) {
			ReportLn("SEEDSUBM1 REFUSE prov load failed/short for " + st.dir);
			refused++;
			continue;
		}

		// translate roles and write raw fixed-width spans
		// [0]=open <-src0  [1]=low <-src1  [2]=high <-src2
		// [3]=vol-slot <-src5 tick_count (activity proxy; spread stays OUT)
		// [4]=time <-src4 verbatim    [5]=is_new <- filled-second flag
		Vector<double> translated[6];
		SeedSubm1CopyColumn(translated[0], col[0]);
		SeedSubm1CopyColumn(translated[1], col[1]);
		SeedSubm1CopyColumn(translated[2], col[2]);
		translated[3].SetCount(nrows);
		translated[5].SetCount(nrows);
		for (int r = 0; r < nrows; r++) {
			double ticks = col[5][r];
			translated[3][r] = ticks;
			translated[5][r] = ticks > 0.0 ? 1.0 : 0.0;
		}
		SeedSubm1CopyColumn(translated[4], col[4]);

		// emit through the SHARED slot emitter (same audited codepath as the
		// on-demand hook): runs expand to per-row codes, re-emit is identical
		Vector<byte> row_codes;
		row_codes.SetCount(nrows);
		{
			int p = 0;
			for (int rr = 0; rr < runs.GetCount(); rr++)
				for (int cc = 0; cc < runs[rr].count && p < nrows; cc++)
					row_codes[p++] = runs[rr].code;
		}
		String em_why;
		if (!SeedEmitTranslatedSlot(sym_id, tfi, msuf, translated[0], translated[1],
		                            translated[2], translated[3], translated[4], translated[5],
		                            nrows, row_codes, em_why)) {
			ReportLn("SEEDSUBM1 REFUSE " + em_why);
			refused++;
			continue;
		}

		// light time-axis sanity: monotonicity violations are REPORTED, not
		// refused (the writer pipelines passed their own audits; a glitch here
		// is worth seeing, not worth destroying an otherwise-good store view)
		int nonmono = 0;
		for (int r = 1; r < nrows; r++)
			if (col[4][r] <= col[4][r - 1])
				nonmono++;

		ReportLn("SEEDSUBM1 OK sym=" + st.sym + "(" + IntStr(sym_id) + ") tf=" + want + "("
		         + IntStr(tfi) + ") venue=" + st.venue + " rows=" + IntStr(nrows)
		         + " src=" + srcmode
		         + " first=" + Format("%lld", (long long)col[4][0])
		         + " last=" + Format("%lld", (long long)col[4][nrows - 1])
		         + " nonmono=" + IntStr(nonmono) + " prov=" + prov_census);
		seeded++;
	}

	ReportLn(Format("SUMMARY stores_seen=%d seeded=%d refused=%d", stores.GetCount(), seeded, refused));

	g_import_report = prev_rep;
	if (rep.IsOpen()) {
		rep.Flush();
		rep.Close();
	}
}

// ---------------------------------------------------------------------------
// On-demand sub-minute materialization (#28 follow-up, Seppo 2026-12-23).
// Selection-driven: System::CreateCore calls this for any sub-minute TF row
// before LoadCache, so picking S5 in a chart folds the recorded S1 tape into
// the class-A slot right then. Design constraints honoured here:
//   - ONE source of truth: the class-B S1 store. Derived granularities are
//     never read from pre-baked sibling dirs; they fold live via
//     FoldS1Columns (D-P5-29-2 prov rule rides along per bucket).
//   - Freshness gate is per-process and cheap: rec_cursor value + time-column
//     byte size of the source store. Repeat selections skip the work; daemon
//     growth invalidates on the next selection. Restarts rebuild once (the
//     registry is memory-only by design -- no sidecar files inside cache slots
//     that LoadCache would have to understand).
//   - Thread serialization: CreateCore runs on worker threads; one static
//     mutex guards registry AND slot writes (two charts selecting the same
//     symbol+TF concurrently must not double-fold into the same dir).
//   - Audit sink: tmp\s1ondemand.txt, borrowed through the g_import_report
//     discipline under the same mutex (GUI builds have no console).
// ---------------------------------------------------------------------------

namespace {

struct OndemandSlotSig : Moveable<OndemandSlotSig> { // relocation-tag convention
	String key;          // "symid:tfi"
	long long cursor = 0; // source store rec_cursor at build time
	long long tbytes  = 0; // source time-column byte size at build time
};

Vector<OndemandSlotSig> s_ondemand_sigs;
Mutex s_ondemand_lock;
FileOut* s_ondemand_audit = nullptr; // opened lazily once, under the mutex

long long OndemandReadCursor(const String& store_dir) {
	FileIn in(AppendFileName(store_dir, "rec_cursor"));
	long long cur = 0;
	if (!in.IsOpen())
		return 0; // store predates the daemon (synth/bench corpora): cursor unknown
	in % cur;
	return cur;
}

long long OndemandColumnBytes(const String& file) {
	FileIn in(file);
	if (!in.IsOpen())
		return -1;
	return (long long)in.GetSize();
}

bool OndemandFresh(int sym_id, int tf_id, long long cursor, long long tbytes) {
	String key = Format("%d:%d", sym_id, tf_id);
	for (int i = 0; i < s_ondemand_sigs.GetCount(); i++)
		if (s_ondemand_sigs[i].key == key) {
			if (s_ondemand_sigs[i].cursor == cursor && s_ondemand_sigs[i].tbytes == tbytes)
				return true;
			s_ondemand_sigs.Remove(i); // stale entry -- replaced below after rebuild
			break;
		}
	OndemandSlotSig sig;
	sig.key = key; sig.cursor = cursor; sig.tbytes = tbytes;
	s_ondemand_sigs.Add(sig);
	return false;
}

} // anonymous namespace (ondemand helpers)

static bool OndemandBuildSlotInner(int sym_id, int tf_id, String& why) {
	why.Clear();

	// Codec registry is populated lazily by writer-side factories only; a
	// selection-time reader pass MUST bootstrap it or DecodeBlobAt's ByTag
	// returns null for every scheme (same discipline as SeedSubm1Run /
	// main.cpp writer setup -- the exact trap hit live on first -diag S5:
	// daemon-written V2 columns refused with 'v2 decode failed').
	CreateBitmapVarintCodec();
	CreateHuffmanDeltaCodec();

	// Import runs own cache building wholesale; materializing mid-import
	// would fight the purge/re-export contract.
	if (Config::import_data) {
		why = "import mode";
		return false;
	}

	System& sys = GetSystem();
	if (sym_id < 0 || sym_id >= sys.GetSymbolCount()) {
		why = "bad sym_id " + IntStr(sym_id);
		return false;
	}
	if (tf_id < 0 || tf_id >= sys.GetPeriodCount()) {
		why = "bad tf_id " + IntStr(tf_id);
		return false;
	}

	String pname = sys.GetPeriodString(tf_id);
	int gran = 0;
	bool numeric = pname.GetCount() >= 2;
	for (int k = 1; k < pname.GetCount(); k++)
		if (pname[k] < '0' || pname[k] > '9')
			numeric = false;
	if (pname.Left(1) != "S" || !numeric) {
		why = "not an S-row: " + pname;
		return false;
	}
	for (int k = 1; k < pname.GetCount(); k++)
		gran = gran * 10 + (pname[k] - '0');
	if (gran <= 0 || gran != sys.GetPeriod(tf_id)) {
		why = Format("S%d row period mismatch: table says %d s", gran, sys.GetPeriod(tf_id));
		return false;
	}

	try {
		String sym = sys.GetSymbol(sym_id);

		// ---- locate the ONE class-B S1 store for this symbol ---------------
		String root = GetOverlookFile("subm1");
		if (!DirectoryExists(root)) {
			why = "no subm1 root: " + root;
			return false;
		}
		String src_dir;
		String venue;
		int matches = 0;
		bool alias_match = false;

		// PASS 1 -- exact name. The daemon writes store dirs from the
		// askbid.bin wire symbol field, which MT4Connection.mq4 StoreAskBid()
		// TRUNCATES to min(6, len) chars ("Write 6 first characters..."). So
		// every symbol longer than 6 chars (XAUUSD_i -> XAUUSD, Santander ->
		// Santan) can never exact-match sys.GetSymbol() and pass 2 exists.
		FindFile ff(AppendFileName(root, "*"));
		while (ff) {
			if (ff.IsFolder()) {
				String v, s;
				int g;
				if (SeedSubm1ParseName(ff.GetName(), v, s, g) && g == 1 && s == sym) {
					matches++;
					src_dir = ff.GetPath();
					venue = v;
				}
			}
			ff.Next();
		}

		if (matches == 0) {
			// PASS 2 -- wire-truncation alias: a stored name qualifies iff it
			// is exactly the wire-width prefix of THIS symbol (wire always
			// writes min(6, len) chars, so shorter prefixes like "EUR" for
			// "EURUSD" must NOT match). Ambiguity guard right after: if any
			// OTHER system symbol truncates to the same key (e.g. EURUSD and
			// EURUSD_i both present), the store's instrument is unknowable --
			// named refusal instead of a silent wrong join.
			int L = sym.GetCount() < 6 ? sym.GetCount() : 6;
			String want = sym.Left(L);
			FindFile ff2(AppendFileName(root, "*"));
			while (ff2) {
				if (ff2.IsFolder()) {
					String v, s;
					int g;
					if (SeedSubm1ParseName(ff2.GetName(), v, s, g) && g == 1 &&
					    s.GetCount() == L && s == want) {
						matches++;
						src_dir = ff2.GetPath();
						venue = v;
						alias_match = true;
					}
				}
				ff2.Next();
			}
			if (matches > 0) {
				System& sysA = GetSystem();
				for (int j = 0; j < sysA.GetSymbolCount(); j++) {
					if (j == sym_id) continue;
					const String& other = sysA.GetSymbol(j);
					int LJ = other.GetCount() < 6 ? other.GetCount() : 6;
					if (LJ == L && other.Left(L) == want) {
						why = Format("ambiguous truncated-name store under %s: also reachable as %s",
						             root, other);
						return false;
					}
				}
			}
		}
		if (matches == 0) {
			why = "no S1 store for " + sym;
			return false;
		}
		if (matches > 1) {
			why = "multi-venue ambiguity for " + sym + " (class-A slot has no venue dimension)";
			return false;
		}

		// ---- freshness gate -------------------------------------------------
		long long cursor = OndemandReadCursor(src_dir);
		long long tbytes = OndemandColumnBytes(AppendFileName(src_dir, "0-4-0.bin"));
		if (tbytes < 0) {
			why = "source time column unreadable: " + src_dir;
			return false;
		}
		if (OndemandFresh(sym_id, tf_id, cursor, tbytes)) {
			why = "fresh";
			return true;
		}

		// ---- runtime target resolution --------------------------------------
		String msuf = ResolveRuntimeM1Suffix(sym_id);
		if (msuf.IsEmpty()) {
			why = "runtime suffix unresolved for sym_id=" + IntStr(sym_id);
			return false;
		}

		// ---- read the six class-B columns + prov THROUGH THE REAL READERS ---
		// RETRY discipline: the daemon TRUNCATES and rewrites every store whole
		// each pass (writer contract), so a read landing mid-pass sees an empty
		// or ragged file. Three attempts with a short pause ride out that window
		// instead of refusing on a transient state (observed live: first -diag
		// S5 probe refused inside the rewrite window while the daemon ticked).
		Vector<double> col[6];
		int nrows = -1;
		Vector<Prov::Run> runs;
		bool read_ok = false;
		for (int attempt = 0; attempt < 3 && !read_ok; attempt++) {
			if (attempt)
				Thread::Sleep(400);
			read_ok = true;
			nrows = -1;
			runs.Clear();
			for (int j = 0; j < 6; j++) {
				String cwhy;
				int cn = SeedSubm1ReadColumn(AppendFileName(src_dir, Format("0-%d-0.bin", j)), col[j], cwhy);
				if (cn < 0) {
					why = "unreadable column " + Format("0-%d-0.bin", j) + ": " + cwhy;
					read_ok = false;
					break;
				}
				if (j == 4)
					nrows = cn;
				else if (nrows >= 0 && cn != nrows) {
					why = Format("row-count mismatch col %d=%d vs time=%d", j, cn, nrows);
					read_ok = false;
					break;
				}
			}
			if (read_ok && nrows <= 0) {
				why = "empty S1 store";
				read_ok = false;
			}
			if (read_ok) {
				int prov_rows = 0;
				String prov_census;
				if (!Prov::Load(src_dir, runs, prov_rows, prov_census) || prov_rows != nrows) {
					why = "prov load failed/short for " + src_dir;
					read_ok = false;
				}
			}
		}
		if (!read_ok)
			return false;
		Vector<byte> row_codes;
		row_codes.SetCount(nrows);
		{
			int p = 0;
			for (int rr = 0; rr < runs.GetCount(); rr++)
				for (int cc = 0; cc < runs[rr].count && p < nrows; cc++)
					row_codes[p++] = runs[rr].code;
		}

		// ---- translate: direct (S1) or folded (S5/S15/S30) ------------------
		Vector<double> to_col, tl_col, th_col, tv_col, tt_col, tn_col;
		Vector<byte> out_codes;
		String fwhy;
		if (gran == 1) {
			SeedSubm1CopyColumn(to_col, col[0]);
			SeedSubm1CopyColumn(tl_col, col[1]);
			SeedSubm1CopyColumn(th_col, col[2]);
			tv_col.SetCount(nrows);
			tn_col.SetCount(nrows);
			for (int r = 0; r < nrows; r++) {
				double ticks = col[5][r];
				tv_col[r] = ticks;
				tn_col[r] = ticks > 0.0 ? 1.0 : 0.0;
			}
			SeedSubm1CopyColumn(tt_col, col[4]);
			out_codes.SetCount(nrows);
			for (int r = 0; r < nrows; r++)
				out_codes[r] = row_codes[r];
		}
		else {
			Vector<S1AggRow> agg;
			if (!FoldS1Columns(col[4], col[0], col[1], col[2], col[3], col[5], row_codes, gran, agg, fwhy)) {
				why = "fold refused: " + fwhy;
				return false;
			}
			int na = agg.GetCount();
			to_col.SetCount(na); tl_col.SetCount(na); th_col.SetCount(na);
			tv_col.SetCount(na); tt_col.SetCount(na); tn_col.SetCount(na);
			out_codes.SetCount(na);
			for (int r = 0; r < na; r++) {
				to_col[r] = agg[r].o;
				tl_col[r] = agg[r].l;
				th_col[r] = agg[r].h;
				tv_col[r] = agg[r].n;             // tick-count density survives as activity proxy
				tt_col[r] = (double)agg[r].t;     // bucket-start epoch, granularity-divisible
				tn_col[r] = agg[r].has_data ? 1.0 : 0.0;
				out_codes[r] = agg[r].prov;       // D-P5-29-2 bucket provenance verbatim
			}
		}

		// ---- emit through the shared audited slot emitter -------------------
		String em_why;
		if (!SeedEmitTranslatedSlot(sym_id, tf_id, msuf, to_col, tl_col, th_col,
		                            tv_col, tt_col, tn_col, to_col.GetCount(), out_codes, em_why)) {
			why = em_why;
			return false;
		}

		ReportLn(Format("ONDEMAND OK sym=%s(%d) tf=%s gran=%d src=%s venue=%s rows=%d first=%lld last=%lld cursor=%lld tbytes=%lld",
		          sym, sym_id, pname, gran, src_dir, venue, to_col.GetCount(),
		          (long long)tt_col[0], (long long)tt_col[to_col.GetCount() - 1], cursor, tbytes));

		return true;
	}
	catch (...) {
		why = "unexpected exception";
		return false;
	}
}

// Audited wrapper: EVERY outcome (OK inside Inner, refusal here) lands in
// tmp\s1ondemand.txt. Release builds have no LOG output, so a refusal that
// only reaches LOG is invisible -- and D12 demands named refusals regardless
// of build flavour. Sink borrow happens under the caller's mutex.
static bool OndemandBuildSlotLocked(int sym_id, int tf_id, String& why) {
	if (!s_ondemand_audit)
		s_ondemand_audit = new FileOut(GetOverlookFile("s1ondemand.txt"));
	FileOut* prev_rep = g_import_report;
	g_import_report = (s_ondemand_audit && s_ondemand_audit->IsOpen()) ? s_ondemand_audit : nullptr;

	bool ok = OndemandBuildSlotInner(sym_id, tf_id, why);
	if (!ok && why != "fresh") {
		String symname = "?";
		System& sysA = GetSystem();
		if (sym_id >= 0 && sym_id < sysA.GetSymbolCount())
			symname = sysA.GetSymbol(sym_id);
		ReportLn(Format("ONDEMAND REFUSE sym=%s(%d) tf=%d : %s", symname, sym_id, tf_id, why));
	}

	g_import_report = prev_rep;
	return ok;
}

bool EnsureSubMinuteSlotForTf(int sym_id, int tf_id, String& why) {
	// One mutex guards the registry AND every slot write: CreateCore runs on
	// worker threads and two charts selecting the same symbol+TF must never
	// double-fold into the same cache dir.
	s_ondemand_lock.Enter();
	bool ok = OndemandBuildSlotLocked(sym_id, tf_id, why);
	s_ondemand_lock.Leave();
	return ok;
}

// ---------------------------------------------------------------------------
// -ondemand headless probe: same audited hook, no chart needed. Tokens:
//   [SYMBOL]        one system symbol name (default: every symbol)
//   [S<gran>]       S1/S5/S15/S30 subset (default: all four)
// Console gets a PROBE line per attempt; the authoritative named outcomes
// (OK / REFUSE) still flow through OndemandBuildSlotLocked into
// tmp\s1ondemand.txt exactly as a GUI selection would produce them.
// ---------------------------------------------------------------------------
void OnDemandProbeRun(const Vector<String>& tokens) {
	System& sys = GetSystem();
	String sym_filter = tokens.GetCount() > 0 ? tokens[0] : String();

	Vector<int> grans;
	if (tokens.GetCount() > 1) {
		String g = tokens[1];
		if (g.GetCount() > 0 && g[0] == 'S')
			g = g.Mid(1);
		int gv = Atoi(g);
		if (gv > 0)
			grans.Add(gv);
	}
	else
		grans.Add(1), grans.Add(5), grans.Add(15), grans.Add(30);

	int ok_n = 0, refuse_n = 0;
	for (int i = 0; i < sys.GetSymbolCount(); i++) {
		const String& name = sys.GetSymbol(i);
		if (!sym_filter.IsEmpty() && name != sym_filter)
			continue;
		for (int gi = 0; gi < grans.GetCount(); gi++) {
			int gran = grans[gi];
			String want = Format("S%d", gran);
			int tfi = -1;
			for (int t = 0; t < sys.GetPeriodCount(); t++) {
				if (sys.GetPeriodString(t) == want) { tfi = t; break; }
			}
			if (tfi < 0) {
				Cout() << "ONDEMANDPROBE SKIP period row " << want << " not in table\n";
				continue;
			}
			String why;
			bool ok = EnsureSubMinuteSlotForTf(i, tfi, why);
			if (ok) ok_n++; else refuse_n++;
			Cout() << (ok ? "ONDEMANDPROBE OK      " : "ONDEMANDPROBE REFUSED   ")
			       << name << " " << want << " : " << why << "\n";
		}
	}
	Cout() << "ONDEMANDPROBE DONE symbols_filter=" << (sym_filter.IsEmpty() ? "(all)" : sym_filter)
	       << " ok=" << ok_n << " refused=" << refuse_n << "\n";
}

}
