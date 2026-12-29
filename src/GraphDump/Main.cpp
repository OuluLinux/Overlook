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
//   GraphDump SYM,TF,OUT.png [--log LOG.txt] [--stats STATS.txt] [--size WxH] [--demo]
//
//   SYM, TF     broker symbol or numeric id; timeframe name (M1/M5/H1...) or id
//   OUT.png     image output (PNGEncoder)
//   --log F     verbose draw-command trace (one line per primitive)
//   --stats F   machine-readable paint census (Seppo 2026-12-25: "the cmd should
//               be exportable with cli params" -- counts/colors/bboxes/
//               out-of-pane anomalies/text inventory, computed during painting)
//   --size WxH  virtual pane size (default 1920x1080, matches the old -diag)
//   --demo      seed demo_fibo/demo_trend objects via the ChartObjects facade
//               before rendering (proves facade -> store -> paint end-to-end;
//               objects persist to tmp\chart-objects-<sym>-<tf>.obj just like
//               menu-inserted ones)
//   --ops F     G5d: headless exercise of the string-keyed MQL binding
//               dispatcher (every op + typed round-trip + refusals, PASS/FAIL
//               log; rc=1 on any unexpected verdict)
//   --findmetaeditor
//               G6 task 042: locate MetaEditor.exe through the core seam's
//               three-stage search (config override -> terminal folders ->
//               PATH) and print FOUND <path> or NOT FOUND <named reasons>.
//               Locate-only: never launches anything. Exits without needing
//               a SYM,TF,OUT triple; rc=0 found, rc=1 refused.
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
#include <OverlookGraph/ObjectBinding.h>   // G5d string-keyed script dispatcher
#include <OverlookCore/ExternalEditor.h>   // G6 task 042: MetaEditor handoff seam
                                           // (its --findmetaeditor probe locates
                                           // without launching -- no GUI needed)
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

	// ---- --stats accumulators (Seppo 2026-12-25: the command list must be
	// EXPORTABLE with cli params -- stats ride the same paint pass so no
	// post-processing tool is needed). Counts ALWAYS advance, --log or not.
	int wx = 0, wy = 0;                      // pane size copy for OOB tests
	int rx_lo = INT_MAX, ry_lo = INT_MAX, rx_hi = INT_MIN, ry_hi = INT_MIN;  // rect bbox
	int lx_lo = INT_MAX, ly_lo = INT_MAX, lx_hi = INT_MIN, ly_hi = INT_MIN;  // line bbox
	int tx_lo = INT_MAX, ty_lo = INT_MAX, tx_hi = INT_MIN, ty_hi = INT_MIN;  // text bbox
	int n_oop = 0;                           // out-of-pane primitives (anomalies)
	// Color histogram as PARALLEL vectors: this fork's Index<> template does not
	// take <key,value> pairs and Map<> does not exist at all (verified API gaps);
	// dozens of distinct rgbs make the linear scan irrelevant.
	Vector<String> col_keys;
	Vector<int>    col_vals;
	Vector<String> text_list;                // every TEXT op (capped), for label audits
	Vector<String> oop_samples;              // first OOB ops verbatim (capped)

	void BumpColor(const String& key) {
		for (int i = 0; i < col_keys.GetCount(); i++) {
			if (col_keys[i] == key) {
				col_vals[i]++;
				return;
			}
		}
		col_keys.Add(key);
		col_vals.Add(1);
	}

	enum { kTextCap = 600, kOopCap = 40 };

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
	// Out-of-pane test: any corner/endpoint beyond the virtual window is
	// worth flagging -- candle bodies stay inside, so hits here are chrome
	// markers, clamping bugs or genuinely stray geometry.
	static String OobFlags(bool left, bool top, bool right, bool bot) {
		String f;
		if (left)  f += "L";
		if (top)   f += "T";
		if (right) f += "R";
		if (bot)   f += "B";
		return f;
	}
	void NoteOop(const String& line) {
		n_oop++;
		if (oop_samples.GetCount() < kOopCap)
			oop_samples.Add(line);
	}

