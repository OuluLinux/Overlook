#include "Overlook.h"      // required FIRST: establishes Upp/UPP namespaces before other headers pull Draw/iml_header.h
#include <OverlookCore/VenueRegistry.h>
#include <OverlookCore/CodecSPI.h>
#include <OverlookCore/L1WindowCache.h>   // storage-v2 P4: -l1bench headless verification
#include <OverlookCore/CacheV2.h>         // storage-v2 P3 #23: -v2rt round-trip verification
#include <OverlookCore/SubM1Store.h>      // storage-v2 P5 #27: -subm1bench class-B store verification
#include <OverlookCore/SubM1Rec.h>        // storage-v2 P5 #28: -s1rec recorder fold/persist
#include <OverlookCore/ScratchStore.h>    // storage-v2 P6 #30/#31: -winpolicy / -scratchbench verification
#include <OverlookCore/IndCache.h>        // storage-v2 P7 #32: -indcache validity-semantics verification
#include "OrderRouter.h"     // storage-v2 P8 #33: -orderroute routing-policy verification
#include "ViewBoundary.h"    // storage-v2 P9 #34: -viewbound rendering-boundary contract verification
#include <OverlookCore/MergeReceipt.h>    // task #24: -mergereceipt structured-receipt builder goldens
#include "PluginReg.h"       // task #35: external-plugin INITBLOCK registration seam
#include "OverlookEntry.h"   // task #35: declares StartOverlook + OVERLOOK_MAIN for embedders

#ifdef PLATFORM_WIN32
#include <windows.h>       // For GetTickCount, GetLocalTime, wsprintfA (Win32 timing + timestamp)
#endif

using namespace Overlook;

#define IMAGECLASS OverlookImg
#define IMAGEFILE <Overlook/Overlook.iml>
#include <Draw/iml_source.h>

// Config ini definitions moved to the core pkg (src/OverlookCore/Config.cpp)
// so console binaries link them without dragging this GUI TU along.



static String ResolveHstDir(const String& arg); // defined below; used by the CLI merge phase

struct LoaderWindow : public TopWindow {
	typedef LoaderWindow CLASSNAME;
	ImageCtrl img;
	// NOTE: qualified -- Overlook::Label (Common.h signal-label struct) shadows
	// the CtrlLib Label control under `using namespace Overlook`.
	Upp::ProgressIndicator bar;
	Upp::Label lbl;
	bool fail = false, finished = false;

	// CLI staging flags: when cli_stages is set the loader thread continues
	// past System::Init into the batch phases (download / -import / -merge)
	// WHILE this window stays visible, so the progress bar and label reflect
	// real work instead of vanishing before the import starts. The phase
	// inputs mirror main()'s locals; copied in before Start().
	bool cli_stages = false;
	String dl_filter;      // -dlsymbol subset for the histdata.com downloader
	bool do_merge = false; // -merge phase selector
	String merge_dir;      // -merge [<dir>] override
	int merge_sym = -1;    // -mergesym <id> restriction
	bool cli_done = false; // set by the worker when the CLI phases completed

	LoaderWindow() {
		FrameLess();
		SetRect(0,0,640,400);
		Title("Overlook Loader");
		Icon(OverlookImg::icon());
		img.SetImage(OverlookImg::overlook());
		bar.Set(0, 100);
		lbl.SetText("Starting...");
		lbl.SetAlign(ALIGN_CENTER);
		// Layout (Seppo 2026-12-23): image fills the upper area; status label
		// centered directly above a FULL-WIDTH progress bar flush at the bottom.
		Add(img.VSizePos(0, 46).HSizePos());
		Add(lbl.BottomPos(22, 22).HSizePos());
		Add(bar.BottomPos(2, 18).HSizePos());
	}

	void ApplyStatus(int done, int total, const String& text) {
		if (total > 0)
			bar.Set(Clamp(done, 0, total), total);
		lbl.SetText(text);
	}

	void Start() {
		Thread::Start([=] {

			if (Config::wait_mt4) {
				MetaTrader& mt = GetMetaTrader();
				while (true) {
					try {
						if (!mt.Init(Config::arg_addr, Config::arg_port))
							break;
					}
					catch (...) {
						Sleep(1000);
					}
				}
			}

			try {
				GetSystem().Init();
			}
			catch (::Overlook::UserExc e) {
				PromptOK(e);
				fail = true;
			}
			catch (Exc e) {
				PromptOK(e);
				fail = true;
			}
			catch (...) {
				PromptOK("Unknown error");
				fail = true;
			}

			if (!fail && cli_stages) {
				try {
					if (Config::import_data) {
						// -internetdata 1 refreshes data/<SYMBOL>/*.zip from
						// histdata.com before the import consumes them
						// (resume-safe: existing zips skip).
						if (Config::use_internet_m1_data) {
							HistDataDownloader dl;
							dl.SetFilter(dl_filter);
							dl.DownloadAll();
						}
						HistoricalDataImport hdi;
						hdi.Import();
						// Explicit subsystem shutdown, same as the old main-thread
						// batch path: returning from GUI_APP_MAIN without Deinit
						// leaves System's job threads running and the process hangs
						// in at-exit thread joins.
						GetSystem().Deinit();
						Thread::ShutdownThreads();
						// Forced exit instead of `return`: the post-main teardown
						// zone stalls indefinitely at full scale while every byte
						// is already persisted (2026-12-21 exit-hang debugging;
						// root cause stays open). Letting the OS reclaim the
						// process skips teardown this batch run does not need.
						ExitProcess(0);
					}
					if (do_merge) {
						// Phase P3: overlay MT4 terminal .hst M1 history onto the
						// imported caches (histdata > server > staircase precedence,
						// prov restamped, touched aggregate TFs rebuilt with
						// AGG_MIXED reclassification). Completion signal is
						// MERGE FINISH in tmp\merge-report.txt.
						HistoricalDataImport hdi;
						hdi.MergeServerHistory(ResolveHstDir(merge_dir), merge_sym);
						GetSystem().Deinit();
						Thread::ShutdownThreads();
					}
					else if (Config::use_internet_m1_data) {
						// Download-only mode: -internetdata 1 without -import just
						// fetches zips.
						HistDataDownloader dl;
						dl.SetFilter(dl_filter);
						dl.DownloadAll();
						GetSystem().Deinit();
						Thread::ShutdownThreads();
					}
					cli_done = true;
				}
				catch (::Overlook::UserExc e) {
					PromptOK(e);
					fail = true;
				}
				catch (Exc e) {
					PromptOK(e);
					fail = true;
				}
				catch (...) {
					PromptOK("Unknown error");
					fail = true;
				}
			}

			finished = true;
			PostCallback(THISBACK(Close0));
		});
	}

	void Close0() {Close();}
};

// Bridge between headless pipeline code (HistoricalData.cpp download/export
// loops) and the loader window: registered by main() while the loader lives;
// null otherwise, making every call a cheap no-op (headless harness modes
// never register a window). Calls arrive from worker/import threads; Ctrl's
// Execute marshals the update onto the UI thread.
static LoaderWindow *g_loader_window = nullptr;

void LoaderProgress(int done, int total, const String& text) {
	LoaderWindow* w = g_loader_window;
	if (!w)
		return;
	// Values captured by value (incl. the String copy) -- the queued callback
	// runs on the UI thread while Run()'s event loop pumps it.
	w->PostCallback([=] { w->ApplyStatus(done, total, text); });
}

void GenerateNets() {
	for(int i = 0; i < 10; i++) {
		String s;
		s << "AddNet(\"Net" << IntStr(i) << "\")";
		for(int j = 0; j < CommonSpreads().GetCount(); j++) {
			bool b = Random(2);
			s << ".Set(\"" << CommonSpreads().GetKey(j) << "\" + postfix, " << (b ? "-1" : "+1") << ")";
		}
		s << ";";

		LOG(s);
	}
}

