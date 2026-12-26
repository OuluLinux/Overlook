#include "Overlook.h"      // required FIRST: establishes Upp/UPP namespaces before other headers pull Draw/iml_header.h
#include <OverlookCore/VenueRegistry.h>
#include <OverlookCore/CodecSPI.h>
#include <OverlookCore/L1WindowCache.h>   // storage-v2 P4: -l1bench headless verification
#include <OverlookCore/CacheV2.h>         // storage-v2 P3 #23: -v2rt round-trip verification
#include <OverlookCore/SubM1Store.h>      // storage-v2 P5 #27: -subm1bench class-B store verification
#include <OverlookCore/SubM1Rec.h>        // storage-v2 P5 #28: -s1rec recorder fold/persist
#include <OverlookCore/ScratchStore.h>    // storage-v2 P6 #30/#31: -winpolicy / -scratchbench verification
#include <OverlookCore/IndCache.h>        // storage-v2 P7 #32: -indcache validity-semantics verification
#include <OverlookCore/OrderRouter.h>     // storage-v2 P8 #33: -orderroute routing-policy verification (moved to core pkg 2026-12-24)
#include <OverlookCore/ViewBoundary.h>    // storage-v2 P9 #34: -viewbound rendering-boundary contract verification (moved to core pkg 2026-12-24)
#include <OverlookCore/BatchEngine.h>   // shared batch engine: scan/headless/boot/codepaths (same one as the CLI drives)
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

// ---- -noaskdialogs automation gate (Seppo 2026-12-25) ------------------------
// Unattended runs must never stall on a modal box waiting for an operator
// click. Two dialog sources exist in a GUI session:
//   a) Core's PanicMessageBox (Panic()/failed asserts). BazaarCore's
//      patches/Core.patch gates it too, but umk's GUI-MT method was observed
//      compiling a PRE-PATCH staged Core/Util.cpp even after a full clean of
//      its intermediates, so the app re-asserts its own panic-box hook here
//      instead of trusting that build path.
//   b) the PromptOK(exc) catch-alls around the main window -- gated inline.
// The panic hook is installed AFTER the loader scope on purpose: CtrlCore
// installs Win32PanicMessageBox during first window creation (inside the
// loader), which would otherwise overwrite an earlier installation. Asserts
// raised while the loader itself boots can still dialog -- documented limit.
static bool sNoAskDialogs = false;

static void ScanNoAskDialogs() {
	const Vector<String>& cl = CommandLine();
	for (int i = 0; i < cl.GetCount(); i++)
		if (cl[i] == "-noaskdialogs")
			sNoAskDialogs = true;
}

static void OuluNoAskPanicBox(const char *title, const char *text) {
	String s;
	s += (title ? title : "");
	s += ": ";
	s += (text ? text : "");
	Cerr() << s << "\n";
	ReleaseLog("PANIC(nodialog): " + s);
}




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
	// Pointer, not a copy: this fork deletes Vector<>::operator=/copy-ctor on
	// BatchArgs' token fields. Caller keeps the BatchArgs alive across Run().
	const BatchArgs *ba_ptr = nullptr;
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
			// ONE boot codepath shared with the console CLI: wait-MT4 ->
			// System::Init -> optional batch phases (download / -import / -merge /
			// download-only). "" = happy path; otherwise a named error string.
			// (-import still forces its own exit inside the engine.)
			String err = BootAndRunPhases(cli_stages, *ba_ptr);
			if (!err.IsEmpty()) {
				// Same automation gate as the catch-alls below: an unattended
				// run must not stall on this modal box waiting for a click.
				if (sNoAskDialogs)
					Cerr() << "boot_exc(nodialog): " << err << "\n";
				else
					PromptOK(err);
				fail = true;
			}
			else if (cli_stages)
				cli_done = true;
			finished = true;
			PostCallback(THISBACK(Close0));
		});
	}

	void Close0() {Close();}
};

// Bridge between headless pipeline code (HistoricalData.cpp download/export
// loops) and the loader window: registered as the core pkg's progress hook
// while the loader lives; unregistered otherwise, making every call a cheap
// no-op (headless/CLI shapes never register -- they would not link Draw at
// all). Calls arrive from worker/import threads; Ctrl's Execute marshals the
// update onto the UI thread.
static LoaderWindow *g_loader_window = nullptr;