public:
	TraceDraw(Size sz, FileOut* o) : SImageDraw(sz), out(o) {
		wx = sz.cx; wy = sz.cy;
	}

	int Ops() const {return n_ops;}
	int OobTotal() const {return n_oop;}
	String Census() const {
		return Format("ops=%d rect=%d line=%d text=%d shape=%d",
		              n_ops, n_rect, n_line, n_text, n_shape);
	}

	// Log-line discipline (hit 2026-12-25): numbers go through String streaming
	// FIRST, FileOut receives a finished String -- never raw FileOut<<numeric
	// (binary writes), never one multi-conversion Format() carrying every field
	// (a %d slot printed EMPTY mid-stream once, breaking machine parsing of an
	// otherwise perfect trace line: '#N LINE x1=.. y1=.. x2=.. y2=<empty> ..').
	// Per-field concatenation keeps every line parseable whatever one value does.
	virtual void DrawRectOp(int x, int y, int cx, int cy, Color color) override {
		String rgb = Rgb(color);
		String s;
		s << "#" << (++n_ops) << " RECT x=" << x << " y=" << y
		  << " w=" << cx << " h=" << cy << " rgb=" << rgb;
		if (out && out->IsOpen())
			*out << s;
		BumpColor(rgb);
		if (x < rx_lo) rx_lo = x;
		if (y < ry_lo) ry_lo = y;
		if (x + cx > rx_hi) rx_hi = x + cx;
		if (y + cy > ry_hi) ry_hi = y + cy;
		bool lft = x < 0, tp = y < 0, rt = x + cx > wx, bt = y + cy > wy;
		if (lft || tp || rt || bt)
			NoteOop(s + " oob=" + OobFlags(lft, tp, rt, bt));
		End();
		SImageDraw::DrawRectOp(x, y, cx, cy, color);
		n_rect++;
	}
	virtual void DrawLineOp(int x1, int y1, int x2, int y2, int width, Color color) override {
		String rgb = Rgb(color);
		String s;
		s << "#" << (++n_ops) << " LINE x1=" << x1 << " y1=" << y1
		  << " x2=" << x2 << " y2=" << y2 << " width=" << width << " rgb=" << rgb;
		if (out && out->IsOpen())
			*out << s;
		BumpColor(rgb);
		if (x1 < lx_lo) lx_lo = x1;  if (x2 < lx_lo) lx_lo = x2;
		if (y1 < ly_lo) ly_lo = y1;  if (y2 < ly_lo) ly_lo = y2;
		if (x1 > lx_hi) lx_hi = x1;  if (x2 > lx_hi) lx_hi = x2;
		if (y1 > ly_hi) ly_hi = y1;  if (y2 > ly_hi) ly_hi = y2;
		bool lft = x1 < 0 || x2 < 0, tp = y1 < 0 || y2 < 0;
		bool rt = x1 > wx || x2 > wx, bt = y1 > wy || y2 > wy;
		if (lft || tp || rt || bt)
			NoteOop(s + " oob=" + OobFlags(lft, tp, rt, bt));
		End();
		SImageDraw::DrawLineOp(x1, y1, x2, y2, width, color);
		n_line++;
	}
	virtual void DrawTextOp(int x, int y, int angle, const wchar* text, Font font,
	                        Color ink, int n, const int* dx) override {
		String rgb = Rgb(ink);
		String s;
		s << "#" << (++n_ops) << " TEXT x=" << x << " y=" << y
		  << " angle=" << angle << " ink=" << rgb << " len=" << n
		  << " text=\"" << Ascii(text) << "\"";
		if (out && out->IsOpen())
			*out << s;
		BumpColor(rgb);
		if (x < tx_lo) tx_lo = x;
		if (y < ty_lo) ty_lo = y;
		if (x > tx_hi) tx_hi = x;
		if (y > ty_hi) ty_hi = y;
		if (text_list.GetCount() < kTextCap)
			text_list.Add(AsString(x) + "," + AsString(y) + "  " + Ascii(text));
		bool lft = x < 0, tp = y < 0, rt = x > wx, bt = y > wy;
		if (lft || tp || rt || bt)
			NoteOop(s + " oob=" + OobFlags(lft, tp, rt, bt));
		End();
		SImageDraw::DrawTextOp(x, y, angle, text, font, ink, n, dx);
		n_text++;
	}
	virtual void DrawEllipseOp(const Rect& r, Color color, int pen, Color pencolor) override {
		String rgb = Rgb(color);
		String s;
		s << "#" << (++n_ops) << " ELLIPSE rect=" << r.left << "," << r.top << ","
		  << r.right << "," << r.bottom << " pen=" << pen << " rgb=" << rgb;
		if (out && out->IsOpen())
			*out << s;
		BumpColor(rgb);
		bool lft = r.left < 0, tp = r.top < 0, rt = r.right > wx, bt = r.bottom > wy;
		if (lft || tp || rt || bt)
			NoteOop(s + " oob=" + OobFlags(lft, tp, rt, bt));
		End();
		SImageDraw::DrawEllipseOp(r, color, pen, pencolor);
		n_shape++;
	}
	virtual void DrawArcOp(const Rect& rc, Point start, Point end, int width, Color color) override {
		String rgb = Rgb(color);
		String s;
		s << "#" << (++n_ops) << " ARC rect=" << rc.left << "," << rc.top << ","
		  << rc.right << "," << rc.bottom << " width=" << width << " rgb=" << rgb;
		if (out && out->IsOpen())
			*out << s;
		BumpColor(rgb);
		bool lft = rc.left < 0, tp = rc.top < 0, rt = rc.right > wx, bt = rc.bottom > wy;
		if (lft || tp || rt || bt)
			NoteOop(s + " oob=" + OobFlags(lft, tp, rt, bt));
		End();
		SImageDraw::DrawArcOp(rc, start, end, width, color);
		n_shape++;
	}
	virtual void DrawPolyPolylineOp(const Point* vertices, int vertex_count,
	                                const int* counts, int count_count,
	                                int width, Color color, Color doxor) override {
		String rgb = Rgb(color);
		int fx = vertex_count > 0 ? vertices[0].x : 0;
		int lx = vertex_count > 0 ? vertices[vertex_count - 1].x : 0;
		String s;
		s << "#" << (++n_ops) << " POLYLINE verts=" << vertex_count
		  << " span=" << fx << ".." << lx << " width=" << width << " rgb=" << rgb;
		if (out && out->IsOpen())
			*out << s;
		BumpColor(rgb);
		bool lft = fx < 0 || lx < 0, rt = fx > wx || lx > wx;
		if (lft || rt)
			NoteOop(s + " oob=" + OobFlags(lft, false, rt, false));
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
		String rgb = Rgb(color);
		String s;
		s << "#" << (++n_ops) << " POLYGON verts=" << vertex_count
		  << " width=" << width << " rgb=" << rgb;
		if (out && out->IsOpen())
			*out << s;
		BumpColor(rgb);
		End();
		SImageDraw::DrawPolyPolyPolygonOp(vertices, vertex_count, subpolygon_counts, scc,
		                                  disjunct_polygon_counts, dpcc, color, width,
		                                  outline, pattern, doxor);
		n_shape++;
	}

	// ---- stats export (--stats FILE): machine-readable census of the paint
	// pass computed DURING rendering, so no post-processing tool is needed.
	// Payload is built as Strings only (FileOut receives Strings: text-safe).
	bool WriteStats(const String& path, const String& spec) {
		FileOut fo(path);
		if (!fo.IsOpen())
			return false;
		String s;
		s << "# GraphDump stats " << spec << "\n";
		s << "pane " << wx << "x" << wy << "\n";
		s << "census ops=" << n_ops << " rect=" << n_rect << " line=" << n_line
		  << " text=" << n_text << " shape=" << n_shape << "\n";
		for (int i = 0; i < col_keys.GetCount(); i++)
			s << "color " << col_keys[i] << " count=" << col_vals[i] << "\n";
		if (n_rect)
			s << "rect_bbox x=" << rx_lo << ".." << rx_hi << " y=" << ry_lo << ".." << ry_hi << "\n";
		if (n_line)
			s << "line_bbox x=" << lx_lo << ".." << lx_hi << " y=" << ly_lo << ".." << ly_hi << "\n";
		if (n_text)
			s << "text_bbox x=" << tx_lo << ".." << tx_hi << " y=" << ty_lo << ".." << ty_hi << "\n";
		s << "out_of_pane total=" << n_oop
		   << (n_oop > (int)oop_samples.GetCount() ? " (samples below)" : "") << "\n";
		for (int i = 0; i < oop_samples.GetCount(); i++)
			s << "oob " << oop_samples[i] << "\n";
		s << "texts (" << text_list.GetCount() << ")\n";
		for (int i = 0; i < text_list.GetCount(); i++)
			s << "text " << text_list[i] << "\n";
		fo << s;
		fo.Close();
		return true;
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
	// G5c channels group -- one instance per leaf so the trace/stats census
	// proves every new paint branch contributes primitives off-screen. Anchors
	// mirror the retrace swing (same real window); equidistant gets its third
	// anchor as a perpendicular offset from the midline midpoint.
	ChartObjects::Delete(sym, tf, "demo_chan_fibo");
	ChartObjects::Create(sym, tf, "demo_chan_fibo", OBJ_FIBO_CHANNEL, ta, p_lo, tb, p_hi);
	ChartObjects::Delete(sym, tf, "demo_chan_lr");
	ChartObjects::Create(sym, tf, "demo_chan_lr", OBJ_REGRESSION_CHANNEL, ta, p_lo, tb, p_hi);
	ChartObjects::Delete(sym, tf, "demo_chan_sd");
	ChartObjects::Create(sym, tf, "demo_chan_sd", OBJ_STDDEV_CHANNEL, ta, p_lo, tb, p_hi);
	ChartObjects::Delete(sym, tf, "demo_chan_eq");
	ChartObjects::Create(sym, tf, "demo_chan_eq", OBJ_EQUIDISTANT_CHANNEL, ta, p_lo, tb, p_hi);
	int64 tm = (ta + tb) / 2;
	double pm = (p_lo + p_hi) / 2;
	ChartObjects::SetDouble(sym, tf, "demo_chan_eq", ChartObjects::PROP_TIME3, (double)tm);
	ChartObjects::SetDouble(sym, tf, "demo_chan_eq", ChartObjects::PROP_PRICE3, pm * 1.01);
	// G5c gann group -- single-pivot family; pivot at the mid-swing point so all
	// three lattices radiate over the painted window.
	int64 tg = ref - (int64)120 * period;
	double pg = (p_hi + p_lo) / 2;
	ChartObjects::Delete(sym, tf, "demo_gann_line");
	ChartObjects::Create(sym, tf, "demo_gann_line", OBJ_GANN_LINE, tg, pg);
	ChartObjects::Delete(sym, tf, "demo_gann_fan");
	ChartObjects::Create(sym, tf, "demo_gann_fan", OBJ_GANN_FAN, tg, pg);
	ChartObjects::Delete(sym, tf, "demo_gann_grid");
	ChartObjects::Create(sym, tf, "demo_gann_grid", OBJ_GANN_GRID, tg, pg);
	// G5c remaining Fibonacci leaves -- fan/arcs share the retrace pivot pair,
	// expansion needs its projection origin a2 past a1, time zones reuse the swing.
	ChartObjects::Delete(sym, tf, "demo_fibo_fan");
	ChartObjects::Create(sym, tf, "demo_fibo_fan", OBJ_FIBO_FAN, ta, p_lo, tb, p_hi);
	ChartObjects::Delete(sym, tf, "demo_fibo_arc");
	ChartObjects::Create(sym, tf, "demo_fibo_arc", OBJ_FIBO_ARC, ta, p_lo, tb, p_hi);
	ChartObjects::Delete(sym, tf, "demo_fibo_exp");
	ChartObjects::Create(sym, tf, "demo_fibo_exp", OBJ_FIBO_EXPANSION, ta, p_lo, tb, p_hi);
	int64 t4 = tb + (int64)40 * period;
	ChartObjects::SetDouble(sym, tf, "demo_fibo_exp", ChartObjects::PROP_TIME3, (double)t4);
	ChartObjects::SetDouble(sym, tf, "demo_fibo_exp", ChartObjects::PROP_PRICE3, p_hi);
	ChartObjects::Delete(sym, tf, "demo_tzones");
	ChartObjects::Create(sym, tf, "demo_tzones", OBJ_TIME_ZONES, ta, p_lo, tb, p_hi);
	Cout() << "demo objects seeded: demo_fibo " << FormatDoubleFix(p_hi, 5)
	       << ".." << FormatDoubleFix(p_lo, 5)
	       << " + trend + 4 channels + 3 gann + fibo remainder\n";
}