// TEMP(diag): case-insensitive ASCII upper for symbol/period name matching
static String DiagUpper(String s) {
	String r;
	for (int i = 0; i < s.GetCount(); i++) {
		char ch = s[i];
		if (ch >= 'a' && ch <= 'z')
			ch = (char)(ch - 32);
		r << ch;
	}
	return r;
}

// TEMP(diag): strict integer parse (ScanInt overloads don't take String+default here)
static bool DiagIsInt(const String& s, int& out) {
	if (s.IsEmpty())
		return false;
	int i = (s[0] == '-' || s[0] == '+') ? 1 : 0;
	if (i >= s.GetCount())
		return false;
	int64 v = 0;
	for (; i < s.GetCount(); i++) {
		if (s[i] < '0' || s[i] > '9')
			return false;
		v = v * 10 + (s[i] - '0');
	}
	if (s[0] == '-')
		v = -v;
	out = (int)v;
	return true;
}

// TEMP(diag): headless chart-render diagnostic -- spec "SYMBOL,TF,OUTPUT_FILE".
// SYMBOL/TF accept broker names or numeric ids (period names like M5/H1 also
// work). Builds the same factory-0 core chain the GUI charts use, with
// Process(ci, false, false) so caches are loaded but NEVER re-stored (a
// failed load must not overwrite good cache files with shell state). Then
// paints one candlestick pane through the real GraphCtrl::Paint path into an
// off-screen 1920x1080 virtual window and writes load facts plus every
// painted candle's body rect(x,y,w,h) to OUTPUT_FILE. Caller exits after.
static void ChartDiagRun(const String& spec) {
	Vector<String> parts = Split(spec, ',');
	if (parts.GetCount() != 3) {
		ReleaseLog("DIAG bad spec (want SYM,TF,FILE): " + spec);
		return;
	}
	String sym_s = parts[0];
	String tf_s  = parts[1];
	String out   = parts[2];

	::Overlook::System& sys = GetSystem();

	int sym = -1;
	if (!DiagIsInt(sym_s, sym) || sym < 0 || sym >= sys.GetSymbolCount()) {
		sym = -1;
		String want = DiagUpper(sym_s);
		for (int i = 0; i < sys.GetSymbolCount(); i++) {
			if (DiagUpper(sys.GetSymbol(i)) == want) {
				sym = i;
				break;
			}
		}
	}
	int tf = -1;
	if (!DiagIsInt(tf_s, tf) || tf < 0 || tf >= sys.GetPeriodCount()) {
		tf = -1;
		String want = DiagUpper(tf_s);
		for (int t = 0; t < sys.GetPeriodCount(); t++) {
			if (DiagUpper(sys.GetPeriodString(t)) == want) {
				tf = t;
				break;
			}
		}
	}

	FileOut fo(out);
	if (!fo.IsOpen()) {
		ReleaseLog("DIAG cannot open output file: " + out);
		return;
	}
	if (sym < 0 || tf < 0) {
		fo << "# DIAG FAILURE unresolved sym='" << sym_s << "' (id=" << sym << ") tf='" << tf_s << "' (id=" << tf << ")" << "\n";
		fo.Close();
		ReleaseLog("DIAG unresolved spec: " + spec);
		return;
	}

	fo << "# Overlook chart diag" << "\n";
	fo << "# requested sym=" << sym_s << "(" << sym << ") tf=" << tf_s << "(" << tf << ") virtual window 1920x1080" << "\n";

	// Same core chain the GUI charts build, but without re-storing caches
	::Overlook::Core* top = sys.CreateSingle(0, sym, tf, false);
	if (!top) {
		fo << "# DIAG FAILURE CreateSingle returned null" << "\n";
		fo.Close();
		return;
	}
	fo << "# core factory=" << top->GetFactory() << " sym=" << top->GetSymbol() << " tf=" << top->GetTimeframe()
	   << " bars=" << top->GetBars() << " outputs=" << top->GetOutputCount() << " buffers=" << top->GetBufferCount() << "\n";

	int bufs = top->GetBufferCount();
	for (int j = 0; j < bufs; j++) {
		int n = top->GetBuffer(j).GetCount();
		fo << "buf " << j << " count=" << n
		   << " first=" << (n > 0 ? top->GetBufferValue(j, 0) : 0.0)
		   << " last=" << (n > 0 ? top->GetBufferValue(j, n - 1) : 0.0) << "\n";
	}
	if (bufs >= 3 && top->GetBuffer(0).GetCount() > 0) {
		int n = top->GetBuffer(0).GetCount();
		fo << "# latest bar idx=" << n - 1 << " open=" << top->GetBufferValue(0, n - 1)
		   << " low=" << top->GetBufferValue(1, n - 1) << " high=" << top->GetBufferValue(2, n - 1) << "\n";
	}

	DataBridge* db = dynamic_cast<DataBridge*>(top);
	fo << "# databridge=" << (db ? "yes" : "NO") << " point=" << (db ? db->GetPoint() : 0.0) << "\n";

	Chart chart;
	chart.DiagSetSymbolTf(sym, tf);
	GraphCtrl& g = chart.AddGraph(Ptr<CoreIO>(db ? (CoreIO*)db : top));

	const int W = 1920, H = 1080;
	g.SetRect(Rect(0, 0, W, H));
	ImageDraw img(Size(W, H));
	g_diag_candle_rects.Clear();
	g_diag_thin_skipped = 0;
	g_diag_window_lo = DBL_MAX;
	g_diag_window_hi = -DBL_MAX;
	g_diag_capture = true;
	g.Paint(img);
	g_diag_capture = false;

	fo << "# paint screen_count=" << g.DbgScreenCount() << " shift=" << g.DbgShift()
	   << " hi=" << g.DbgHi() << " lo=" << g.DbgLo()
	   << " thins_skipped=" << g_diag_thin_skipped
	   << " win_lo=" << g_diag_window_lo << " win_hi=" << g_diag_window_hi << "\n";
	fo << "# rects=" << g_diag_candle_rects.GetCount() << "\n";
	for (int i = 0; i < g_diag_candle_rects.GetCount(); i++) {
		const Rect& rc = g_diag_candle_rects[i];
		fo << "rect i=" << i << " x=" << rc.left << " y=" << rc.top
		   << " w=" << rc.GetWidth() << " h=" << rc.GetHeight() << "\n";
	}

	// Full-buffer occupancy + candle-shape census (S1 sparse-render question,
	// Seppo 2026-12-24): thin proxy identical to GraphThinRow -- vol-slot<=0
	// AND low==0 AND high==0. Reports occupied/thin counts, empty-run length
	// histogram, and how often occupied candles are flat-topped (high==open)
	// vs wicky, so "every-Nth candle + deep lower wick" claims get numbers.
	{
		int nn = top->GetBuffer(4).GetCount();   // time column defines rows
		int occ = 0, thin = 0;
		int max_run = 0, run_at = -1, cur_run = 0;
		int h1=0, h2=0, h3=0, h4=0, h5=0, hbig=0;  // gap-length buckets 1,2,3,5,10,>=60ish
		int flat_top = 0, hi_gt_open = 0, lo_lt_open = 0, wdy_low = 0;
		double sum_dlo = 0, sum_dhi = 0;
		for (int j = 0; j < nn; j++) {
			double v0 = top->GetBufferValue(0, j);
			double v1 = top->GetBufferValue(1, j);
			double v2 = top->GetBufferValue(2, j);
			double v3 = top->GetBufferValue(3, j);
			bool t = (v3 <= 0.0 && v1 == 0.0 && v2 == 0.0);
			if (t) {
				thin++;
				cur_run++;
				if (cur_run > max_run) { max_run = cur_run; run_at = j - cur_run + 1; }
			}
			else {
				occ++;
				if (cur_run == 1) h1++;
				else if (cur_run == 2) h2++;
				else if (cur_run == 3) h3++;
				else if (cur_run <= 5) h4++;
				else if (cur_run < 60) h5++;
				else hbig++;
				cur_run = 0;
				if (v2 == v0) flat_top++;
				if (v2 > v0)  hi_gt_open++;
				if (v1 < v0)  lo_lt_open++;
				double dlo = v0 - v1, dhi = v2 - v0;
				if (dlo > 0 && dhi <= 0) wdy_low++;   // one-sided downward excursion
				sum_dlo += dlo; sum_dhi += dhi;
			}
		}
		fo << "# census rows=" << nn << " occupied=" << occ << " thin=" << thin
		   << " occ_pct=" << (nn > 0 ? 100.0 * occ / nn : 0.0) << "\n";
		fo << "# empties_between_occupied: run1=" << h1 << " run2=" << h2
		   << " run3=" << h3 << " run4_5=" << h4 << " run6_59=" << h5
		   << " run60plus=" << hbig << " max_run=" << max_run
		   << " max_run_at_row=" << run_at << "\n";
		fo << "# shapes(occupied): flat_top(h==o)=" << flat_top
		   << " h>o=" << hi_gt_open << " l<o=" << lo_lt_open
		   << " low_only_excurse=" << wdy_low
		   << " mean_dlo=" << (occ > 0 ? sum_dlo / occ : 0.0)
		   << " mean_dhi=" << (occ > 0 ? sum_dhi / occ : 0.0) << "\n";
	}

	fo << "# DONE" << "\n";
	fo.Close();
	ReleaseLog("DIAG wrote " + out + " rects=" + IntStr(g_diag_candle_rects.GetCount()));
}

