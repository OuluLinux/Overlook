// GraphDump -- headless graph-dump tool (Seppo 2026-12-25): "add cli commands
// for dumping graphs as images with verbose logging of draw commands ... a new
// CONSOLE_APP_MAIN headless program ... would prove that our code is properly
// factored." Builds against the middle-layer packages ONLY (OverlookGraph +
// OverlookCore + Draw/PNG encoder): no GUI methods, no windows, no dialogs.
// It drives the REAL GraphCtrl paint path (same code the GUI renders with)
// into an offscreen software surface, saves a PNG, and optionally writes one
// log line per draw primitive so object rendering can be verified numerically.
//
// Usage:
//   GraphDump SYM,TF,OUT.png [--log LOG.txt] [--size WxH] [--demo]
//
//   SYM, TF     broker symbol or numeric id; timeframe name (M1/M5/H1...) or id
//   OUT.png     image output (PNGEncoder)
//   --log F     verbose draw-command trace (one line per primitive)
//   --size WxH  virtual pane size (default 1920x1080, matches the old -diag)
//   --demo      seed demo_fibo/demo_trend objects via the ChartObjects facade
//               before rendering (proves facade -> store -> paint end-to-end;
//               objects persist to tmp\chart-objects-<sym>-<tf>.obj just like
//               menu-inserted ones)
//
// Run from the repo root so tmp\ paths (theme ini, object stores) match the
// GUI session's. Exit codes: 0 ok, 1 usage/boot/data failure. Teardown follows
// the standing CLI discipline (System::Deinit + ShutdownThreads or the process
// hangs in at-exit joins).

#include <Core/Core.h>
#include <OverlookCore/Common.h>
#include <OverlookCore/System.h>
#include <OverlookCore/BatchEngine.h>
#include <OverlookCore/DataBridge.h>
#include <OverlookGraph/ChartTheme.h>
#include <OverlookGraph/ChartObjects.h>
#include <OverlookGraph/Chart.h>
#include <OverlookGraph/GraphCtrl.h>
#include <Draw/Draw.h>           // pulls in SDraw.h (SImageDraw); never include
                                 // SDraw.h directly -- two Upp roots ship unguarded
                                 // copies and both would land in one TU (C2872)
#include <plugin/png/png.h>      // PNGEncoder

using namespace Upp;
using namespace Overlook;

// ---- Verbose draw-command tracer --------------------------------------------
// Subclasses the software rasterizer and overrides the primitive Ops that the
// GraphCtrl paint path actually reaches (DrawRect/DrawLine/DrawText/DrawEllipse/
// DrawPolyline/DrawPolygon all funnel into these *Op virtuals). Every command
// is logged BEFORE being rendered, so log lines map 1:1 onto painted pixels.
// NOTE (fork quirk): numbers must go through String formatting, never raw
// FileOut << numeric (that writes binary). Wide text degrades non-ASCII to '?'
// in the LOG only -- the image itself keeps full fidelity.
class TraceDraw : public SImageDraw {
	FileOut* out = NULL;
	int n_ops = 0, n_rect = 0, n_line = 0, n_text = 0, n_shape = 0;

	void End() {
		if (out && out->IsOpen())
			out->PutEol();
	}
	static String Ascii(const wchar* w) {
		String s;
		for (int i = 0; w[i]; i++)
			s += (w[i] >= 32 && w[i] < 127) ? (char)w[i] : '?';
		return s;
	}
	static String Rgb(Color c) {
		return "(" + AsString(c.GetR()) + "," + AsString(c.GetG()) + "," + AsString(c.GetB()) + ")";
	}

public:
	TraceDraw(Size sz, FileOut* o) : SImageDraw(sz), out(o) {}

	int Ops() const {return n_ops;}
	String Census() const {
		return Format("ops=%d rect=%d line=%d text=%d shape=%d",
		              n_ops, n_rect, n_line, n_text, n_shape);
	}