static void PrintUsage() {
	Cout() << "usage: GraphDump SYM,TF,OUT.png [--log LOG.txt] [--stats STATS.txt]"
	          " [--size WxH] [--demo] [--ops OPS.txt]\n"
	       << "  SYM,TF   symbol + timeframe (names or ids)\n"
	       << "  OUT.png  PNG output path\n"
	       << "  --log    verbose draw-command trace file (one line per primitive)\n"
	       << "  --stats  machine-readable paint census: counts, colors, bboxes,\n"
	       << "          out-of-pane anomaly samples, full text inventory\n"
	       << "  --demo   seed demo_fibo/demo_trend via the facade first\n"
	       << "  --ops    run the G5d script-binding exercise THROUGH the string-keyed\n"
	       << "           dispatcher (ObjScriptRun) and log every op + PASS/FAIL to\n"
	       << "           OPS.txt; leaves the store EMPTY by design (last ops are\n"
	       << "           deletes) -- do not combine with --demo expectations\n"
	       << "  --findmetaeditor\n"
	       << "          G6: locate MetaEditor.exe via the core seam (config override ->\n"
	       << "          terminal folders -> PATH); prints FOUND/NOT FOUND and exits -- no\n"
	       << "          SYM,TF,OUT triple needed, nothing is launched\n";
}