// Resolve the MT4 terminal .hst history directory: explicit argument >
// "hst_dir=" in tmp\overlook.ini > default Weltrade-Demo history folder of
// the local terminal data root. Shared by -hstinfo (P1) and -merge (P3).
static String ResolveHstDir(const String& arg) {
	String dir = arg;
	if (dir.IsEmpty()) {
		FileIn ini(GetOverlookFile("overlook.ini"));
		if (ini.IsOpen()) {
			while (!ini.IsEof()) {
				Vector<String> kv = Split(ini.GetLine(), '=');
				if (kv.GetCount() == 2 && kv[0] == "hst_dir") {
					dir = kv[1];
					break;
				}
			}
		}
	}
	if (dir.IsEmpty())
		dir = "C:\\Users\\sblo\\AppData\\Roaming\\MetaQuotes\\Terminal\\92DAB93DBAC329BD7B85E6ED8915F64F\\history\\Weltrade-Demo";
	return dir;
}

// -hstinfo [<dir>]: inventory MT4 terminal .hst history files (server-history
// layer phase P1). Pure file IO -- no System init needed, runs and exits.
static void HstInfoRun(const String& dir_arg) {
	String dir = ResolveHstDir(dir_arg);
	if (!DirectoryExists(dir)) {
		Cout() << "HSTINFO: directory not found: " << dir << "\n";
		return;
	}
	HstFile::Inventory(dir, GetOverlookFile("hst-inventory.txt"));
}

// -venues [<subcommand> ...]: headless broker-venue discovery (storage-v2 P1,
// mgr tasks 17/18). Pure file IO like -hstinfo -- runs before any System exists,
// so nothing below needs Deinit/ShutdownThreads teardown. Audit stream lands
// in tmp\venue-scan.txt beside import-report.txt / merge-report.txt precedents.
// Mutations ALSO append to tmp\venue-ops.txt: GUI-subsystem builds have no
// console (Cout vanishes -- known repo fact), so the files are the real
// interface for unattended runs.
static void VenueOpsLog(const String& line) {
	FileAppend fa(GetOverlookFile("venue-ops.txt"));
	if (!fa.IsOpen())
		return;
	// Single Put of a fully built string -- stream operator<< coverage for
	// String values on FileAppend was not verified in this fork, Put(void*,int)
	// is the proven channel (report writers use it everywhere).
	String full = "[" + VenueRegistry::FormatEpoch(VenueRegistry::NowEpoch()) + "] " + line + "\n";
	fa.Put(full.Begin(), full.GetCount());
}

static void VenueRegistryRun(const Vector<String>& tokens) {
	String op   = tokens.IsEmpty() ? String() : tokens[0];
	String arg1 = tokens.GetCount() > 1 ? tokens[1] : String();
	String rest;                       // trailing tokens joined (confirm name may hold spaces)
	for (int i = 2; i < tokens.GetCount(); i++) {
		if (i > 2)
			rest += " ";
		rest += tokens[i];
	}

	if (op.IsEmpty()) {
		// Plain scan: ranked table + registry footer (ScanAndReport embeds it).
		VenueRegistry::ScanAndReport(GetOverlookFile("venue-scan.txt"), true);
		return;
	}

	if (op == "list") {
		Cout() << VenueRegistry::RegistryDump();
		return;
	}

	String why;
	bool ok = false;
	String desc;
	if (op == "confirm") {
		ok = VenueRegistry::Confirm(arg1, String(), rest, why);
		desc = "confirm " + arg1 + (rest.IsEmpty() ? String() : " name=\"" + rest + "\"");
	} else if (op == "unconfirm") {
		ok = VenueRegistry::Unconfirm(arg1, why);
		desc = "unconfirm " + arg1;
	} else if (op == "setdefault") {
		ok = VenueRegistry::SetDefault(arg1, why);
		desc = "setdefault " + arg1;
	} else if (op == "unsetdefault") {
		ok = VenueRegistry::UnsetDefault(why);
		desc = "unsetdefault";
	} else {
		Cout() << "VENUESCAN: unknown subcommand '" << op << "' -- expected one of: list, confirm <HASH> [name], unconfirm <HASH>, setdefault <HASH>, unsetdefault\n";
		return;
	}

	// Named-reason output both ways: ok lines summarize state, refusals quote
	// the exact reason (no silent improvisation anywhere -- doc §10 D12).
	String result = ok ? ("VENUEOP " + desc + " ok") : ("VENUEOP " + desc + " REFUSED: " + why);
	Cout() << result << "\n";
	VenueOpsLog(result);
	if (ok)
		VenueOpsLog(VenueRegistry::RegistryDump());   // post-mutation state snapshot
}

