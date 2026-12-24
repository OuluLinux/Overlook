#include "Overlook.h"        // required FIRST: establishes Upp/UPP namespaces (house rule)
#include "ViewBoundary.h"

namespace Overlook {

// ---------------------------------------------------------------------------
// P9 #34 point-quantized rendering boundary contract. Pure computation -- no
// IO beyond the audit file, no System, no paint touches. The module fixes ONLY
// the §9 boundary (typed-view requests + conversion semantics); GraphCtrl keeps
// painting doubles element-wise exactly as today until the graph overhaul lands
// its own API against this contract (§9: "this doc fixes only the boundary").
//
// Unit contracts (documented loudly because D-P9-34-2 makes them load-bearing):
//   * scale here is the STORAGE-side MULTIPLIER (CacheRowWriter convention:
//     price * scale -> int64 quantum, default x100000). This is the RECIPROCAL
//     of OrderRouter::InstrumentSpec.point_scale (point SIZE, e.g. 0.00001).
//     Never mix: multiplier == 1 / point_size.
//   * Dequantize divides by the sidecar-recorded scale verbatim -- D-P3-23-2
//     "never re-derived". The gate validates scale > 0 before any math runs.
// ---------------------------------------------------------------------------

const int64 ViewBoundary::kMaxSpanRows = 65536;   // cites CacheBudget MAX_SPAN_ROWS

int64 ViewBoundary::Quantize(double price, double scale) {
	// EXACTLY CacheRowWriter's formula (SubM1Store.h:177-181): round-half-AWAY-
	// FROM-zero. Truncation once lost a unit when price*scale landed a hair
	// below an integer tick (the recorded bug); half-away never does.
	double s = price * scale;
	return (int64)(s >= 0 ? s + 0.5 : s - 0.5);
}

double ViewBoundary::Dequantize(int64 q, double scale) {
	// The ONLY place quanta become doubles. scale is authoritative as recorded;
	// precondition scale > 0 validated upstream by AcquireView (garbage in,
	// garbage out -- documented, no hidden corrections).
	return (double)q / scale;
}

float ViewBoundary::ToPaintFloat(double price) {
	// The sanctioned double->float step, VT_FLOAT views only. Result feeds
	// paint/coordinate math ONLY -- narrowed floats must never flow back into
	// numeric-core comparisons (see header doctrine 1 / M25 trap in paint
	// clothing). No correction tricks: plain narrowing, bounded by the float
	// mantissa (~7 significant digits).
	return (float)price;
}

ViewBoundary::TypedView ViewBoundary::AcquireView(const TypedViewRequest& req) {
	TypedView v;
	v.vtype = req.vtype;
	v.lo = req.lo;
	v.hi = req.hi;
	v.scale = req.scale;

	// Identity first -- nothing downstream can name a source without it.
	if (req.store_key.IsEmpty()) {
		v.why = "refuse: request without store identity (key empty) -- nothing to view";
		ReleaseLog(v.why);
		return v;
	}

	// Doctrine 4 made structural: time is metadata, never payload. A typed
	// PRICE view requested over the time column refuses BY NAME (kTimeBuf
	// exemption enforced at the gate, not left to caller discipline).
	if (req.time_column) {
		v.why = "refuse: time column requested -- time is metadata, never payload "
		        "(no typed price view exists for it)";
		ReleaseLog(v.why);
		return v;
	}

	// Range sanity, quoting actual values.
	if (req.lo < 0 || req.hi < req.lo) {
		v.why = "refuse: invalid row range lo=" + IntStr64(req.lo) + " hi=" + IntStr64(req.hi) +
		        " (need 0 <= lo <= hi)";
		ReleaseLog(v.why);
		return v;
	}
	int64 span = req.hi - req.lo + 1;
	if (span > kMaxSpanRows) {
		v.why = "refuse: span " + IntStr64(span) + " rows exceeds ceiling " + IntStr64(kMaxSpanRows) +
		        " rows -- consumers never materialize more than one working window (A4)";
		ReleaseLog(v.why);
		return v;
	}

	// Scale gate: display math has NO meaningful raw fallback (unlike
	// OrderRouter::ToPips passthrough) -- a bogus scale silently misprices every
	// pixel bound, so refuse by name instead of guessing.
	if (!(req.scale > 0.0)) {
		v.why = "refuse: non-positive quantization scale " + Format("%.9g", req.scale) +
		        " -- sidecar multiplier must be > 0 (never re-derived, D-P3-23-2)";
		ReleaseLog(v.why);
		return v;
	}

	v.why = "OK store=" + req.store_key + " rows=" + IntStr64(span) +
	        " vtype=" + (req.vtype == VT_FLOAT ? "float" : "double") +
	        " scale=" + Format("%.9g", req.scale);
	return v;
}

String ViewBoundary::DescribePolicy() {
	return "ViewBoundary policy: quantize = round-half-away-from-zero(price * multiplier scale) -> int64 "
	       "(CacheRowWriter formula); dequantize = q / scale with sidecar scale authoritative (D-P3-23-2); "
	       "scale is the STORAGE MULTIPLIER convention -- reciprocal of OrderRouter point_size; "
	       "max view span = " + IntStr64(kMaxSpanRows) + " rows (one working window, A4); "
	       "time column refused: time is metadata, never payload; "
	       "float narrowing happens ONLY at the boundary for VT_FLOAT views and never flows back "
	       "into numeric-core comparisons; every branch populates why (success included).";
}

// ===========================================================================
// P9 headless verification harness (-viewbound). Goldens V1-V8 per worklog
// tmp/19-p9-worklog.md D-P9-34-1..4. Audit: bin\tmp\viewbound.txt.
// ===========================================================================

#define VB_CHECK(cond, text) \
	{ checks++; if (!(cond)) { fails++; audit << "FAIL: " << text << "\n"; } }

// Helper: build a request (fresh struct each call -- no copy-then-mutate
// surprises; Array<> would be needed only if these rode a container).
static ViewBoundary::TypedViewRequest MkViewReq(const String& key, int64 lo, int64 hi, double scale,
                                                ViewBoundary::ViewType vt = ViewBoundary::VT_DOUBLE,
                                                bool time_col = false) {
	ViewBoundary::TypedViewRequest r;
	r.store_key = key;
	r.lo = lo;
	r.hi = hi;
	r.scale = scale;
	r.vtype = vt;
	r.time_column = time_col;
	return r;
}

void ViewBoundRun(const Vector<String>& tokens) {
	FileOut audit(GetOverlookFile("viewbound.txt"));
	int checks = 0, fails = 0;
	audit << "# VIEWBOUND entry tokens=" << IntStr(tokens.GetCount()) << "\n";
	audit.Flush();

	typedef ViewBoundary::TypedViewRequest Request;
	typedef ViewBoundary::TypedView View;
	const ViewBoundary::ViewType VT_DOUBLE = ViewBoundary::VT_DOUBLE;
	const ViewBoundary::ViewType VT_FLOAT = ViewBoundary::VT_FLOAT;

	// V1: quantize math -- EXACTLY CacheRowWriter's half-away formula, including
	// the recorded truncation-loss regression case.
	{
		VB_CHECK(ViewBoundary::Quantize(4.999999999999999, 1.0) == 5,
		         "V1 hair-below-integer product rounds UP (truncation-loss regression, SubM1Store.h:174-176)");
		VB_CHECK(ViewBoundary::Quantize(-4.999999999999999, 1.0) == -5,
		         "V1 symmetry: negative mirror rounds away from zero");
		VB_CHECK(ViewBoundary::Quantize(2.5, 1.0) == 3 && ViewBoundary::Quantize(-2.5, 1.0) == -3,
		         "V1 exact halves round away from zero both signs");
		VB_CHECK(ViewBoundary::Quantize(1.25, 4.0) == 5 && ViewBoundary::Quantize(0.0, 100000.0) == 0,
		         "V1 exact products pass through unchanged; zero stays zero");
		VB_CHECK(ViewBoundary::Quantize(110.25, 1000.0) == 110250 &&
		         ViewBoundary::Quantize(-110.25, 1000.0) == -110250,
		         "V1 realistic jpy3-scale grid values land exactly (binary-exact products)");
	}

	// V2: dequantize -- sidecar scale authoritative, division verbatim.
	{
		VB_CHECK(ViewBoundary::Dequantize(100000, 100000.0) == 1.0 &&
		         ViewBoundary::Dequantize(-110250, 1000.0) == -110.25,
		         "V2 dequantize reproduces grid values exactly on binary-exact cases");
		double d = ViewBoundary::Dequantize(1234567, 100000.0);
		VB_CHECK(d > 12.345669 && d < 12.345671,
		         "V2 non-power-of-two scale divides within float-noise band");
	}

	// V3: round-trip identity sweep -- ascending prices through quantize then
	// dequantize stay within half a quantum AND never reorder.
	{
		bool within_half = true, monotonic = true;
		double prev = -1e300;
		for (int i = 0; i < 1000; i++) {
			double v = -5.0 + i * 0.01;
			double d = ViewBoundary::Dequantize(ViewBoundary::Quantize(v, 100.0), 100.0);
			double err = d - v;
			if (err < 0) err = -err;                       // manual abs (fork: no fabs)
			if (err > 0.005 + 1e-9) within_half = false;   // half quantum / scale
			if (d < prev) monotonic = false;
			prev = d;
		}
		VB_CHECK(within_half, "V3 1000-point sweep: every round-trip within half a quantum");
		VB_CHECK(monotonic, "V3 1000-point sweep: order preserved (no reordering)");
	}

	// V4: the gate refuses BY NAME -- identity, time-column, range, span, scale.
	{
		View v = ViewBoundary::AcquireView(MkViewReq("", 0, 99, 100000.0));
		VB_CHECK(!v.Granted() && v.why.Find("identity") >= 0,
		         "V4 empty store key refuses naming identity");

		v = ViewBoundary::AcquireView(MkViewReq("EURUSD-M1-O", 0, 99, 100000.0, VT_DOUBLE, true));
		VB_CHECK(!v.Granted() && v.why.Find("metadata") >= 0 && v.why.Find("payload") >= 0,
		         "V4 time-column request refused: time is metadata, never payload");

		v = ViewBoundary::AcquireView(MkViewReq("EURUSD-M1-O", 10, 9, 100000.0));
		VB_CHECK(!v.Granted() && v.why.Find("10") >= 0 && v.why.Find("9") >= 0,
		         "V4 inverted range refuses quoting actual lo/hi");

		v = ViewBoundary::AcquireView(MkViewReq("EURUSD-M1-O", -1, 5, 100000.0));
		VB_CHECK(!v.Granted() && v.why.Find("lo=-1") >= 0,
		         "V4 negative lo refuses by name");

		v = ViewBoundary::AcquireView(MkViewReq("EURUSD-M1-O", 0, ViewBoundary::kMaxSpanRows - 1, 100000.0));
		VB_CHECK(v.Granted(), "V4 span AT ceiling (65536 rows) grants");

		v = ViewBoundary::AcquireView(MkViewReq("EURUSD-M1-O", 0, ViewBoundary::kMaxSpanRows, 100000.0));
		VB_CHECK(!v.Granted() && v.why.Find("65536") >= 0 && v.why.Find("span") >= 0,
		         "V4 span OVER ceiling refuses quoting the ceiling (A4 one-working-window rule)");

		v = ViewBoundary::AcquireView(MkViewReq("EURUSD-M1-O", 0, 99, 0.0));
		VB_CHECK(!v.Granted() && v.why.Find("scale") >= 0,
		         "V4 zero scale refuses by name (no silent raw fallback)");

		v = ViewBoundary::AcquireView(MkViewReq("EURUSD-M1-O", 0, 99, -1.0));
		VB_CHECK(!v.Granted() && v.why.Find("scale") >= 0,
		         "V4 negative scale refuses by name");
	}

	// V5: granted descriptor echoes the request; why populated on EVERY branch
	// (IndCache convention -- success included).
	{
		View v = ViewBoundary::AcquireView(MkViewReq("EURUSD-M1-C", 1000, 1999, 100000.0));
		VB_CHECK(v.Granted() && v.why.Left(2) == "OK" && v.vtype == VT_DOUBLE &&
		         v.lo == 1000 && v.hi == 1999 && v.scale == 100000.0,
		         "V5 grant echoes request fields; why starts OK");

		v = ViewBoundary::AcquireView(MkViewReq("EURUSD-M1-C", 0, 999, 100000.0, VT_FLOAT));
		VB_CHECK(v.Granted() && v.vtype == VT_FLOAT && v.why.Find("float") >= 0,
		         "V5 VT_FLOAT request granted and self-describes its type");

		View bad = ViewBoundary::AcquireView(MkViewReq("", 0, 0, 0.0));
		VB_CHECK(!bad.why.IsEmpty(), "V5 refusal branches populate why too (every branch, always)");
	}

	// V6: the float boundary -- narrowing preserves ordering + bounds error on
	// realistic FX scales, and cross-store raw-int comparison is proven WRONG.
	{
		bool inc_fx = true, inc_jpy = true;
		float prev_fx = -1e30f, prev_jpy = -1e30f;
		bool err_bounded = true;
		for (int64 q = 100000; q <= 110000; q++) {
			double x = ViewBoundary::Dequantize(q, 100000.0);          // fx5 prices 1.00000..1.10000
			float f = ViewBoundary::ToPaintFloat(x);
			if (f <= prev_fx) inc_fx = false;                          // adjacent quanta stay DISTINCT
			double rel = (double)f - x;
			if (rel < 0) rel = -rel;
			if (rel > x * 1e-6) err_bounded = false;                   // mantissa-bound band
			prev_fx = f;

			double y = ViewBoundary::Dequantize(q, 1000.0);            // jpy3-style 100.000..110.000
			float g = ViewBoundary::ToPaintFloat(y);
			if (g <= prev_jpy) inc_jpy = false;
			prev_jpy = g;
		}
		VB_CHECK(inc_fx && inc_jpy,
		         "V6 narrowing strictly monotonic across 10001 adjacent quanta (fx5 AND jpy3 scales)");
		VB_CHECK(err_bounded, "V6 narrowed values within mantissa-error band (<= 1e-6 relative)");

		int64 qa = ViewBoundary::Quantize(1.0, 100000.0);   // same economic price, two stores
		int64 qb = ViewBoundary::Quantize(1.0, 1000.0);
		double da = ViewBoundary::Dequantize(qa, 100000.0);
		double db = ViewBoundary::Dequantize(qb, 1000.0);
		VB_CHECK(qa != qb && da == db,
		         "V6 cross-store trap: raw quanta DIFFER (100000 vs 1000) while dequantized prices are EQUAL "
		         "-- comparison must follow conversion, never precede it");
	}

	// V7: VT_DOUBLE exactness -- the consumer-path expression is bit-identical.
	{
		VB_CHECK(ViewBoundary::Dequantize(99999, 100000.0) == 99999 / 100000.0,
		         "V7 double view path bit-exact (same division expression, zero drift)");
		float f = ViewBoundary::ToPaintFloat(ViewBoundary::Dequantize(123456, 100000.0));
		VB_CHECK(f == f && f > 0.0f, "V7 narrowed value finite and positive (no NaN leakage)");
	}

	// V8: policy snapshot self-describes the constants and conventions.
	{
		String p = ViewBoundary::DescribePolicy();
		audit << "# policy: " << p << "\n";
		VB_CHECK(p.Find("65536") >= 0, "V8 snapshot quotes the span ceiling");
		VB_CHECK(p.Find("half-away") >= 0, "V8 snapshot names the rounding mode");
		VB_CHECK(p.Find("multiplier") >= 0 && p.Find("reciprocal") >= 0,
		         "V8 snapshot documents the multiplier/reciprocal convention mapping");
		VB_CHECK(p.Find("metadata") >= 0, "V8 snapshot carries the time-is-metadata exemption");
	}

	audit << "# viewbound phases done (checks=" << IntStr(checks) << " fails=" << IntStr(fails) << ")\n";
	audit.Flush();
	String verdict = "VIEWBOUND Final: checks=" + IntStr(checks) + " fails=" + IntStr(fails) +
	                 (fails == 0 ? " -> PASS" : " -> FAIL");
	audit << "# " << verdict << "\n";
	audit.Flush();
	Cout() << verdict << "\n";
}

} // namespace Overlook