// ---- G6 headless locate probe -------------------------------------------------
// Proves the ExternalEditor seam's search order WITHOUT a GUI or a launch:
// whatever stage hits first (config ini override, %APPDATA% terminal scan with
// the registry-default venue first, PATH probe) either yields FOUND <path> or
// a NOT FOUND line carrying the named reason chain. The seam itself logs each
// refusal via Cerr/ReleaseLog; this probe adds only the one-line verdict.
static void RunFindMetaEditor() {
	String why;
	String path = FindMetaEditorPath(why);
	if (!path.IsEmpty())
		Cout() << "FOUND metaeditor: " << path << "\n";
	else
		Cout() << "NOT FOUND metaeditor: "
		        << (why.IsEmpty() ? "(no reason given)" : why) << "\n";
	SetExitCode(path.IsEmpty() ? 1 : 0);
}

// ---- G5d headless exercise ---------------------------------------------------
// Proves the MQL-facing binding end-to-end WITHOUT the GUI: every operation of
// the stable string protocol (ObjectBinding.h) gets driven against the real
// facade -- create across ALL shipped object types (incl. the three G5c
// groups), typed set/get round-trips, MT4-style OBJPROP_ alias keys, rename
// uniqueness, malformed-input refusals, enumeration, deletes. Each step logs
// its operand vector, the boolean verdict, produced result lines and a
// PASS/FAIL marker against the EXPECTED verdict -- a regression in the
// dispatcher or facade shows up here before any external script sees it.
static void OpsStep(FileOut& fo, const Vector<String>& op, bool expect,
                    int& pass, int& fail) {
	Vector<String> res;
	bool ok = ObjScriptRun(op, res);
	String line;
	line << (ok == expect ? "[PASS] " : "[FAIL] ");
	line << "op=" << Join(op, " ");
	line << " => " << (ok ? "true" : "false");
	for (int i = 0; i < res.GetCount(); i++)
		line << " | " << res[i];
	if (ok == expect) pass++; else fail++;
	fo << line << "\n";
	Cout() << line << "\n";
}