	virtual void DrawRectOp(int x, int y, int cx, int cy, Color color) override {
		if (out && out->IsOpen())
			*out << Format("#%d RECT x=%d y=%d w=%d h=%d rgb=%s",
			               ++n_ops, x, y, cx, cy, ~Rgb(color));
		End();
		SImageDraw::DrawRectOp(x, y, cx, cy, color);
		n_rect++;
	}
	virtual void DrawLineOp(int x1, int y1, int x2, int y2, int width, Color color) override {
		if (out && out->IsOpen())
			*out << Format("#%d LINE x1=%d y1=%d x2=%d y2=%d width=%d rgb=%s",
			               ++n_ops, x1, y1, x2, y2, width, ~Rgb(color));
		End();
		SImageDraw::DrawLineOp(x1, y1, x2, y2, width, color);
		n_line++;
	}
	virtual void DrawTextOp(int x, int y, int angle, const wchar* text, Font font,
	                        Color ink, int n, const int* dx) override {
		if (out && out->IsOpen())
			*out << Format("#%d TEXT x=%d y=%d angle=%d ink=%s len=%d text=\"%s\"",
			               ++n_ops, x, y, angle, ~Rgb(ink), n, ~Ascii(text));
		End();
		SImageDraw::DrawTextOp(x, y, angle, text, font, ink, n, dx);
		n_text++;
	}
	virtual void DrawEllipseOp(const Rect& r, Color color, int pen, Color pencolor) override {
		if (out && out->IsOpen())
			*out << Format("#%d ELLIPSE rect=%d,%d,%d,%d pen=%d rgb=%s",
			               ++n_ops, r.left, r.top, r.right, r.bottom, pen, ~Rgb(color));
		End();
		SImageDraw::DrawEllipseOp(r, color, pen, pencolor);
		n_shape++;
	}
	virtual void DrawArcOp(const Rect& rc, Point start, Point end, int width, Color color) override {
		if (out && out->IsOpen())
			*out << Format("#%d ARC rect=%d,%d,%d,%d width=%d rgb=%s",
			               ++n_ops, rc.left, rc.top, rc.right, rc.bottom, width, ~Rgb(color));
		End();
		SImageDraw::DrawArcOp(rc, start, end, width, color);
		n_shape++;
	}
	virtual void DrawPolyPolylineOp(const Point* vertices, int vertex_count,
	                                const int* counts, int count_count,
	                                int width, Color color, Color doxor) override {
		if (out && out->IsOpen()) {
			int fx = vertex_count > 0 ? vertices[0].x : 0;
			int lx = vertex_count > 0 ? vertices[vertex_count - 1].x : 0;
			*out << Format("#%d POLYLINE verts=%d span=%d..%d width=%d rgb=%s",
			               ++n_ops, vertex_count, fx, lx, width, ~Rgb(color));
		}
		End();
		SImageDraw::DrawPolyPolylineOp(vertices, vertex_count, counts, count_count,
		                               width, color, doxor);
		n_shape++;
	}
	virtual void DrawPolyPolyPolygonOp(const Point* vertices, int vertex_count,
	                                   const int* subpolygon_counts, int scc,
	                                   const int* disjunct_polygon_counts, int dpcc,
	                                   Color color, int width, Color outline,
	                                   uint64 pattern, Color doxor) override {
		if (out && out->IsOpen())
			*out << Format("#%d POLYGON verts=%d width=%d rgb=%s",
			               ++n_ops, vertex_count, width, ~Rgb(color));
		End();
		SImageDraw::DrawPolyPolyPolygonOp(vertices, vertex_count, subpolygon_counts, scc,
		                                  disjunct_polygon_counts, dpcc, color, width,
		                                  outline, pattern, doxor);
		n_shape++;
	}
};

