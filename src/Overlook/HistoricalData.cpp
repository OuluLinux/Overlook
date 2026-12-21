#include "Overlook.h"
#include <plugin/zip/zip.h>
#include "Provenance.h"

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

void HistoricalDataImport::Import() {
	String data_dir = AppendFileName(GetCurrentDirectory(), "data");
	g_import_report = new FileOut(GetOverlookFile("import-report.txt"));
	ReportLn("IMPORT START data_dir=" + data_dir);

	int folders = 0, zips = 0;
	FindFile ff(AppendFileName(data_dir, "*"));
	while (ff) {
		if (ff.IsFolder()) {
			folders++;
			String sym_name = ff.GetName();
			String sym_dir = ff.GetPath();

			FindFile fzip(AppendFileName(sym_dir, "*.zip"));
			while (fzip) {
				zips++;
				ProcessZip(fzip.GetPath());
				fzip.Next();
			}
			ReportLn("FOLDER " + sym_name + ": processed so far zips=" + IntStr(zips));
		}
		ff.Next();
	}
	ReportLn("IMPORT SCAN DONE folders=" + IntStr(folders) + " zips=" + IntStr(zips)
	         + " pairs_parsed=" + IntStr(all_data.GetCount()));

	BuildMasterTimeline();
	ExportToCache();

	ReportLn("IMPORT FINISHED");
	if (g_import_report && g_import_report->IsOpen())
		g_import_report->Close();
	delete g_import_report;
	g_import_report = nullptr;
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
			// Extract AUDCAD — the pair sits between the 2nd and 3rd underscores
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
			
			SymbolData* sd = nullptr;
			for (int i = 0; i < all_data.GetCount(); i++) {
				if (all_data[i].name == sym) {
					sd = &all_data[i];
					break;
				}
			}
			if (!sd) {
				sd = &all_data.Add();
				sd->name = sym;
			}
			int ticks_before = sd->ticks.GetCount();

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

				Tick& t = sd->ticks.Add();
				t.t = tt;
				t.o = o;
				t.h = h;
				t.l = l;
				t.c = c;
				t.v = v;
			}
			ReportLn("  CSV " + filename + " -> " + sym + " ticks+="
			         + IntStr(sd->ticks.GetCount() - ticks_before)
			         + " total=" + IntStr(sd->ticks.GetCount()));
		}
		unzip.Skip();
	}
}