#ifndef PLATFORM_WIN32
// Console replacement for the GTK panic box on POSIX -- see the teardown
// comment in CONSOLE_APP_MAIN for why (exit-time leak-audit panic otherwise
// dialog-blocks through kdialog with a dead CommandLine()).
static void GdConsolePanicBox(const char *title, const char *text) {
	Cerr() << (title ? title : "") << ": " << (text ? text : "") << "\n";
}
#endif

static bool RunOpsExercise(const String& syms, const String& tfs, int period,
                           const String& path) {
	FileOut fo(path);
	if (!fo.IsOpen()) {
		Cerr() << "cannot open ops file: " << path << "\n";
		return false;
	}
	int pass = 0, fail = 0;
	fo << "# G5d binding exercise " << syms << "," << tfs
	   << " period=" << period << "s\n";

	// Anchor epoch: host-clock reference floored to the period boundary, same
	// synthetic-time model the demo uses (ChartObjects.h provenance caveat).
	int64 ref = ObjectsRefTime(period);
	int64 tA = ref - 200 * period;
	double pLo = 1.10, pHi = 1.20;   // exercise geometry is data-independent

	// --- lifecycle basics ------------------------------------------------------
	{ Vector<String> o; o.Add("deleteall"); o.Add(syms); o.Add(tfs);
	  OpsStep(fo, o, true, pass, fail); }
	{ Vector<String> o; o.Add("total"); o.Add(syms); o.Add(tfs);
	  OpsStep(fo, o, true, pass, fail); }

	// --- create coverage: EVERY shipped type id, tier-1 through G5c ----------
	// id numbers are the stable script-facing contract (Common.h enum order);
	// ObjectTypeName gives the human label for the report line.
	static const int kTypes[] = {
		OBJ_VLINE, OBJ_HLINE, OBJ_TREND, OBJ_RAY, OBJ_SEGMENT, OBJ_RECTANGLE,
		OBJ_TRIANGLE, OBJ_ELLIPSE, OBJ_TEXT, OBJ_ARROW_UP, OBJ_ARROW_DOWN,
		OBJ_MARK_THUMBS_UP, OBJ_MARK_THUMBS_DOWN, OBJ_MARK_STOP, OBJ_MARK_CHECK,
		OBJ_PRICE_LABEL_LEFT, OBJ_PRICE_LABEL_RIGHT,
		OBJ_FIBO_RETRACE,
		OBJ_FIBO_CHANNEL, OBJ_REGRESSION_CHANNEL, OBJ_EQUIDISTANT_CHANNEL,
		OBJ_STDDEV_CHANNEL,
		OBJ_GANN_LINE, OBJ_GANN_FAN, OBJ_GANN_GRID,
		OBJ_FIBO_EXPANSION, OBJ_FIBO_FAN, OBJ_FIBO_ARC, OBJ_TIME_ZONES
	};
	int created = 0;
	for (int i = 0; i < (int)(sizeof(kTypes)/sizeof(kTypes[0])); i++) {
		String nm = AsString("ex_") + AsString(i);
		Vector<String> o;
		o.Add("create"); o.Add(syms); o.Add(tfs); o.Add(nm);
		o.Add(AsString((int)kTypes[i]));   // unnamed-enum types need the int cast for AsString
		o.Add(AsString((long long)tA)); o.Add(AsString(pLo));
		o.Add(AsString((long long)(tA + 100 * period))); o.Add(AsString(pHi));
		OpsStep(fo, o, true, pass, fail);
		created++;
	}
	{ Vector<String> o; o.Add("total"); o.Add(syms); o.Add(tfs);
	  OpsStep(fo, o, true, pass, fail); }

	// --- enumeration by integer index -----------------------------------------
	for (int i = 0; i < created && i < 3; i++) {
		Vector<String> o;
		o.Add("name"); o.Add(syms); o.Add(tfs); o.Add(AsString(i));
		OpsStep(fo, o, true, pass, fail);
	}

	// --- typed set/get round-trips (short key AND OBJPROP_ alias) ------------
	struct PropCase { const char *key; const char *val; };
	static const PropCase kProps[] = {
		{ "time1",  "2600000000" },      // > int32 max: proves the double epoch route
		{ "price1", "1.23456" },
		{ "color",  "16711680" },        // 0xFF0000 red, exact-int round-trip
		{ "style",  "2" },
		{ "width",  "3" },
		{ "text",   "exercise caption" },
		{ "show",   "0" },
		{ "selectable", "0" },
		{ "objprop_time2", "2700000000" },  // MT4 spelling accepted identically
		{ "OBJPROP_COLOR_BG", "255" },      // casing folded too
	};
	for (int i = 0; i < (int)(sizeof(kProps)/sizeof(kProps[0])); i++) {
		Vector<String> so;
		so.Add("set"); so.Add(syms); so.Add(tfs); so.Add("ex_0");
		so.Add(kProps[i].key); so.Add(kProps[i].val);
		OpsStep(fo, so, true, pass, fail);
		Vector<String> go;
		go.Add("get"); go.Add(syms); go.Add(tfs); go.Add("ex_0");
		go.Add(kProps[i].key);
		OpsStep(fo, go, true, pass, fail);
	}

	// --- rename + uniqueness refusal ------------------------------------------
	{ Vector<String> o;
	  o.Add("set"); o.Add(syms); o.Add(tfs); o.Add("ex_1");
	  o.Add("name"); o.Add("renamed_one");
	  OpsStep(fo, o, true, pass, fail); }
	{ Vector<String> o;   // collision: renaming onto an EXISTING name must refuse
	  o.Add("set"); o.Add(syms); o.Add(tfs); o.Add("renamed_one");
	  o.Add("name"); o.Add("ex_2");
	  OpsStep(fo, o, false, pass, fail); }

	// --- malformed-input refusals ----------------------------------------------
	{ Vector<String> o;   // half anchor pair (T1 without P1)
	  o.Add("create"); o.Add(syms); o.Add(tfs); o.Add("ex_bad");
	  o.Add(AsString((int)OBJ_TREND)); o.Add(AsString((long long)tA));
	  OpsStep(fo, o, false, pass, fail); }
	{ Vector<String> o;   // unknown property key
	  o.Add("get"); o.Add(syms); o.Add(tfs); o.Add("ex_0"); o.Add("nosuchprop");
	  OpsStep(fo, o, false, pass, fail); }
	{ Vector<String> o;   // trailing-junk numeric value must NOT silently pass
	  o.Add("set"); o.Add(syms); o.Add(tfs); o.Add("ex_0");
	  o.Add("width"); o.Add("12abc");
	  OpsStep(fo, o, false, pass, fail); }
	{ Vector<String> o;   // unresolvable symbol
	  o.Add("total"); o.Add("ZZZNOSUCHSYM"); o.Add(tfs);
	  OpsStep(fo, o, false, pass, fail); }
	{ Vector<String> o;   // missing object
	  o.Add("delete"); o.Add(syms); o.Add(tfs); o.Add("ex_nobody");
	  OpsStep(fo, o, false, pass, fail); }
	{ Vector<String> o;   // unknown operation word
	  o.Add("frobnicate"); o.Add(syms); o.Add(tfs); o.Add("x"); o.Add("y");
	  OpsStep(fo, o, false, pass, fail); }

	// --- teardown ----------------------------------------------------------------
	{ Vector<String> o; o.Add("delete"); o.Add(syms); o.Add(tfs); o.Add("ex_0");
	  OpsStep(fo, o, true, pass, fail); }
	{ Vector<String> o; o.Add("deleteall"); o.Add(syms); o.Add(tfs);
	  OpsStep(fo, o, true, pass, fail); }
	{ Vector<String> o; o.Add("total"); o.Add(syms); o.Add(tfs);
	  OpsStep(fo, o, true, pass, fail); }

	fo << "# SUMMARY pass=" << pass << " fail=" << fail
	   << (fail == 0 ? " ALL_OK" : " FAILURES_PRESENT") << "\n";
	fo.Close();
	Cout() << "ops exercise: pass=" << pass << " fail=" << fail
	       << (fail == 0 ? " ALL_OK" : " FAILURES_PRESENT")
	       << " -> " << path << "\n";
	return fail == 0;
}