// ============================================================================
// Storage-v2 P2 task #21: Codec A/B benchmark harness + default selection.
// Generates synthetic integer price series covering diverse market regimes
// (trending/ranging/volatile), encodes with both registered codecs, measures
// compression ratios and validates round-trip exactness. Outputs audit trail
// to bin\tmp\codec-ab.txt and prints summary recommending default codec.
// No System/MetaTrader dependency -- pure computational workload runnable
// head-right-away like venues/hstinfo above.
// ============================================================================
static void CodecbenchRun(const Vector<String>& tokens) {
	Cout() << "CODECBENCH: Starting A/B codec benchmark...\n";

	// Register both codecs via factory functions (idempotent; safe to call multiple times).
	ColumnCodec* bitmap_codec = CreateBitmapVarintCodec();
	ColumnCodec* huffman_codec = CreateHuffmanDeltaCodec();

	if (!bitmap_codec || !huffman_codec) {
		Cout() << "CODECBENCH ERROR: Failed to register codecs\n";
		return;
	}

	// TEMP(diag): `-codecbench dbg` runs a fixed micro-case with full byte-level
	// dumps -- pinpoints exactly where encode/decode diverge instead of guessing
	// from aggregate harness results. `-codecbench dbg trending` mirrors the
	// harness's exact TRENDING/block=100 case and reports first divergences.
	if (!tokens.IsEmpty() && tokens[0] == "dbg") {
		bool mirror_trending = tokens.GetCount() > 1 && tokens[1] == "trending";
		if (mirror_trending) {
			const int N = 100;
			Vector<int64> td(N);
			uint64 rs = 123456789ULL;
			int64 carry = 100000;
			for (int i = 0; i < N; i++) {
				rs = rs * 6364136223846793005ULL + 1442695040888963407ULL;
				carry += (rs % 10) - 3;
				td[i] = carry;
			}
			CodecBlob enc;
			bool eok = bitmap_codec->EncodeBlock(td.Begin(), N, enc);
			Cout() << "DBG-T encode ok=" << (eok ? 1 : 0) << " blob=" << enc.Size() << "\n";
			// Byte-indexed dump: reveals header/anchor/bitmap/payload boundaries.
			Cout() << "DBG-T bytes:";
			for (unsigned i = 0; i < enc.Size(); i++)
				Cout() << " [" << i << "]=" << IntStr((int)enc.At(i));
			Cout() << "\n";
			// Expected structure ground truth computed independently:
			int expect_changed = 0;
			for (int i = 1; i < N; i++)
				if (td[i] != td[i - 1]) expect_changed++;
			int expect_bitmap_bytes = (N + 7) / 8;
			Cout() << "DBG-T expect: changed_rows=" << expect_changed
			       << " bitmap_bytes=" << expect_bitmap_bytes
			       << " anchor_zigzag=" << IntStr((int)((uint64)td[0] * 2)) << "(approx)\n";
			Vector<int64> dec(N);
			bool dok = bitmap_codec->DecodeBlock(enc, &dec[0]);
			Cout() << "DBG-T decode ok=" << (dok ? 1 : 0) << "\n";
			int shown = 0;
			for (int i = 0; i < N && shown < 10; i++) {
				if (dec[i] != td[i]) {
					Cout() << "DBG-T row " << i << ": in=" << td[i] << " out=" << dec[i] << "\n";
					shown++;
				}
			}
			if (shown == 0)
				Cout() << "DBG-T: ALL MATCH\n";
			return;
		}
		int64 series[8] = { 10, 12, 12, 7, -5, 0, 100000, -100000 };
		CodecBlob enc;
		bool eok = bitmap_codec->EncodeBlock(series, 8, enc);
		Cout() << "DBG encode ok=" << (eok ? 1 : 0) << " blob_size=" << enc.Size() << "\nDBG blob bytes:";
		for (unsigned i = 0; i < enc.Size(); i++)
			Cout() << " " << IntStr((int)enc.At(i));   // decimal -- Format("%02X") hits the known Value-ambiguity trap
		Cout() << "\n";
		int64 out[8] = { 0 };
		bool dok = bitmap_codec->DecodeBlock(enc, out);
		Cout() << "DBG decode ok=" << (dok ? 1 : 0) << "\n";
		for (int i = 0; i < 8; i++)
			Cout() << "DBG row " << i << ": in=" << series[i] << " out=" << out[i]
			       << (series[i] == out[i] ? " MATCH" : " MISMATCH") << "\n";
		return;
	}
	
	// Open audit output file in tmp directory relative to exe location.
	String audit_path = GetOverlookFile("codec-ab.txt");
	FileOut audit(audit_path);
	if (!audit.IsOpen()) {
		Cout() << "CODECBENCH WARNING: Cannot open audit file " << audit_path << "\n";
	} else {
		// Simple timestamp for audit header (no Time::Now in this fork).
		SYSTEMTIME st;
		GetLocalTime(&st);
		char ts[64];
		wsprintfA(ts, "%04d-%02d-%02d %02d:%02d:%02d", 
		          st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
		audit << "# CODECBENCH storage-v2 P2 task#21 (" << String(ts) << ")\n";
		audit << "# Testing codecs: " << bitmap_codec->Name() << " vs " << huffman_codec->Name() << "\n\n";
	}
	
	// Generate synthetic test data covering multiple market regimes.
	struct BenchResult : Moveable<BenchResult> {  // REQUIRED: This U++ fork needs Moveable<> on all Vector<T> element types
		String codec_name;
		int    block_size;
		int    original_bytes;
		int    compressed_bytes;
		double ratio;
		bool   roundtrip_ok;
		uint64 encode_ticks;
		uint64 decode_ticks;
	};
	
	Vector<BenchResult> results;
	
	const int BLOCK_SIZES[] = { 100, 1000, 10000 };
	const int NUM_BLOCK_SIZES = 3;
	
	uint64 rng_state = 123456789ULL;
	auto next_rand = [&]() -> uint64 {
		rng_state = rng_state * 6364136223846793005ULL + 1442695040888963407ULL;
		return rng_state;
	};
	
	for (int bs_idx = 0; bs_idx < NUM_BLOCK_SIZES; bs_idx++) {
		int block_size = BLOCK_SIZES[bs_idx];
		Cout() << "\n--- Block size: " << block_size << " rows ---\n";
		
		enum RegimeType { TRENDING, RANGING, VOLATILE };
		const char* regime_names[] = { "TRENDING", "RANGING", "VOLATILE" };
		
		for (int regime = 0; regime < 3; regime++) {
			Vector<int64> test_data(block_size);
			int64 base_price = 100000;  // EURUSD-like scale
			
			switch (regime) {
				case TRENDING: {
					int64 carry = base_price;
					for (int i = 0; i < block_size; i++) {
						carry += (next_rand() % 10) - 3;
						test_data[i] = carry;
					}
					break;
				}
				case RANGING: {
					int64 center = base_price;
					int64 amplitude = 50;
					for (int i = 0; i < block_size; i++) {
						test_data[i] = center + ((next_rand() % (amplitude * 2)) - amplitude);
					}
					break;
				}
				case VOLATILE: {
					int64 carry = base_price;
					for (int i = 0; i < block_size; i++) {
						if (next_rand() % 100 < 5) {
							carry += ((next_rand() % 2000) - 1000);
						} else {
							carry += ((next_rand() % 20) - 10);
						}
						test_data[i] = carry;
					}
					break;
				}
			}
			
			struct CodecBench {
				ColumnCodec* codec;
				BenchResult result;
			};
			
			CodecBench benches[] = {
				{ bitmap_codec, BenchResult() },
				{ huffman_codec, BenchResult() }
			};
			
			for (auto& bench : benches) {
				bench.result.codec_name = bench.codec->Name();
				bench.result.block_size = block_size;
				bench.result.original_bytes = block_size * sizeof(int64);
				
				uint64 t0 = GetTickCount();
				CodecBlob encoded;
				bool enc_ok = bench.codec->EncodeBlock(test_data.Begin(), block_size, encoded);
				uint64 t1 = GetTickCount();
				
				if (!enc_ok) {
					Cout() << "  " << bench.result.codec_name << ": ENCODE FAILED\n";
					continue;
				}
				
				bench.result.compressed_bytes = encoded.Size();
				bench.result.ratio = (double)encoded.Size() / bench.result.original_bytes;
				bench.result.encode_ticks = t1 - t0;
				
				Vector<int64> decoded(block_size);
				uint64 t2 = GetTickCount();
				bool dec_ok = bench.codec->DecodeBlock(encoded, &decoded[0]);
				uint64 t3 = GetTickCount();
				
				bench.result.decode_ticks = t3 - t2;
				
				bench.result.roundtrip_ok = dec_ok;
				if (dec_ok) {
					for (int i = 0; i < block_size; i++) {
						if (decoded[i] != test_data[i]) {
							bench.result.roundtrip_ok = false;
							Cout() << "  " << bench.result.codec_name << ": ROUNDTRIP MISMATCH at row " << i << "\n";
							break;
						}
					}
				} else {
					Cout() << "  " << bench.result.codec_name << ": DECODE FAILED\n";
				}
				
				String line = "\t" + bench.result.codec_name + 
				              " block=" + IntStr(block_size) +
				              " orig=" + IntStr(bench.result.original_bytes) +
				              " comp=" + IntStr(bench.result.compressed_bytes) +
				              " ratio=" + Format("%.3f", bench.result.ratio) +
				              " enc+dec_ms=" + IntStr((bench.result.encode_ticks + bench.result.decode_ticks) / 1000) +
				              " rt=" + String(bench.result.roundtrip_ok ? "OK" : "FAIL") + "\n";
				Cout() << line;
				if (audit.IsOpen()) audit << line;
				
				results.Add(bench.result);
			}
			
			Cout() << "Regime: " << regime_names[regime] << "\n";
			if (audit.IsOpen()) {
				audit << "\n## Regime: " << regime_names[regime] << "\n";
			}
		}
	}
	
	// Aggregate and select default based on average ratio (tiebreak by speed).
	double bitmap_avg_ratio = 0, huffman_avg_ratio = 0;
	int bitmap_count = 0, huffman_count = 0;
	uint64 bitmap_total_time = 0, huffman_total_time = 0;
	
	for (const auto& r : results) {
		if (r.codec_name == bitmap_codec->Name()) {
			bitmap_avg_ratio += r.ratio;
			bitmap_total_time += r.encode_ticks + r.decode_ticks;
			bitmap_count++;
		} else if (r.codec_name == huffman_codec->Name()) {
			huffman_avg_ratio += r.ratio;
			huffman_total_time += r.encode_ticks + r.decode_ticks;
			huffman_count++;
		}
	}
	
	if (bitmap_count > 0) bitmap_avg_ratio /= bitmap_count;
	if (huffman_count > 0) huffman_avg_ratio /= huffman_count;
	
	String recommended_codec;
	double avg_time_bitmap = bitmap_count > 0 ? (double)bitmap_total_time / bitmap_count / 1000.0 : 0;
	double avg_time_huffman = huffman_count > 0 ? (double)huffman_total_time / huffman_count / 1000.0 : 0;
	
	if (fabs(bitmap_avg_ratio - huffman_avg_ratio) < 0.05) {
		recommended_codec = (avg_time_bitmap <= avg_time_huffman) 
		                    ? bitmap_codec->Name() : huffman_codec->Name();
	} else {
		recommended_codec = (bitmap_avg_ratio <= huffman_avg_ratio) 
		                    ? bitmap_codec->Name() : huffman_codec->Name();
	}
	
	String summary = "\n# RECOMMENDATION: " + recommended_codec + "\n";
	summary += "#   Average ratio: bitmapvarint=" + Format("%.3f", bitmap_avg_ratio) + "  huffmandelta=" + Format("%.3f", huffman_avg_ratio) + "\n";
	summary += "#   Avg enc+dec time: bitmapvarint=" + Format("%.2f", avg_time_bitmap) + "ms  huffmandelta=" + Format("%.2f", avg_time_huffman) + "ms\n";
	
	Cout() << summary;
	if (audit.IsOpen()) {
		audit << summary;
		audit.Close();
		Cout() << "Audit written to: " << audit_path << "\n";
	}
	
	Cout() << "\nCODECBENCH: Complete. Recommended default codec: " << recommended_codec << "\n";
}

// ============================================================================
// Storage-v2 P4 task #25/-l1bench -- headless L1 converted-window cache verification.
// Pure computational workload (no System/MetaTrader/file-backed storage): builds a
// synthetic quantized corpus, encodes it through the default codec into an
// in-memory L0 stand-in served via the L1BlockFetcher seam, then exercises the
// full tier policy end-to-end:
//   A) iterator-shape forward walk (replay access shape) with exact ground-truth
//      comparison per block,
//   A2) trailing re-read pass -- every block must now be a HIT with no new fetches,
//   B) live-EA last-N pinning: pin the newest blocks, enforce a forced-small budget,
//      pinned entries must survive while unpinned LRU victims are reclaimed,
//   C) unpin + re-enforce: budget ceiling reached with nothing pinned left,
//   plus a named-refusal check (unknown key => Acquire false, nothing stored).
// Audit trail to bin\tmp\l1-bench.txt (import-report style, never chat-only).
static void L1BenchRun(const Vector<String>& tokens) {
	Cout() << "L1BENCH: Starting L1 window-cache verification...\n";

	int nblocks = 8;                       // default corpus size; token[0] may override
	if (!tokens.IsEmpty())
		nblocks = ScanInt(tokens[0]);
	if (nblocks <= 0)
		nblocks = 8;

	ColumnCodec* codec = CreateBitmapVarintCodec();   // factory auto-registers into CodecRegistry
	if (!codec) {
		Cout() << "L1BENCH ERROR: Failed to register bitmapvarint codec\n";
		return;
	}

	const int BLOCK_ROWS = 1024;           // logical block granularity under test
	const int SYM = 1, TF = 1, COL = 0;    // synthetic identity for the corpus

	// Synthetic EURUSD-like quantized series (LCG random walk x100000 domain,
	// same generator family as the -codecbench TRENDING regime).
	Vector<int64> series;
	series.SetCount(nblocks * BLOCK_ROWS);
	uint64 rs = 987654321ULL;
	int64 carry = 100000;
	for (int i = 0; i < series.GetCount(); i++) {
		rs = rs * 6364136223846793005ULL + 1442695040888963407ULL;
		carry += (rs % 10) - 3;
		series[i] = carry;
	}

	// Encode every block through the persisted framing => in-memory "L0".
	struct BlobSlot : Moveable<BlobSlot> { // Moveable<> REQUIRED for Vector elements in this fork
		L1Key key;
		CodecBlob blob;
	};
	Vector<BlobSlot> l0;
	int64 encoded_total = 0;
	bool encode_ok = true;
	for (int b = 0; b < nblocks && encode_ok; b++) {
		Vector<int64> blk;
		blk.SetCount(BLOCK_ROWS);
		for (int r = 0; r < BLOCK_ROWS; r++)
			blk[r] = series[b * BLOCK_ROWS + r];
		CodecBlob blob;
		if (!codec->EncodeBlock(blk.Begin(), BLOCK_ROWS, blob)) {
			Cout() << "L1BENCH ERROR: encode failed at block " << b << "\n";
			encode_ok = false;
			break;
		}
		BlobSlot slot;
		slot.key = L1Key(SYM, TF, COL, b);
		slot.blob = blob;
		l0.Add(slot);
		encoded_total += (int64)blob.Size();
	}
	if (!encode_ok)
		return;

	// Fetcher serving the corpus through the SAME seam the future file-backed
	// ZOCOD reader will use (P3 tasks #23/#24) -- proves store/policy behavior
	// independent of disk-side work that does not exist yet.
	struct CorpusFetcher : L1BlockFetcher {
		const Vector<BlobSlot>* corpus;
		CorpusFetcher(const Vector<BlobSlot>* c) : corpus(c) {}
		bool Fetch(const L1Key& key, CodecBlob& out_blob) override {
			for (int i = 0; i < corpus->GetCount(); i++)
				if ((*corpus)[i].key == key) {
					out_blob = (*corpus)[i].blob;
					return true;
				}
			return false;                   // unknown key: named refusal, never guess-fill
		}
	};
	CorpusFetcher fetcher(&l0);
	L1WindowCache& l1 = L1WindowCache::Get();
	l1.SetFetcher(&fetcher);
	l1.Clear();

	int checks = 0, fails = 0;

	// ---- Phase A: iterator-shape forward walk (monotonic replay march) ----
	for (int b = 0; b < nblocks; b++) {
		L1Key key(SYM, TF, COL, b);
		Vector<int64> rows;
		checks++;
		if (!l1.Acquire(key, rows) || rows.GetCount() != BLOCK_ROWS) {
			Cout() << "L1BENCH FAIL: phase-A acquire block " << b << " refused\n";
			fails++;
			continue;
		}
		int bad = -1;
		for (int r = 0; r < BLOCK_ROWS; r++)
			if (rows[r] != series[b * BLOCK_ROWS + r]) { bad = r; break; }
		if (bad >= 0) {
			Cout() << "L1BENCH FAIL: phase-A block " << b << " row " << bad << " mismatch\n";
			fails++;
		}
	}
	int64 fetches_a = l1.Fetches();

	// ---- Phase A2: trailing re-read (every block must hit, zero new fetches) ----
	for (int b = 0; b < nblocks; b++) {
		L1Key key(SYM, TF, COL, b);
		Vector<int64> rows;
		checks++;
		if (!l1.Acquire(key, rows)) {
			Cout() << "L1BENCH FAIL: phase-A2 miss on resident block " << b << "\n";
			fails++;
		}
	}
	if (l1.Fetches() != fetches_a) {
		Cout() << "L1BENCH FAIL: phase-A2 refetched (" << IntStr64(l1.Fetches() - fetches_a) << " new)\n";
		fails++;
	}

	// ---- Named-refusal check: unknown key must be refused, store untouched ----
	{
		L1Key bogus(SYM, TF, COL, 9999);
		Vector<int64> rows;
		checks++;
		if (l1.Acquire(bogus, rows)) {
			Cout() << "L1BENCH FAIL: bogus key was accepted\n";
			fails++;
		}
	}

	// ---- Phase B: live-EA last-N pinning under forced eviction pressure ----
	int64 total_bytes = l1.ResidentBytes();
	L1Key pin_newest(SYM, TF, COL, nblocks - 1);
	L1Key pin_second(SYM, TF, COL, nblocks - 2);
	l1.Pin(pin_newest);
	l1.Pin(pin_second);
	int64 budget = total_bytes / 2;        // force reclaiming roughly half the corpus
	l1.Enforce(budget);
	int64 after_b = l1.ResidentBytes();
	checks++;
	if (!l1.Find(pin_newest) || !l1.Find(pin_second)) {
		Cout() << "L1BENCH FAIL: pinned entry evicted by sweep\n";
		fails++;
	}
	// With equal-size windows and only 2 pins, the sweep should reach the budget
	// exactly unless pins alone exceed it -- tolerate one window of overshoot.
	if (after_b > budget + BLOCK_ROWS * sizeof(int64)) {
		Cout() << "L1BENCH FAIL: budget not enforced (resident=" << IntStr64(after_b)
		       << " budget=" << IntStr64(budget) << ")\n";
		fails++;
	}
	// Pinned windows stay readable WITHOUT any fetch activity.
	{
		int64 f_before = l1.Fetches();
		Vector<int64> rows;
		checks++;
		if (!l1.Acquire(pin_newest, rows) || l1.Fetches() != f_before) {
			Cout() << "L1BENCH FAIL: pinned acquire caused refetch\n";
			fails++;
		}
	}

	// ---- Phase C: unpin everything; final enforcement reaches the ceiling ----
	l1.Unpin(pin_newest);
	l1.Unpin(pin_second);
	l1.Enforce(budget);
	checks++;
	if (l1.ResidentBytes() > budget) {
		Cout() << "L1BENCH FAIL: post-unpin sweep left resident=" << IntStr64(l1.ResidentBytes())
		       << " > budget=" << IntStr64(budget) << "\n";
		fails++;
	}

	// ---- Audit file + summary verdict ----
	String audit_path = GetOverlookFile("l1-bench.txt");
	FileOut audit(audit_path);
	SYSTEMTIME st;
	GetLocalTime(&st);
	char ts[64];
	wsprintfA(ts, "%04d-%02d-%02d %02d:%02d:%02d",
	          st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
	if (audit.IsOpen()) {
		int64 raw_bytes = (int64)series.GetCount() * sizeof(int64);
		audit << "# L1BENCH storage-v2 P4 (" << String(ts) << ")\n";
		audit << "# corpus blocks=" << IntStr(nblocks) << " rows/block=" << IntStr(BLOCK_ROWS)
		      << " codec=" << codec->Name() << "\n";
		audit << "# raw_int64_bytes=" << IntStr64(raw_bytes)
		      << " encoded_bytes=" << IntStr64(encoded_total) << "\n";
		audit << "# " << l1.DescribeStats() << "\n";
		audit << "# checks=" << IntStr(checks) << " fails=" << IntStr(fails) << "\n";
		audit.Close();
		Cout() << "Audit written to: " << audit_path << "\n";
	}

	Cout() << "L1BENCH: " << l1.DescribeStats() << "\n";
	Cout() << "L1BENCH: checks=" << IntStr(checks) << " fails=" << IntStr(fails)
	       << " -> " << (fails == 0 ? "PASS" : "FAIL") << "\n";
}

// StartOverlook(): the single static embedding entry (OverlookEntry.h).
// Body extracted byte-for-byte from the old GUI_APP_MAIN block -- CLI
// dispatch, loader boot, GUI event loop and teardown included unchanged.
namespace Overlook {

void StartOverlook() {
	//GenerateNets();
	WriteKeepalive();

	TestLockMacro();
	SetIniFile(GetOverlookFile("overlook.ini"));

	// External-plugin seam (task #35): run INITBLOCK-registered plugins from
	// linked packages before any loader/dialog work runs. (::Overlook via
	// the file-top `using namespace Overlook`; PluginReg.h is fully
	// Upp::-qualified so it parses at any include scope.)
	RunOverlookPlugins();
	
	// Set persistent starting time
	if (Config::start_time == 0) {
		Time t = GetUtcTime();
		t -= 2*30*24*60*60; // ~2-month backfill window (the branch production builds always took)
		t.hour = 0;
		t.minute = 0;
		t.second = 0;
		while (DayOfWeek(t) == 0) t -= 24*60*60;
		Config::start_time = t.Get() - Time(1970,1,1).Get();
		FileAppend fapp(GetOverlookFile("overlook.ini"));
		fapp.PutEol();
		fapp << "start_time=" << Config::start_time;
		fapp.PutEol();
	}
	
	String dl_symbols; // -dlsymbol subset for the histdata.com downloader
	String diag_spec;  // -diag "SYM,TF,OUTPUT_FILE" headless chart render diagnostic
	String hst_dir;    // -hstinfo [<dir>] scan MT4 terminal .hst history files
	bool hstinfo = false;
	bool venuesmode = false;       // -venues headless venue scan (storage-v2 P1)
	Vector<String> venues_tokens;  // subcommand tokens collected after -venues
	bool codecbenchemode = false;  // -codecbench A/B codec benchmark + default selection (storage-v2 P2)
	Vector<String> codec_bench_tokens; // subcommand tokens collected after -codecbench
	bool l1benchemode = false;     // -l1bench L1 window-cache verification (storage-v2 P4)
	Vector<String> l1_bench_tokens; // optional [nblocks] token after -l1bench
	bool v2rtmode = false;         // -v2rt compressed-cache round-trip verification (P3 #23)
	Vector<String> v2rt_tokens;    // optional [rows] token after -v2rt
	bool v2auditmode = false;      // -v2audit corecache census probe (P3 #24)
	Vector<String> v2audit_tokens; // optional [root-dir] token after -v2audit
	bool l1wiremode = false;       // -l1wire real-consumer L1 wiring harness (P4 #26)
	Vector<String> l1wire_tokens;  // optional [rows] token after -l1wire
	bool subm1benchmode = false;   // -subm1bench class-B store verification (P5 #27)
	Vector<String> subm1bench_tokens; // optional [rows] token after -subm1bench
	bool s1recmode = false;        // -s1rec S1 recorder fold/persist (P5 #28)
	Vector<String> s1rec_tokens;   // [synth [secs] | replay <file>] tokens
	bool s1derivemode = false;     // -s1derive S5/S15/S30 derivation verification (P5 #29)
	Vector<String> s1derive_tokens; // optional [seconds] token
	bool seedsubm1mode = false;    // -seedsubm1 class-B store -> chart cache materializer (#29 phase 2 stage B)
	Vector<String> seedsubm1_tokens; // optional [SYMBOL] token (staged verification subset)
	bool ondemandmode = false;     // -ondemand headless probe of the CreateCore sub-minute hook (GUI-task follow-up)
	Vector<String> ondemand_tokens;  // optional [SYMBOL] [S<gran>] tokens
	bool winpolicymode = false;    // -winpolicy eviction-ordering policy goldens (P6 #30)
	Vector<String> winpolicy_tokens; // optional tokens (accepted, currently unused)
	bool scratchbenchmode = false; // -scratchbench disk-backed scratch store verification (P6 #31)
	Vector<String> scratchbench_tokens; // optional tokens (accepted, currently unused)
	bool indcachemode = false;     // -indcache indicator-validity semantics verification (P7 #32)
	Vector<String> indcache_tokens; // optional tokens (accepted, currently unused)
	bool orderroutemode = false;  // -orderroute order-routing policy verification (P8 #33)
	Vector<String> orderroute_tokens; // optional tokens (accepted, currently unused)
	bool viewboundmode = false;   // -viewbound rendering-boundary contract verification (P9 #34)
	Vector<String> viewbound_tokens; // optional tokens (accepted, currently unused)
	bool mergereceiptmode = false; // -mergereceipt structured merge receipt builder goldens (#24)
	Vector<String> mergereceipt_tokens; // optional tokens (accepted, currently unused)
	String merge_dir;  // -merge [<dir>] overlay server .hst M1 history (phase P3)
	bool mergemode = false;
	int merge_sym = -1;   // -mergesym <id> restrict the -merge sweep to one symbol id
	const Vector<String>& args = CommandLine();
	// The pair-based scanner below only inspects args at even walk positions,
	// so a lone invocation (`Overlook.exe -import`, GetCount()==1) never ran
	// its body and the flag was silently ignored -- the process then booted as
	// full GUI (calendar history crawl + askbid polling) instead of importing.
	// Recognize the bare boolean flag here regardless of position parity.
	for(int i = 0; i < args.GetCount(); i++) {
		if (args[i] == "-import")
			Config::import_data = true;
		if (args[i] == "-hstinfo")
			hstinfo = true;
		if (args[i] == "-merge")
			mergemode = true;
		// -venues subcommand tokens ride along until the next '-' flag or end
		// of command line (same optional-value pattern as -merge above).
		if (args[i] == "-venues") {
			venuesmode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				venues_tokens.Add(args[j]);
		}
		// -codecbench subcommand tokens follow same pattern as -venues
		if (args[i] == "-codecbench") {
			codecbenchemode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				codec_bench_tokens.Add(args[j]);
		}
		// -l1bench optional [nblocks] token, same collection pattern
		if (args[i] == "-l1bench") {
			l1benchemode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				l1_bench_tokens.Add(args[j]);
		}
		// -v2rt optional [rows] token, same collection pattern
		if (args[i] == "-v2rt") {
			v2rtmode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				v2rt_tokens.Add(args[j]);
		}
		// -v2audit optional [root-dir] token, same collection pattern
		if (args[i] == "-v2audit") {
			v2auditmode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				v2audit_tokens.Add(args[j]);
		}
		// -l1wire optional [rows] token, same collection pattern
		if (args[i] == "-l1wire") {
			l1wiremode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				l1wire_tokens.Add(args[j]);
		}
		// -subm1bench optional [rows] token, same collection pattern
		if (args[i] == "-subm1bench") {
			subm1benchmode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				subm1bench_tokens.Add(args[j]);
		}
		// -s1rec tokens: mode word + operands ("replay path" / "synth secs"),
		// collected greedily -- this is the one CLI whose tokens are positional.
		if (args[i] == "-s1rec") {
			s1recmode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				s1rec_tokens.Add(args[j]);
		}
		// -s1derive optional [seconds] token, same collection pattern
		if (args[i] == "-s1derive") {
			s1derivemode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				s1derive_tokens.Add(args[j]);
		}
		// -seedsubm1 optional [SYMBOL] token, same collection pattern
		if (args[i] == "-seedsubm1") {
			seedsubm1mode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				seedsubm1_tokens.Add(args[j]);
		}
		// -ondemand optional [SYMBOL] [S<gran>] tokens, same collection pattern
		if (args[i] == "-ondemand") {
			ondemandmode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				ondemand_tokens.Add(args[j]);
		}
		// -winpolicy optional tokens, same collection pattern (unused for now)
		if (args[i] == "-winpolicy") {
			winpolicymode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				winpolicy_tokens.Add(args[j]);
		}
		// -scratchbench optional tokens, same collection pattern (unused for now)
		if (args[i] == "-scratchbench") {
			scratchbenchmode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				scratchbench_tokens.Add(args[j]);
		}
		// -indcache optional tokens, same collection pattern (unused for now)
		if (args[i] == "-indcache") {
			indcachemode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				indcache_tokens.Add(args[j]);
		}
		// -orderroute optional tokens, same collection pattern (unused for now)
		if (args[i] == "-orderroute") {
			orderroutemode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				orderroute_tokens.Add(args[j]);
		}
		// -viewbound optional tokens, same collection pattern (unused for now)
		if (args[i] == "-viewbound") {
			viewboundmode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				viewbound_tokens.Add(args[j]);
		}
		// -mergereceipt optional tokens, same collection pattern (unused for now)
		if (args[i] == "-mergereceipt") {
			mergereceiptmode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				mergereceipt_tokens.Add(args[j]);
		}
	}
	for(int i = 1; i < args.GetCount(); i+=2) {
		const String& s = args[i-1];
		if (s == "-addr") {
			Config::arg_addr = args[i];
		}
		else if (s == "-dlsymbol") {
			dl_symbols = args[i];
		}
		else if (s == "-port") {
			Config::arg_port = ScanInt(args[i]);
		}
		else if (s == "-internetdata") {
			Config::use_internet_m1_data = ScanInt(args[i]);
		}
		else if (s == "-waitmt4") {
			Config::wait_mt4 = ScanInt(args[i]);
		}
		else if (s == "-import") {
			Config::import_data = true;
			i--; // -import doesn't take a value
		}
		else if (s == "-diag") {
			diag_spec = args[i];
		}
		else if (s == "-hstinfo") {
			hst_dir = args[i];
			hstinfo = true;
		}
		else if (s == "-merge") {
			// Optional directory value; a following flag token (or end of
			// command line) leaves resolution to the ini/default chain.
			if (i < args.GetCount() && !args[i].IsEmpty() && args[i][0] != '-') {
				merge_dir = args[i];
				i++;
			}
			mergemode = true;
		}
		else if (s == "-mergesym") {
			merge_sym = ScanInt(args[i]);
			i++;
		}
		else if (s == "-extremumtest") {
			TestExtremumCache();
			return;
		}
	}

	// Storage-v2 P1: venue discovery is pure file IO -- same head-right-away
	// position as -hstinfo, never reaches a System, nothing to tear down.
	if (venuesmode) {
		VenueRegistryRun(venues_tokens);
		return;
	}

	// Storage-v2 P2 task #21: codec A/B benchmark -- pure computational workload
	// operating on integer arrays, no System/MetaTrader dependency needed.
	// Runs head-right-away like venues/hstinfo above.
	if (codecbenchemode) {
		CodecbenchRun(codec_bench_tokens);
		return;
	}

	// Storage-v2 P4 task #25: L1 window-cache policy verification -- pure
	// computational workload, runs head-right-away like venues/codecbench above.
	if (l1benchemode) {
		L1BenchRun(l1_bench_tokens);
		return;
	}

	// Storage-v2 P3 task #23: compressed value-file round-trip verification
	// through the REAL production writer + reader paths. Pure filesystem +
	// codec workload under bin\tmp\v2rt; no System/MetaTrader dependency.
	if (v2rtmode) {
		V2RoundTripRun(v2rt_tokens);
		return;
	}

	// Storage-v2 P3 task #24: corecache census probe -- read-only classification
	// pass ahead of the D1 purge/migration decision. Same head-right-away slot.
	if (v2auditmode) {
		V2AuditRun(v2audit_tokens);
		return;
	}

	// Storage-v2 P4 task #26: real-consumer L1 wiring verification harness.
	if (l1wiremode) {
		V2WireRun(l1wire_tokens);
		return;
	}

	// Storage-v2 P5 task #27: class-B sub-M1 store verification harness.
	if (subm1benchmode) {
		SubM1BenchRun(subm1bench_tokens);
		return;
	}

	// Storage-v2 P5 task #28: S1 recorder fold/persist entry.
	if (s1recmode) {
		S1RecorderRun(s1rec_tokens);
		return;
	}

	// Storage-v2 P5 task #29: derived-granularity verification harness.
	if (s1derivemode) {
		S1DeriveRun(s1derive_tokens);
		return;
	}


	// Storage-v2 P6 task #30: eviction-ordering policy goldens -- pure
	// computation over CacheBudget::RankEvictOrder, head-right-away slot.
	if (winpolicymode) {
		WinPolicyRun(winpolicy_tokens);
		return;
	}

	// Storage-v2 P6 task #31: disk-backed f64 scratch store verification.
	if (scratchbenchmode) {
		ScratchBenchRun(scratchbench_tokens);
		return;
	}

	// Storage-v2 P7 task #32: indicator-value cache validity semantics --
	// pure classification + manifest IO goldens, head-right-away slot.
	if (indcachemode) {
		IndCacheRun(indcache_tokens);
		return;
	}

	// Storage-v2 P8 task #33: order-routing policy goldens -- pure computation
	// over intents/envelopes/offers, no broker touches. Head-right-away slot.
	if (orderroutemode) {
		OrderRouteRun(orderroute_tokens);
		return;
	}

	// Storage-v2 P9 task #34: rendering-boundary contract goldens -- pure
	// computation over typed-view requests/quanta, no paint touches.
	// Head-right-away slot.
	if (viewboundmode) {
		ViewBoundRun(viewbound_tokens);
		return;
	}

	// Task #24: structured merge receipt builder goldens -- pure rendering
	// over synthetic receipt structures, no cache touches. Head-right-away slot.
	if (mergereceiptmode) {
		MergeReceiptRun(mergereceipt_tokens);
		return;
	}

	// Phase P1: .hst inventory needs no System/MT4 -- run it head-right-away.
	if (hstinfo) {
		HstInfoRun(hst_dir);
		return;
	}

	// Runtime memory streaming: every batch/CLI mode keeps today's unlimited-
	// residency behavior byte-identical -- the import pipeline already streams
	// by design, and -diag/-merge/download-only runs must not evict underfoot.
	// (-hstinfo above never reaches a System, so nothing to switch off there.)
	if (Config::import_data || mergemode || !diag_spec.IsEmpty() || Config::use_internet_m1_data
	    || seedsubm1mode || ondemandmode)
		CacheBudget::Get().SetEnabled(false);

	{
		LoaderWindow loader;
		// Batch modes (-import / -merge / download-only) run their phases
		// INSIDE the loader thread so the progress bar/label stay visible for
		// the whole run; the window closes (or ExitProcess takes over for
		// -import) only when the work is done. GUI launches keep the legacy
		// init-only behavior exactly.
		loader.cli_stages = (Config::import_data || mergemode || Config::use_internet_m1_data);
		loader.dl_filter = dl_symbols;
		loader.do_merge = mergemode;
		loader.merge_dir = merge_dir;
		loader.merge_sym = merge_sym;
		g_loader_window = &loader;
		loader.Start();
		loader.Run();
		while (!loader.finished) Sleep(100);
		g_loader_window = nullptr;
		if (loader.fail) return;
		// -import exits the process itself (teardown-stall workaround inside
		// the worker); -merge and download-only finish inside the worker too
		// (Deinit + ShutdownThreads ran there) -- nothing left to do here.
		if (loader.cli_done) return;

		// TEMP(diag): headless chart render diagnostic; writes rects file then exits.
		if (!diag_spec.IsEmpty()) {
			ChartDiagRun(diag_spec);
			GetSystem().Deinit();
			Thread::ShutdownThreads();
			return;
		}

		// #29 phase 2 stage B: class-B sub-M1 -> chart-cache materializer.
		// MUST run here -- symbol table and runtime cache-dir suffixes only
		// exist after the loader finished init (early dispatch resolved zero
		// symbols and refused every store by name). Same teardown discipline
		// as every other early-return CLI path.
		if (seedsubm1mode) {
			SeedSubm1Run(seedsubm1_tokens);
			GetSystem().Deinit();
			Thread::ShutdownThreads();
			return;
		}

		// -ondemand: headless drive of the CreateCore sub-minute materialization
		// hook (same post-loader placement requirement as -seedsubm1: symbol
		// table + runtime cache suffixes must exist first). Same teardown.
		if (ondemandmode) {
			OnDemandProbeRun(ondemand_tokens);
			GetSystem().Deinit();
			Thread::ShutdownThreads();
			return;
		}
		
		#ifdef flagHAVE_NOTIFICATIONS
		Notification& n = GetNotification();
		n.SetImage(OverlookImg::icon());
		n.SetApp("Overlook");
		#endif
	}
	
	
	try {
		::Overlook::Overlook& ol = GetOverlook();
		ol.OpenMain();
		Ctrl::EventLoop();
		ol.Deinit();
	}
	catch (::Overlook::UserExc e) {
		PromptOK(e);
	}
	catch (Exc e) {
		PromptOK(e);
	}
	catch (::Overlook::ConfExc e) {
		PromptOK(e);
	}
	catch (...) {
		PromptOK("Unknown error");
	}
	
	GetSystem().Deinit();
	
	Thread::ShutdownThreads();
}

} // namespace Overlook

// NOTE (task #35): the GUI_APP_MAIN wrapper used to live here. App-ownership
// moved OUT of this package: the standalone exe entry is src/OverlookApp/Main.cpp
// (three lines: include OverlookEntry.h + OVERLOOK_MAIN), and external devs
// replicate that shape in examples/PluginMain. This package now ships the
// library only -- no main(), no mainconfig; building the app = building one
// of those main packages against it.