// ---- Demo object seeding via the public facade --------------------------------
// Exercises the MQL-facing contract end-to-end: facade Create -> shared
// ObjStore -> persistence -> paint. Anchors derived from the loaded core's own
// extremes so the fibo spans a real recent swing.
static void SeedDemoObjects(Core& top, int sym, int tf, int period) {
	// Row counts are PER-BUFFER on imported cores (probed 2026-12-25: open=3730,
	// low=3635, high=3639, ... differ), so mirror GraphCtrl's defensive pattern
	// and clamp every access to the buffer's own GetCount() instead of trusting
	// one shared row count (that OOB read crashed the release build; symbolized
	// via dbg.exe through Buffer::GetUnsafe).
	if (top.GetBufferCount() < 3) {
		Cerr() << "demo: core has no price buffers, skipped\n";
		return;
	}
	int nlow = top.GetBuffer(1).GetCount(), nhigh = top.GetBuffer(2).GetCount();
	int n = Upp::min(nlow, nhigh);
	if (n < 260) {
		Cerr() << "demo: need >=260 bars (have " << n << "), skipped\n";
		return;
	}
	double p_hi = -DBL_MAX, p_lo = DBL_MAX;
	for (int j = n - 1 - 220; j <= n - 1 - 40; j++) {
		double h = top.GetBufferValue(2, j);
		double l = top.GetBufferValue(1, j);
		if (h > p_hi) p_hi = h;
		if (l < p_lo) p_lo = l;
	}
	if (!(p_hi > p_lo)) {           // degenerate/thin window: fixed synthetic swing
		p_hi = 1.2;
		p_lo = 1.1;
	}
	int64 ref = ObjectsRefTime(period);
	int64 ta = ref - (int64)220 * period;
	int64 tb = ref - (int64)40 * period;
	ChartObjects::Delete(sym, tf, "demo_fibo");
	ChartObjects::Create(sym, tf, "demo_fibo", OBJ_FIBO_RETRACE, ta, p_hi, tb, p_lo);
	ChartObjects::Delete(sym, tf, "demo_trend");
	ChartObjects::Create(sym, tf, "demo_trend", OBJ_TREND, ta, p_lo, tb, p_hi);
	Cout() << "demo objects seeded: demo_fibo " << FormatDoubleFix(p_hi, 5)
	       << ".." << FormatDoubleFix(p_lo, 5) << " + demo_trend\n";
}

static void PrintUsage() {
	Cout() << "usage: GraphDump SYM,TF,OUT.png [--log LOG.txt] [--size WxH] [--demo]\n"
	       << "  SYM,TF   symbol + timeframe (names or ids)\n"
	       << "  OUT.png  PNG output path\n"
	       << "  --log    verbose draw-command trace file\n"
	       << "  --demo   seed demo_fibo/demo_trend via the facade first\n";
}