void HistoricalDataImport::BuildMasterTimeline() {
	Index<Time> timeline;
	for (const auto& sd : all_data) {
		for (const auto& tick : sd.ticks) {
			timeline.FindAdd(tick.t);
		}
	}
	
	Vector<Time> sorted_timeline = timeline.PickKeys();
	Sort(sorted_timeline);
	
	master_timeline.Clear();
	for (const auto& t : sorted_timeline) {
		master_timeline.Add(t);
	}
	ReportLn("TIMELINE BUILT entries=" + IntStr(master_timeline.GetCount()));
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

struct AggBarByTime {
	bool operator()(const AggBar& a, const AggBar& b) const {return a.t < b.t;}
};

// Calendar periods this exporter knows how to floor. Sub-day timeframes must
// divide the day evenly (all standard broker TFs do: 5/15/30/60/120/240/720).
bool PeriodSupported(int mins) {
	if (mins <= 0) return false;
	if (mins < 1440) return 1440 % mins == 0;
	return mins == 1440 || mins == 10080 || mins == 43200;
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

Vector<AggBar> AggregateBars(const Vector<HistoricalDataImport::Tick>& ticks, int mins) {
	Vector<AggBar> runs;
	Time cur_key;
	bool bucket_open = false;
	for (int i = 0; i < ticks.GetCount(); i++) {
		const HistoricalDataImport::Tick& tk = ticks[i];
		Time bs;
		if (!FloorBucket(tk.t, mins, bs)) continue; // pre-validated by PeriodSupported
		if (bucket_open && bs == cur_key) {
			FoldTickIntoBar(runs.Top(), tk);
		}
		else {
			runs.Add();
			AggBar& b = runs.Top();
			b = AggBar();
			b.t = bs;
			b.ot = b.ct = tk.t;
			b.o = tk.o; b.h = tk.h; b.l = tk.l; b.c = tk.c;
			b.v = tk.v;
			cur_key = bs;
			bucket_open = true;
		}
	}

	Sort(runs, AggBarByTime());

	Vector<AggBar> out;
	for (int i = 0; i < runs.GetCount(); i++) {
		if (out.GetCount() && out.Top().t == runs[i].t)
			FoldBarIntoBar(out.Top(), runs[i]);
		else {
			out.Add();
			out.Top() = runs[i];
		}
	}
	return out;
}

} // anonymous namespace

void HistoricalDataImport::ExportToCache() {
	System& sys = GetSystem();
	int mapped = 0, skipped = 0;
	ReportLn("EXPORT START pairs=" + IntStr(all_data.GetCount()));

	try {
	Vector<int> sym_ids(all_data.GetCount());
	for (int k = 0; k < sym_ids.GetCount(); k++)
		sym_ids[k] = -1;

	for (int i = 0; i < all_data.GetCount(); i++) {
		const SymbolData& sd = all_data[i];
		ReportLn(sd.name + " ticks=" + IntStr(sd.ticks.GetCount()));
		int sym_id = MapPairToSymbol(sd.name);
		if (sym_id == -1) {
			Cout() << "Import: " << sd.name << " has no counterpart on the server, skipping\n";
			ReportLn("  SKIPPED: no server counterpart");
			skipped++;
			continue;
		}
		mapped++;
		sym_ids[i] = sym_id;

		// Create a DataBridge core for this symbol at M1 (tf=0)
		ReportLn("  calling CreateSingle(sym_id=" + IntStr(sym_id) + ")");
		Core* db = sys.CreateSingle(0, sym_id, 0);
		if (!db) {
			ReportLn("  FAILED: CreateSingle returned null for sym_id=" + IntStr(sym_id));
			continue;
		}
		ReportLn("  core created: sym_id=" + IntStr(sym_id));
		
		Output& out = db->GetOutput(0);
		Buffer& open_buf = out.buffers[0];
		Buffer& low_buf  = out.buffers[1];
		Buffer& high_buf = out.buffers[2];
		Buffer& vol_buf  = out.buffers[3];
		Buffer& time_buf = out.buffers[4];
		Buffer& new_buf  = out.buffers[5];
		
		open_buf.SetCount(master_timeline.GetCount());
		low_buf.SetCount(master_timeline.GetCount());
		high_buf.SetCount(master_timeline.GetCount());
		vol_buf.SetCount(master_timeline.GetCount());
		time_buf.SetCount(master_timeline.GetCount());
		new_buf.SetCount(master_timeline.GetCount());
		
		int tick_idx = 0;
		double last_o = 0, last_l = 0, last_h = 0, last_v = 0;
		bool first = true;

		// Provenance sidecar (P2): every row gets its origin code as it is
		// filled. Exact-match ticks are IMPORT_REAL_M1; everything else in
		// this pass -- the pre-first-tick prefix, minute gaps inside coverage,
		// and the post-last-tick carry tail -- is EMPTY by definition (no real
		// data lives in that slot). prov.bin lands next to core.bin so merge
		// passes never have to guess which rows they may overwrite.
		Prov::Writer pw;

		for (int j = 0; j < master_timeline.GetCount(); j++) {
			Time t = master_timeline[j];
			bool is_new = false;

			// Sweep-consume instead of strict equality marching: histdata CSVs
			// occasionally carry a spliced duplicate/out-of-order minute block
			// (one bad row on 2019-10-27 desynced the old pointer march and
			// silently dropped ~1.78M ticks, forward-filling 2.3M bars with a
			// stale clone). Every tick with time <= t updates the carried
			// values -- an exact match additionally flags the bar as real.
			// Since the master timeline is the union of all ticks and sorted,
			// this consumes the full tick stream regardless of local ordering
			// glitches; duplicates resolve last-one-wins.
			while (tick_idx < sd.ticks.GetCount() && sd.ticks[tick_idx].t <= t) {
				const Tick& tick = sd.ticks[tick_idx++];
				last_o = tick.o;
				last_l = tick.l;
				last_h = tick.h;
				last_v = tick.v;
				if (tick.t == t)
					is_new = true;
			}
			if (is_new)
				first = false;
			
			if (first) {
				// Search forward for the first available data
				if (tick_idx < sd.ticks.GetCount()) {
					const Tick& tick = sd.ticks[tick_idx];
					last_o = tick.o;
					last_l = tick.l;
					last_h = tick.h;
					last_v = 0; // volume is 0 until actual data
				}
			}
			
			open_buf.Set(j, last_o);
			low_buf.Set(j, last_l);
			high_buf.Set(j, last_h);
			vol_buf.Set(j, last_v);
			time_buf.Set(j, t.Get() - Time(1970, 1, 1).Get());
			new_buf.Set(j, is_new ? 1.0 : 0.0);
			pw.Add(is_new ? PROV_IMPORT_REAL_M1 : PROV_EMPTY);

			if (j % 2000000 == 0)
				ReportLn("  filling " + sd.name + " row " + IntStr(j) + "/" + IntStr(master_timeline.GetCount()));
		}

		// Audit: the master timeline is the union of every symbol's ticks, so a
		// healthy sweep must have consumed the entire tick stream by the final
		// row. A shortfall means residual ordering damage -- surface it loudly
		// instead of silently forward-filling a frozen tail again.
		if (tick_idx != sd.ticks.GetCount())
			ReportLn("  WARNING " + sd.name + ": tick-march consumed " + IntStr(tick_idx)
			         + "/" + IntStr(sd.ticks.GetCount()) + " -- source rows out of coverage!");
		else
			ReportLn("  tick-march OK " + sd.name + ": " + IntStr(tick_idx) + "/" + IntStr(sd.ticks.GetCount()) + " consumed");

		// The fill above re-sized the buffers to the master timeline directly;
		// keep the stored bar accounting truthful (a stale faster-TF count from
		// the input-driven Refresh would be serialized into core.bin and later
		// mislead every GetBars() consumer).
		db->SetBarAccounting(master_timeline.GetCount());
		ReportLn("  storing cache " + sd.name + "...");
		db->StoreCache();

		// Provenance sidecar: writer rows must equal the stored buffer length
		// (any drift means the fill loop and SetCount disagreed -- refuse to
		// store a misaligned prov.bin), then round-trip Load it back so a
		// corrupt write shows up in the report immediately, not in P3.
		String cdir = db->GetCacheDirectory();
		if (pw.Rows() != master_timeline.GetCount()) {
			ReportLn("  PROV WARNING " + sd.name + ": writer rows=" + IntStr(pw.Rows())
			         + " != timeline rows=" + IntStr(master_timeline.GetCount())
			         + " -- prov.bin NOT stored");
		}
		else if (!pw.Save(cdir)) {
			ReportLn("  PROV WARNING " + sd.name + ": prov.bin save failed in " + cdir);
		}
		else {
			Vector<Prov::Run> rt;
			int rt_rows = 0;
			String rt_census;
			ReportLn("  PROV " + sd.name + " tf=M1 rows=" + IntStr(pw.Rows())
			         + " runs=" + IntStr(pw.Runs().GetCount()) + " " + pw.Census()
			         + (Prov::Load(cdir, rt, rt_rows, rt_census) && rt_rows == pw.Rows()
			            ? " | reload OK" : " | RELOAD FAILED"));
		}

		ReportLn("  CACHE STORED " + sd.name + " sym_id=" + IntStr(sym_id)
		         + " rows=" + IntStr(master_timeline.GetCount()));
	}

	// -----------------------------------------------------------------------
	// Higher timeframes: derive every broker period > M1 from the same ticks.
	// Each TF gets its own hole-free master grid (union of bucket starts over
	// all symbols, sorted) so symbols stay index-synced at that timeframe --
	// the synced-timeline property extended above M1. Fill reuses the
	// sweep-consume march + completion audit proven by the M1 path.
	// -----------------------------------------------------------------------
	{
		String period_dump;
		for (int i = 0; i < sys.GetPeriodCount(); i++)
			period_dump += IntStr(i) + "=" + sys.GetPeriodString(i)
			             + "(" + IntStr(sys.GetPeriod(i)) + "m) ";
		ReportLn("PERIOD TABLE " + period_dump);

		for (int tfi = 0; tfi < sys.GetPeriodCount(); tfi++) {
			int mins = sys.GetPeriod(tfi);
			if (mins <= 1) continue; // M1 exported tick-level above
			if (!PeriodSupported(mins)) {
				ReportLn("TF[" + IntStr(tfi) + "] " + sys.GetPeriodString(tfi)
				         + " (" + IntStr(mins) + "m): unsupported bucket size -- skipped");
				continue;
			}

			Index<Time> grid;
			Vector<Vector<AggBar> > bars_per_sym(all_data.GetCount());
			for (int i = 0; i < all_data.GetCount(); i++) {
				if (sym_ids[i] == -1) continue;
				bars_per_sym[i] = AggregateBars(all_data[i].ticks, mins);
				for (int b = 0; b < bars_per_sym[i].GetCount(); b++)
					grid.FindAdd(bars_per_sym[i][b].t);
			}
			Vector<Time> grid_sorted = grid.PickKeys();
			Sort(grid_sorted);
			ReportLn("TF EXPORT [" + IntStr(tfi) + "] " + sys.GetPeriodString(tfi)
			         + " bucket=" + IntStr(mins) + "m grid=" + IntStr(grid_sorted.GetCount()));

			for (int i = 0; i < all_data.GetCount(); i++) {
				if (sym_ids[i] == -1) continue;
				const SymbolData& sd = all_data[i];
				const Vector<AggBar>& bars = bars_per_sym[i];

				Core* db = sys.CreateSingle(0, sym_ids[i], tfi);
				if (!db) {
					ReportLn("  FAILED CreateSingle sym_id=" + IntStr(sym_ids[i])
					         + " tf=" + IntStr(tfi));
					continue;
				}

				Output& out = db->GetOutput(0);
				Buffer& open_buf = out.buffers[0];
				Buffer& low_buf  = out.buffers[1];
				Buffer& high_buf = out.buffers[2];
				Buffer& vol_buf  = out.buffers[3];
				Buffer& time_buf = out.buffers[4];
				Buffer& new_buf  = out.buffers[5];

				int n = grid_sorted.GetCount();
				open_buf.SetCount(n);
				low_buf.SetCount(n);
				high_buf.SetCount(n);
				vol_buf.SetCount(n);
				time_buf.SetCount(n);
				new_buf.SetCount(n);

				int bi = 0;
				double last_o = 0, last_l = 0, last_h = 0, last_v = 0;
				bool first = true;

				// Provenance (P2): buckets built purely from imported histdata
				// M1 ticks are AGG_FROM_REAL_M1; grid slots without an exact
				// bucket are EMPTY. The AGG_FROM_REAL_M1 label stays valid only
				// while this exporter's sole M1 source is the import -- once P3
				// merges server .hst / staircase-synth rows into M1, affected
				// buckets must be reclassified AGG_MIXED from the M1 sidecar.
				Prov::Writer tpw;
				for (int j = 0; j < n; j++) {
					Time g = grid_sorted[j];
					bool is_new = false;
					while (bi < bars.GetCount() && bars[bi].t <= g) {
						const AggBar& bar = bars[bi++];
						last_o = bar.o;
						last_l = bar.l;
						last_h = bar.h;
						last_v = bar.v;
						if (bar.t == g)
							is_new = true;
					}
					if (is_new)
						first = false;
					if (first && bi < bars.GetCount()) {
						const AggBar& bar = bars[bi];
						last_o = bar.o;
						last_l = bar.l;
						last_h = bar.h;
						last_v = 0;
					}
					open_buf.Set(j, last_o);
					low_buf.Set(j, last_l);
					high_buf.Set(j, last_h);
					vol_buf.Set(j, last_v);
					time_buf.Set(j, g.Get() - Time(1970, 1, 1).Get());
					new_buf.Set(j, is_new ? 1.0 : 0.0);
					tpw.Add(is_new ? PROV_AGG_FROM_REAL_M1 : PROV_EMPTY);
				}

				if (bi != bars.GetCount())
					ReportLn("  WARNING " + sd.name + " tf=" + IntStr(tfi)
					         + ": bucket-march consumed " + IntStr(bi)
					         + "/" + IntStr(bars.GetCount()) + " -- grid beyond data coverage!");
				else
					ReportLn("  bucket-march OK " + sd.name + " tf=" + IntStr(tfi) + ": "
					         + IntStr(bi) + "/" + IntStr(bars.GetCount()) + " consumed");

				// Same truthfulness rule as the M1 phase: buffers were reset to
				// this TF's grid (n), so the header must not carry the stale
				// faster-TF count stamped by the pre-fill Refresh stretch.
				db->SetBarAccounting(n);
				db->StoreCache();

				// Same sidecar discipline as M1: row-count guard + reload audit.
				String cdir = db->GetCacheDirectory();
				if (tpw.Rows() != n) {
					ReportLn("  PROV WARNING " + sd.name + " tf=" + IntStr(tfi)
					         + ": writer rows=" + IntStr(tpw.Rows()) + " != grid rows="
					         + IntStr(n) + " -- prov.bin NOT stored");
				}
				else if (!tpw.Save(cdir)) {
					ReportLn("  PROV WARNING " + sd.name + " tf=" + IntStr(tfi)
					         + ": prov.bin save failed in " + cdir);
				}
				else {
					Vector<Prov::Run> rt;
					int rt_rows = 0;
					String rt_census;
					ReportLn("  PROV " + sd.name + " tf=" + sys.GetPeriodString(tfi)
					         + " rows=" + IntStr(tpw.Rows()) + " runs=" + IntStr(tpw.Runs().GetCount())
					         + " " + tpw.Census()
					         + (Prov::Load(cdir, rt, rt_rows, rt_census) && rt_rows == tpw.Rows()
					            ? " | reload OK" : " | RELOAD FAILED"));
				}

				ReportLn("  TF CACHE STORED " + sd.name + " tf=" + IntStr(tfi)
				         + " (" + sys.GetPeriodString(tfi) + ") sym_id=" + IntStr(sym_ids[i])
				         + " rows=" + IntStr(n));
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
	         + " symbols_in_zip=" + IntStr(all_data.GetCount()));
}

// ---------------------------------------------------------------------------
// HistDataDownloader — free M1 bar data from histdata.com
//
// Replaces the deprecated script/download_data.py + gdown + Google Drive flow
// (hard rule: no Python in this project anymore). Protocol verified live on
// 2026-12-20:
//
//   1. GET https://www.histdata.com/download-free-forex-historical-data/
//          ?/metatrader/1-minute-bar-quotes/<SYM>[/<YEAR>]
//      The per-year page embeds a hidden <form id="file_down" action="/get.php">
//      whose fields are: tk (per-page token), date, datemonth, platform=MT,
//      timeframe=M1, fxpair. The tk is scoped to that exact page — it must be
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

// Case conversion goes through WString — U++'s safe Unicode path. Per-byte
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
		LOG("HistData: page fetch failed " << url << " : " << h.GetErrorDesc());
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
		// The href continues as <pair>/<year>[/<month>]> — take the first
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

		// Step 2: POST the fields back to get.php. Referer is mandatory —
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
	int saved = 0, skipped = 0, unavailable = 0, failed = 0;

	for (int i = 0; i < syms.GetCount(); i++) {
		const String& sym = syms[i];
		Cout() << "HistData: " << sym << " -- listing available years...\n";
		Vector<int> years = ListYears(sym);
		if (years.IsEmpty()) {
			Cout() << "HistData: " << sym << " -- no year list found, skipping\n";
			continue;
		}

		for (int j = 0; j < years.GetCount(); j++) {
			// Politeness pause only between years that actually hit the network
			// for a zip; skips and server-side absences are cheap by comparison.
			switch (DownloadYear(sym, years[j])) {
			case HIST_DL_SAVED:
				saved++;
				Sleep(DOWNLOAD_DELAY_MS + Random(1500));
				break;
			case HIST_DL_SKIPPED:
				skipped++;
				break;
			case HIST_DL_UNAVAILABLE:
				unavailable++; // histdata.com simply does not offer this year
				break;
			case HIST_DL_FAILED:
				failed++;      // real transport/rejection problem -- worth a re-run
				Sleep(DOWNLOAD_RETRY_MS[2]);
				break;
			}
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
	return Format("%04d-%02d-%02dT%02d:%02dZ", tt.year, tt.month, tt.day, tt.hour, tt.minute);
}

bool Parse(const String& path, Vector<HstBar>& out, String& info) {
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

}