CONSOLE_APP_MAIN {
#ifndef PLATFORM_WIN32
	// Clean-exit seam (task 044, live-diagnosed 2026-12-29 with gdb): the exit
	// leak audit PANICS + abort()s on ANY still-tracked block, and its listing
	// goes to a VppLog stream that is already torn down by then -- so the tool
	// could never reach console rc=0 on Linux while singletons/GTK-host-skin
	// residue stayed "live". allow_leak is decided at ALLOCATION time (thread-
	// local s_ignoreleaks checked in MemoryAllocSz_), so the ignore window must
	// OPEN before any of those allocations: whole-run whitelisting from here on.
	// Accepted trade-off: GraphDump trades heap-audit fidelity for deterministic
	// headless exit codes; genuine leak hunting belongs to a dedicated harness,
	// not to this render/ops diagnostic. Mirrors Core/App.cpp AppExit__'s
	// POSIX-only "Qt leaks on app exit..." precedent (that one lands too late
	// for CONSOLE_APP_MAIN shapes, which never route through AppExit__).
	MemoryIgnoreLeaksBegin();
#endif
	SetIniFile(GetOverlookFile("overlook.ini"));

	const Vector<String>& argv = CommandLine();   // fork: bind by ref (copy ctor deleted)
	String spec, log_path, stats_path, ops_path;
	Size win(1920, 1080);
	bool demo = false;
	bool find_metaeditor = false;
	for (int i = 0; i < argv.GetCount(); i++) {
		const String& t = argv[i];
		if (t == "--log" && i + 1 < argv.GetCount()) { log_path = argv[++i]; continue; }
		if (t == "--stats" && i + 1 < argv.GetCount()) { stats_path = argv[++i]; continue; }
		if (t == "--ops" && i + 1 < argv.GetCount()) { ops_path = argv[++i]; continue; }
		if (t.StartsWith("--size=")) {
			String wh = t.Mid(7);
			int x = wh.Find('x');
			if (x > 0)
				win = Size(ScanInt(wh.Left(x)), ScanInt(wh.Mid(x + 1)));
			continue;
		}
		if (t == "--demo") { demo = true; continue; }
		if (t == "--findmetaeditor") { find_metaeditor = true; continue; }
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

	// G6 probe mode: locate-only verdict, no symbol/triple/data boot needed.
	if (find_metaeditor) { RunFindMetaEditor(); return; }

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
	// Per-buffer resident counts: the render guards key off these, and imported
	// cores are known to carry MISMATCHED per-buffer lengths (storage task 037).
	{
		String bc;
		for (int j = 0; j < top->GetBufferCount(); j++) {
			if (j) bc += ",";
			bc += AsString(top->GetBuffer(j).GetCount());
		}
		Cout() << "buffer counts visible=" << top->GetVisibleCount()
		       << " total=" << top->GetBufferCount() << " [" << bc << "]\n";
	}

	if (demo)
		SeedDemoObjects(*top, sym, tf, period);

	// G5d binding exercise (--ops): drive the string-keyed dispatcher against
	// the real facade BEFORE rendering. It ends with deleteall by design, so a
	// combined --demo run renders an emptied store; that is why usage says not
	// to mix expectations. Failures set the exit code at the end.
	bool ops_ok = true;
	if (!ops_path.IsEmpty())
		ops_ok = RunOpsExercise(parts[0], parts[1], period, ops_path);

#ifndef PLATFORM_WIN32
	// Linux port (task 044): this fork's Ctrl stack reskins through the GTK3
	// host skin whenever ANY Ctrl-derived object is constructed (Chart ->
	// Splitter -> StyleDefault -> ReSkin), so Gtk_New aborts without a display.
	// Initialize exactly like the GUI entry (GUI_APP_MAIN) does; refuse
	// gracefully when no X is available instead of dumping core.
	static char *gd_argv[] = { (char *)"graphdump", nullptr };
	if (!InitGtkApp(1, gd_argv, nullptr)) {
		Cerr() << "GTK init failed (need DISPLAY/XAUTHORITY) -- refusing to render\n";
		GetSystem().Deinit();
		Thread::ShutdownThreads();
		SetExitCode(1);
		return;
	}
#endif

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

	// Stats export (--stats): census + colors + bboxes + out-of-pane anomalies,
	// computed during the paint pass. Report where it landed and how many ops
	// escaped the pane so anomalous renders are visible without opening files.
	// NOTE: never re-probe the written path with FileOut -- opening an existing
	// file write-mode TRUNCATES it (hit 2026-12-25: the first build's stats came
	// out 0 bytes because the "check" wiped them right after writing).
	if (!stats_path.IsEmpty()) {
		if (td.WriteStats(stats_path, parts[0] + "," + parts[1]))
			Cout() << "stats written (" << IntStr(td.Ops()) << " ops, "
			       << IntStr(td.OobTotal()) << " out-of-pane)\n";
		else
			Cerr() << "cannot open stats file: " << stats_path << "\n";
	}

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
#ifndef PLATFORM_WIN32
	// Teardown hang diagnosis 2026-12-29 (gdb, debug-full build): the hang was
	// NEVER a GTK deadlock -- at process exit() MemDiagCls::~MemDiagCls runs
	// MemoryDumpLeaks(), which PANICS("Heap leaks detected!") when anything is
	// still allocated. The fork's -noaskdialogs gate in PanicMessageBox cannot
	// help there: CommandLine()'s backing strings are already destroyed by then
	// (static destruction order -- verified live via gdb showing "FreeFree"
	// sentinels), so sOuluNoAskDialogs() reads freed memory and falls through
	// to CtrlCore's GTK box -> system("kdialog --error ...") blocks forever.
	// Two POSIX-only seams fix the console rc, both mirroring existing fork
	// precedent rather than new policy:
	//  (a) InstallPanicMessageBox(&...console box...) replaces the dialog box
	//      for ANY panic this tool can raise from here on (install AFTER the
	//      reskin has happened -- CtrlCore installs its own on first window
	//      creation and would otherwise overwrite an earlier one).
	//  (b) The leak-audit whitelist itself lives at the TOP of main: allow_leak
	//      is decided at ALLOCATION time (thread-local flag in MemoryAllocSz_),
	//      so a late Begin cannot retire blocks already tracked -- verified live
	//      (rc=133 SIGTRAP from Panic's abort with the late call). See the
	//      MemoryIgnoreLeaksBegin comment at the entry point.
	InstallPanicMessageBox(&GdConsolePanicBox);
	// Mirror GUI_APP_MAIN's exit sequence (task 044): without CloseTopCtrls +
	// ExitGtkApp the GTK-side cleanup deadlocks after Deinit (panic box fires
	// looking for kdialog/gxmessage) -- render output is already on disk by here.
	Ctrl::CloseTopCtrls();
	ExitGtkApp();
#endif
	GetSystem().Deinit();
	Thread::ShutdownThreads();
	SetExitCode(ops_ok ? 0 : 1);   // G5d exercise failures surface as rc=1
}