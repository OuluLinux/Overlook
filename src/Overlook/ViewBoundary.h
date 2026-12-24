#ifndef _Overlook_ViewBoundary_h_
#define _Overlook_ViewBoundary_h_

#include <OverlookCore/Common.h>

namespace Overlook {

// ============================================================================
// Storage-v2 P9 task #34 (§9): the POINT-QUANTIZED RENDERING BOUNDARY contract.
// Doc: tmp/08-storage-architecture.md §9; decisions D-P9-34-1..4 in
// tmp/19-p9-worklog.md. Spec verbatim: "numeric cores stay quantized/compressed;
// graphical layers request typed views on demand (float/double as the paint path
// needs); conversion happens at the boundary, never inside storage." The imminent
// graph overhaul designs its own API against this boundary -- §9 fixes ONLY the
// boundary, not the paint internals, so this module ships the CONTRACT with no
// consumer wiring (GraphCtrl keeps painting doubles exactly as today).
//
// Doctrine encoded structurally (not by convention):
//   1. Conversion lives AT the boundary: quantized int64 quanta dequantize to
//      doubles here (sidecar-recorded scale authoritative, D-P3-23-2 "never
//      re-derived"), and doubles narrow to floats HERE ONLY for VT_FLOAT views.
//      No numeric core ever sees a narrowed float flow back into comparisons.
//   2. Quantization math is REUSED, not reinvented: round-half-away-from-zero
//      (v * scale) -> int64, exactly CacheRowWriter's formula (SubM1Store.h);
//      scale is the STORAGE-side multiplier convention (x100000 default) -- the
//      RECIPROCAL of OrderRouter::InstrumentSpec.point_scale (point SIZE, e.g.
//      0.00001). Do not mix the two conventions; this module is multiplier-side.
//   3. One working window max (A4 hard requirement): granted views span at most
//      kMaxSpanRows rows (cites CacheBudget's MAX_SPAN_ROWS constant); over-cap
//      requests refuse BY NAME rather than materializing more.
//   4. Time is metadata, never payload: time_column requests are refused by name
//      (structural enforcement of the kTimeBuf exemption, SubM1Store.h:100).
//   5. Every branch populates why -- success included (IndCache convention);
//      refusals mirror to ReleaseLog ("viewbound acquire REFUSE <bound>: ...").
// ============================================================================

class ViewBoundary {
public:
	// Paint-path type request (§9: "float/double as the paint path needs").
	enum ViewType {
		VT_DOUBLE,        // f64 exactness preserved end-to-end (L2 native type)
		VT_FLOAT          // narrowed ONCE at the boundary via ToPaintFloat
	};

	// What a graphical layer asks for. lo/hi are ABSOLUTE row indices inclusive;
	// scale is the sidecar-recorded quantization MULTIPLIER for the store being
	// viewed (price columns only -- time_column=true refuses, see doctrine 4).
	struct TypedViewRequest {
		String store_key;         // validated storage key identifying the column store
		int64 lo = 0;             // first absolute row (inclusive)
		int64 hi = -1;            // last absolute row (inclusive)
		ViewType vtype = VT_DOUBLE;
		double scale = 100000.0;  // storage multiplier convention (x1e5 == fx5 quotes)
		bool time_column = false; // true => refused: time is metadata, never payload
	};

	// Granted descriptor. `why` is populated on EVERY return path incl. success.
	struct TypedView {
		ViewType vtype = VT_DOUBLE;
		int64 lo = 0;
		int64 hi = -1;
		double scale = 0.0;       // echoed from the (validated) request
		String why;               // always populated
		bool Granted() const { return !why.IsEmpty() && why.Left(2) == "OK"; }
	};

	// Span ceiling shared with the tiering brain (CacheBudget MAX_SPAN_ROWS =
	// 65536). Cited, not re-invented: one ceiling for all window consumers.
	static const int64 kMaxSpanRows;

	// THE GATE. Validates identity/time/span/scale and grants a typed view or
	// refuses BY NAME quoting actual-vs-limit values. Unlike OrderRouter::ToPips'
	// raw-passthrough on degenerate specs, a non-positive scale REFUSES here:
	// display math has no meaningful raw fallback (a bogus scale silently
	// misprices every pixel bound). Pure validation + record assembly only.
	static TypedView AcquireView(const TypedViewRequest& req);

	// Boundary math (pure; preconditions validated upstream by AcquireView):
	// round-half-away-from-zero price*scale -> int64 quantum. EXACTLY the
	// CacheRowWriter formula -- the half-tick regression case (product lands a
	// hair below an integer tick) rounds UP, never truncates down a quantum.
	static int64 Quantize(double price, double scale);

	// q / scale with the sidecar scale authoritative -- the ONLY place quanta
	// become doubles. Division by the recorded multiplier reproduces the grid
	// value within half a quantum; no hidden corrections, no re-derivation.
	static double Dequantize(int64 q, double scale);

	// The sanctioned double->float step, VT_FLOAT views only. Narrowed floats
	// serve paint/coordinate math ONLY; they must never flow back into numeric-
	// core comparisons (that would be the M25-style raw-comparison trap in paint
	// clothing). Representable error is bounded by the float mantissa (~7
	// significant digits) -- realistic FX price ranges keep adjacent quanta
	// distinct; extreme scales where they collide are documented limitations,
	// measured by the harness, never hidden.
	static float ToPaintFloat(double price);

	static String DescribePolicy();   // audit snapshot of the constants/conventions above
};

// P9 headless verification harness (main.cpp dispatch; head-right-away slot).
// -viewbound: golden scenarios for the boundary contract above. Audit tmp\viewbound.txt.
// Optional tokens accepted, currently unused.
void ViewBoundRun(const Vector<String>& tokens);

} // namespace Overlook

#endif // _Overlook_ViewBoundary_h_