static void GuiLoaderProgress(int done, int total, const String& text) {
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
	g_diag_guard_skipped = 0;
	g_diag_window_lo = DBL_MAX;
	g_diag_window_hi = -DBL_MAX;
	g_diag_capture = true;
	g.Paint(img);
	g_diag_capture = false;

	fo << "# paint screen_count=" << g.DbgScreenCount() << " shift=" << g.DbgShift()
	   << " hi=" << g.DbgHi() << " lo=" << g.DbgLo()
	   << " thins_skipped=" << g_diag_thin_skipped
	   << " guard_skipped=" << g_diag_guard_skipped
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

// StartOverlook(): the single static embedding entry (OverlookEntry.h).
// Body extracted byte-for-byte from the old GUI_APP_MAIN block -- CLI
// dispatch, loader boot, GUI event loop and teardown included unchanged.
namespace Overlook {

void StartOverlook() {
	//GenerateNets();
	WriteKeepalive();

	ScanNoAskDialogs();   // automation gate flag -- read before ANY dialog source can fire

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
	
	// Shared batch engine (src/OverlookCore/BatchEngine.cpp, extracted
	// 2026-12-24): the command-line scanner, the early headless-mode dispatch
	// chain and the runtime-streaming switch now live ONCE in the core pkg and
	// the console CLI binary drives the exact same functions. Nothing below
	// duplicates that walk; only GUI-shape work (loader window, -diag render,
	// post-init -seedsubm1/-ondemand probes) stays here.
	const Vector<String>& args = CommandLine();
	BatchArgs ba;
	ScanBatchArgs(args, ba);
	// Early headless modes (venues/codecbench/l1bench/v2*/subm1*/s1rec/
	// s1derive/winpolicy/scratchbench/indcache/orderroute/viewbound/
	// mergereceipt/hstinfo/extremumtest): pure file/compute work, no System --
	// identical dispatch table regardless of which binary launched us.
	if (RunHeadlessModes(ba))
		return;
	DisableCachingForBatch(ba);

	{
		LoaderWindow loader;
		// Batch modes (-import / -merge / download-only) run their phases
		// INSIDE the loader thread so the progress bar/label stay visible for
		// the whole run; the window closes (or ExitProcess takes over for
		// -import) only when the work is done. GUI launches keep the legacy
		// init-only behavior exactly.
		loader.cli_stages = (Config::import_data || ba.mergemode || Config::use_internet_m1_data);
		loader.ba_ptr = &ba;
		g_loader_window = &loader;
		SetLoaderProgressHook(GuiLoaderProgress);   // core-pkg dispatcher -> this window
		loader.Start();
		loader.Run();
		while (!loader.finished) Sleep(100);
		g_loader_window = nullptr;
		SetLoaderProgressHook(nullptr);
		if (loader.fail) return;
		// -import exits the process itself (teardown-stall workaround inside
		// the worker); -merge and download-only finish inside the worker too
		// (Deinit + ShutdownThreads ran there) -- nothing left to do here.
		if (loader.cli_done) return;

		// TEMP(diag): headless chart render diagnostic; writes rects file then exits.
		if (!ba.diag_spec.IsEmpty()) {
			ChartDiagRun(ba.diag_spec);
			GetSystem().Deinit();
			Thread::ShutdownThreads();
			return;
		}

		// #29 phase 2 stage B: class-B sub-M1 -> chart-cache materializer.
		// MUST run here -- symbol table and runtime cache-dir suffixes only
		// exist after the loader finished init (early dispatch resolved zero
		// symbols and refused every store by name). Same teardown discipline
		// as every other early-return CLI path.
		if (ba.seedsubm1mode) {
			SeedSubm1Run(ba.seedsubm1_tokens);
			GetSystem().Deinit();
			Thread::ShutdownThreads();
			return;
		}

		// -ondemand: headless drive of the CreateCore sub-minute materialization
		// hook (same post-loader placement requirement as -seedsubm1: symbol
		// table + runtime cache suffixes must exist first). Same teardown.
		if (ba.ondemandmode) {
			OnDemandProbeRun(ba.ondemand_tokens);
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

	// Loader scope done -> CtrlCore's own panic-box installer has run; now
	// (re)place ours so Panic()/asserts honor -noaskdialogs for the whole
	// main session. Unflagged runs keep the stock Win32PanicMessageBox box.
	if (sNoAskDialogs)
		InstallPanicMessageBox(&OuluNoAskPanicBox);

	try {
		::Overlook::Overlook& ol = GetOverlook();
		ol.OpenMain();
		Ctrl::EventLoop();
		ol.Deinit();
	}
	catch (::Overlook::UserExc e) {
		if (sNoAskDialogs) Cerr() << "user_exc(nodialog): " << e << "\n"; else PromptOK(e);
	}
	catch (Exc e) {
		if (sNoAskDialogs) Cerr() << "exc(nodialog): " << e << "\n"; else PromptOK(e);
	}
	catch (::Overlook::ConfExc e) {
		if (sNoAskDialogs) Cerr() << "conf_exc(nodialog): " << e << "\n"; else PromptOK(e);
	}
	catch (...) {
		if (sNoAskDialogs) Cerr() << "unknown_exc(nodialog)\n"; else PromptOK("Unknown error");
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