CONSOLE_APP_MAIN {
	SetIniFile(GetOverlookFile("overlook.ini"));

	const Vector<String>& argv = CommandLine();   // fork: bind by ref (copy ctor deleted)
	String spec, log_path;
	Size win(1920, 1080);
	bool demo = false;
	for (int i = 0; i < argv.GetCount(); i++) {
		const String& t = argv[i];
		if (t == "--log" && i + 1 < argv.GetCount()) { log_path = argv[++i]; continue; }
		if (t.StartsWith("--size=")) {
			String wh = t.Mid(7);
			int x = wh.Find('x');
			if (x > 0)
				win = Size(ScanInt(wh.Left(x)), ScanInt(wh.Mid(x + 1)));
			continue;
		}
		if (t == "--demo") { demo = true; continue; }
		if (t == "--help" || t == "-h") { PrintUsage(); return; }
		// Legacy single-dash batch flags (-import, -internetdata ...) are already
		// consumed by ScanBatchArgs over the raw CommandLine; just ignore here.
		// Unknown double-dash options are user mistakes -- reject loudly.
		if (t.GetCount() > 1 && t[0] == '-' && t[1] == '-') {
			Cerr() << "unknown option: " << t << "\n";
			PrintUsage();
			SetExitCode(1);
			return;
		}
		if (t.GetCount() > 1 && t[0] == '-')
			continue;
		if (spec.IsEmpty())
			spec = t;
	}

	Vector<String> parts = Split(spec, ',');
	if (parts.GetCount() != 3 || parts[0].IsEmpty() || parts[1].IsEmpty() || parts[2].IsEmpty()) {
		PrintUsage();
		SetExitCode(1);
		return;
	}

	// Boot: identical shared sequence the console CLI/GUI loader use, phases
	// included -- so `GraphDump SYM,TF,out.png -import` ingests data/<SYM>/*.zip
	// first (that mode persists, Deinits and ExitProcess(0)s inside
	// BootAndRunPhases, never reaching the render below; rerun without -import
	// afterwards). With no batch flag set the phase block is a no-op. Name
	// resolution matches -diag.
	BatchArgs ba;
	ScanBatchArgs(argv, ba);
	String err = BootAndRunPhases(true, ba);
	if (!err.IsEmpty()) {
		Cerr() << "boot failed: " << err << "\n";
		SetExitCode(1);
		return;
	}
	int sym = -1, tf = -1;
	if (!ResolveSymTf(parts[0], parts[1], sym, tf)) {
		Cerr() << "unresolved symbol/timeframe: " << parts[0] << ", " << parts[1] << "\n";
		GetSystem().Deinit();
		Thread::ShutdownThreads();
		SetExitCode(1);
		return;
	}

	// Same core chain the GUI charts build; caches loaded, never re-stored.
	Core* top = GetSystem().CreateSingle(0, sym, tf, false);
	if (!top) {
		Cerr() << "CreateSingle returned null for " << parts[0] << "," << parts[1] << "\n";
		GetSystem().Deinit();
		Thread::ShutdownThreads();
		SetExitCode(1);
		return;
	}
	int period = Upp::max(1, top->GetSecondPeriod());
	DataBridge* db = dynamic_cast<DataBridge*>(top);
	Cout() << "core factory=" << top->GetFactory() << " sym=" << top->GetSymbol()
	       << " tf=" << top->GetTimeframe() << " bars=" << top->GetBars()
	       << " period=" << period << "s databridge=" << (db ? "yes" : "NO") << "\n";

	if (demo)
		SeedDemoObjects(*top, sym, tf, period);

	// Headless chart + graph: exactly what the GUI assembles, minus windows.
	Chart chart;
	chart.DiagSetSymbolTf(sym, tf);
	GraphCtrl& g = chart.AddGraph(Ptr<CoreIO>(db ? (CoreIO*)db : top));
	g.SetRect(Rect(0, 0, win.cx, win.cy));

	FileOut log(log_path);   // empty/unwritable path -> simply never opens
	if (!log_path.IsEmpty() && !log.IsOpen()) {
		Cerr() << "cannot open log file: " << log_path << "\n";
		log_path.Clear();
	}
	if (log.IsOpen())                   // FileOut is a VALUE here -- no * deref
		log << Format("# GraphDump trace %s,%s size=%dx%d\n",
		              parts[0], parts[1], win.cx, win.cy);

	TraceDraw td(Size(win.cx, win.cy), log.IsOpen() ? &log : NULL);
	g.RenderTo(td);
	if (log.IsOpen())
		log << "# DONE " << td.Census() << "\n";

	Image im = td;                      // SImageDraw::operator Image()
	if (!PNGEncoder().SaveFile(parts[2], im)) {
		Cerr() << "PNG save failed: " << parts[2] << "\n";
	}
	else {
		Cout() << "wrote " << parts[2] << " (" << im.GetSize().cx << "x" << im.GetSize().cy << ")\n";
	}
	String trace_tail = log_path.IsEmpty() ? String() : String(" -> ") + log_path;
	Cout() << "trace " << td.Census() << trace_tail << "\n";

	// Object census: what the shared store contributed to this render.
	ObjStore& st = chart.GetObjects();
	Cout() << "object store: " << st.GetCount() << " objects (" << ObjStore::PathFor(sym, tf) << ")\n";
	for (int k = 0; k < st.GetCount(); k++) {
		const ChartObject& co = st[k];
		String line = "  " + co.name + "  " + ChartObjects::ObjectTypeName(co.type)
		            + "  a0=(" + AsString((long long)co.a0.time) + "," + FormatDoubleFix(co.a0.price, 5) + ")"
		            + "  a1=(" + AsString((long long)co.a1.time) + "," + FormatDoubleFix(co.a1.price, 5) + ")";
		Cout() << line << "\n";
	}

	if (log.IsOpen())
		log.Close();
	GetSystem().Deinit();
	Thread::ShutdownThreads();
	SetExitCode(0);
}