#ifndef _Overlook_MergeReceipt_h_
#define _Overlook_MergeReceipt_h_

#include "Common.h"

namespace Overlook {

// ============================================================================
// Storage-v2 task #24 (lab A6, §11/§14): STRUCTURED MERGE RECEIPTS -- the
// second rendering of the -merge audit stream, structured-first per the lab's
// answer. HARD requirement honored structurally: the receipt describes the
// POST-MERGE OUTPUT exactly as the consumer sees it, never intermediate
// pipeline state -- so the lab's loader can triage/refuse BEFORE loading
// (wholesale rejection stays on their side, M26 all-or-nothing).
//
// Required fields per symbol x TF (A6 verbatim): rows_in/rows_out,
// ordering_violations count, duplicate_stamps count, gap census (count/max
// duration/top-N), coverage span first/last stamp, prov.bin reload result,
// named SKIP reasons WITH counts.
//
// Rendering: deterministic strict key=value block text (tmp\merge-receipt.txt
// beside merge-report.txt); emission is UNCONDITIONAL -- abort and exception
// paths write a receipt too (mode line says which), so absence never doubles
// as signal. Fork discipline: Array<> collections throughout (String-bearing
// elements would trip Topt.h relocation asserts in Vector), no Map<> (skip
// tally = linear-scan aggregation, symbol counts are single digits), manual
// stable selection sort for gap top-N, no lambdas, no Time::Now().
// ============================================================================

class MergeReceipt {
public:
	// One aggregate timeframe's post-merge section. rebuilt=false => the TF was
	// skipped; skip_reason carries the named reason inline (lab refuses without
	// reading the human log).
	struct TfSection {
		int tfi = 0;                 // period index id
		String name;                 // "M5", "H1", ...
		bool rebuilt = false;
		long long rows_in = 0;       // M1 constituents consumed
		long long rows_out = 0;      // rewritten grid rows (== grid size)
		long long buckets_total = 0;
		long long buckets_applied = 0;
		long long buckets_mixed = 0;
		String prov_reload;          // "OK" / "RELOAD FAILED" / "NOT_STORED" / ""
		String prov_census;
		long long prov_rows = 0;
		long long prov_runs = 0;
		String skip_reason;          // named, when !rebuilt
	};

	// One symbol's post-merge M1 section + its TF sections.
	struct SymbolSection {
		int sym_id = -1;
		String symbol;               // server pair name ("EURUSD")
		String source_file;          // richest .hst of the group
		int group_files = 0;         // candidate files mapped to this id
		long long bars_parsed = 0;   // rows out of the source file
		bool merged = false;         // reached march AND stored prov cleanly
		String m1_skip_reason;       // named, when !merged
		long long offset_s = 0;      // resolved epoch offset actually applied
		// Timeline invariants (merge never changes keys):
		long long rows_in = 0;       // timeline rows pre-merge
		long long rows_out = 0;      // timeline rows post-merge (in == out)
		// March outcomes on the landed-server-bar stream (patched OR conflict):
		long long accepted = 0;      // bars landing on timeline rows and patched
		long long conflicts = 0;     // landing rows already PROV_IMPORT_REAL_M1
		long long missed_before = 0; // server bars older than timeline start
		long long missed_after = 0;  // server bars beyond timeline end
		// Pre-sort stream hygiene (D-MR-3): counted on the RAW parsed order.
		long long ordering_violations = 0;  // strictly-decreasing transitions
		long long duplicate_stamps = 0;     // equal adjacent stamps
		// Gap census over the landed stream (D-MR-2): missing-minutes counts,
		// diffs > 60 only; rendered as count/max/top-3 descending.
		Array<long long> gap_durs;
		// Coverage span of the landed stream, int64 Unix seconds (unit stated
		// in the rendered header); (-1,-1) when nothing landed.
		int64 span_first = -1;
		int64 span_last = -1;
		// M1 prov.bin outcome as the consumer sees it after reload.
		String prov_reload;          // "OK" / "RELOAD FAILED" / "NOT_STORED"
		String prov_census;
		long long prov_rows = 0;
		long long prov_runs = 0;
		Array<TfSection> tfs;
	};

	// Aggregated named skip reason (linear-scan FindAdd-style tally).
	struct SkipTally {
		String reason;
		int count = 0;
	};

	struct Receipt {
		String mode = "full";        // "full" | "abort:<why>" | "exception:<note>"
		Array<SymbolSection> symbols; // processing order preserved
		Array<SkipTally> skips;       // first-appearance order
		int merged_syms = 0;
		int skipped_syms = 0;
		long long patches_total = 0;
		int tf_rebuilt = 0;
	};

	// Aggregate one named skip reason (same text twice -> one line, count 2).
	static void TallySkip(Receipt& r, const String& reason);

	// Deterministic renderer: same Receipt -> byte-identical string, always.
	// Gap top-3 sorted by duration DESCENDING, ties by first occurrence
	// (stable manual selection sort). Key=value lines, blocks prefixed '#'.
	static String Render(const Receipt& r);
};

// Task #24 headless verification harness (main.cpp dispatch; head-right-away
// slot). -mergereceipt: builder/renderer goldens. Audit tmp\mergereceipt.txt.
// Optional tokens accepted, currently unused.
void MergeReceiptRun(const Vector<String>& tokens);

} // namespace Overlook

#endif // _Overlook_MergeReceipt_h_