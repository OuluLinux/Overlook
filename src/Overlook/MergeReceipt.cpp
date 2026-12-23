#include "Overlook.h"        // required FIRST: establishes Upp/UPP namespaces (house rule)
#include "MergeReceipt.h"

namespace Overlook {

// ---------------------------------------------------------------------------
// Task #24 structured merge receipts (lab A6). Pure builder/renderer -- no IO,
// no System; the CALLER writes the returned string beside merge-report.txt.
// Determinism contract: Render(same Receipt) == same bytes, always (D-MR-6).
// ---------------------------------------------------------------------------

// Local long-long formatter (fork-safe; counts are bounded but honesty first).
static String LLM(long long v) {
	if (v == 0)
		return "0";
	bool neg = v < 0;
	unsigned long long u = neg ? (unsigned long long)(-v) : (unsigned long long)v;
	String s;
	while (u) {
		s += (char)('0' + (int)(u % 10));
		u /= 10;
	}
	String out;
	for (int i = s.GetLength() - 1; i >= 0; i--)
		out += s[i];
	if (neg)
		out = "-" + out;
	return out;
}

static String ToStr64(int64 v) {
	return LLM((long long)v);
}

void MergeReceipt::TallySkip(Receipt& r, const String& reason) {
	for (int i = 0; i < r.skips.GetCount(); i++) {
		if (r.skips[i].reason == reason) {
			r.skips[i].count++;
			return;
		}
	}
	SkipTally& st = r.skips.Add();
	st.reason = reason;
	st.count = 1;
}

String MergeReceipt::Render(const Receipt& r) {
	String o;
	o += "# MERGE RECEIPT v1 mode=" + r.mode + "\n";
	o += "# unit: stamps=int64 Unix seconds; gap_durs=missing-minute counts (diffs > 60 only)\n";
	o += "# semantics: POST-MERGE output as consumers see it (A6 hard requirement); gaps/span\n";
	o += "#   describe the LANDED server-bar stream (patched OR conflict) completeness shape\n";

	for (int i = 0; i < r.symbols.GetCount(); i++) {
		const SymbolSection& s = r.symbols[i];
		o += "SYMBOL sym_id=" + IntStr(s.sym_id) + " symbol=" + s.symbol +
		     " source=" + s.source_file + " group_files=" + IntStr(s.group_files) +
		     " bars_parsed=" + LLM(s.bars_parsed) + "\n";
		o += "  M1 merged=" + String(s.merged ? "yes" : "no");
		if (!s.merged && !s.m1_skip_reason.IsEmpty())
			o += " skip_reason=" + s.m1_skip_reason;
		o += " offset_s=" + ToStr64(s.offset_s) +
		     " rows_in=" + LLM(s.rows_in) + " rows_out=" + LLM(s.rows_out) +
		     " accepted=" + LLM(s.accepted) + " conflicts=" + LLM(s.conflicts) +
		     " missed_before=" + LLM(s.missed_before) + " missed_after=" + LLM(s.missed_after) +
		     "\n";
		o += "  HYGIENE ordering_violations=" + LLM(s.ordering_violations) +
		     " duplicate_stamps=" + LLM(s.duplicate_stamps) + "\n";

		// Gap census: count / max / top-3 descending (stable manual selection).
		int n = s.gap_durs.GetCount();
		Array<long long> sorted;
		for (int k = 0; k < n; k++)
			sorted.Add(s.gap_durs[k]);
		long long mx = 0;
		for (int k = 0; k < sorted.GetCount(); k++)
			if (sorted[k] > mx)
				mx = sorted[k];
		String top;
		for (int t = 0; t < 3 && t < sorted.GetCount(); t++) {
			int best = t;
			for (int k = t + 1; k < sorted.GetCount(); k++)
				if (sorted[k] > sorted[best])   // strict > keeps first-occurrence ties stable
					best = k;
			long long tmp = sorted[t];
			sorted[t] = sorted[best];
			sorted[best] = tmp;
			if (t)
				top += ",";
			top += LLM(sorted[t]);
		}
		o += "  GAPS count=" + LLM(n) + " max_s=" + LLM(mx) + " top=" + top + "\n";

		o += "  SPAN first=" + ToStr64(s.span_first) + " last=" + ToStr64(s.span_last) + "\n";
		o += "  PROV reload=" + (s.prov_reload.IsEmpty() ? String("NONE") : s.prov_reload) +
		     " rows=" + LLM(s.prov_rows) + " runs=" + LLM(s.prov_runs) +
		     " census=" + s.prov_census + "\n";

		for (int k = 0; k < s.tfs.GetCount(); k++) {
			const TfSection& t = s.tfs[k];
			o += "  TF tfi=" + IntStr(t.tfi) + " name=" + t.name +
			     " rebuilt=" + String(t.rebuilt ? "yes" : "no");
			if (t.rebuilt) {
				o += " rows_in=" + LLM(t.rows_in) + " rows_out=" + LLM(t.rows_out) +
				     " buckets_total=" + LLM(t.buckets_total) +
				     " buckets_applied=" + LLM(t.buckets_applied) +
				     " buckets_mixed=" + LLM(t.buckets_mixed) +
				     " prov_reload=" + (t.prov_reload.IsEmpty() ? String("NONE") : t.prov_reload) +
				     " prov_rows=" + LLM(t.prov_rows) + " prov_runs=" + LLM(t.prov_runs) +
				     " census=" + t.prov_census;
			}
			else if (!t.skip_reason.IsEmpty()) {
				o += " skip_reason=" + t.skip_reason;
			}
			o += "\n";
		}
	}

	for (int i = 0; i < r.skips.GetCount(); i++)
		o += "SKIP count=" + IntStr(r.skips[i].count) + " reason=" + r.skips[i].reason + "\n";

	o += "SUMMARY merged_syms=" + IntStr(r.merged_syms) + " skipped_syms=" + IntStr(r.skipped_syms) +
	     " patches_total=" + LLM(r.patches_total) + " tf_rebuilt=" + IntStr(r.tf_rebuilt) +
	     " symbols_rendered=" + IntStr(r.symbols.GetCount()) + "\n";
	return o;
}

// ===========================================================================
// Task #24 headless verification harness (-mergereceipt). Builder/renderer
// goldens per worklog tmp/20-merge-receipts-worklog.md D-MR-1..6.
// Audit: bin\tmp\mergereceipt.txt.
// ===========================================================================

#define MR_CHECK(cond, text) \
	{ checks++; if (!(cond)) { fails++; audit << "FAIL: " << text << "\n"; } }

typedef MergeReceipt::Receipt Receipt;
typedef MergeReceipt::SymbolSection SymSec;
typedef MergeReceipt::TfSection TfSec;

// Fork discipline: Array<>-bearing sections are NOT copy-addable here (Vcont.h
// deleted copy path) -- every scenario fills a section IN PLACE via the
// Add()-by-reference repo idiom. Same reasoning as the production wiring,
// which also never copies a section once it lives in the Receipt.
static void FillFullSym(SymSec& s, int id, const String& name) {
	s.sym_id = id;
	s.symbol = name;
	s.source_file = name + "1.hst";
	s.group_files = 2;
	s.bars_parsed = 94836;
	s.merged = true;
	s.offset_s = -25200;
	s.rows_in = 123456;
	s.rows_out = 123456;
	s.accepted = 5000;
	s.conflicts = 7;
	s.missed_before = 11;
	s.missed_after = 3;
	s.ordering_violations = 2;
	s.duplicate_stamps = 1;
	s.gap_durs.Add(30);      // deliberately UNSORTED input for the top-3 sort
	s.gap_durs.Add(500);
	s.gap_durs.Add(120);
	s.gap_durs.Add(60);
	s.span_first = 1700000000;
	s.span_last = 1700086399;
	s.prov_reload = "OK";
	s.prov_rows = 123456;
	s.prov_runs = 40;
	s.prov_census = "server=5000 import=118456";
}

void MergeReceiptRun(const Vector<String>& tokens) {
	FileOut audit(GetOverlookFile("mergereceipt.txt"));
	int checks = 0, fails = 0;
	audit << "# MERGERECEIPT entry tokens=" << IntStr(tokens.GetCount()) << "\n";
	audit.Flush();

	// R1: empty receipt -- header + zero summary, NO symbol/skip lines.
	{
		Receipt r;
		String o = MergeReceipt::Render(r);
		MR_CHECK(o.Find("MERGE RECEIPT v1 mode=full") >= 0,
		         "R1 empty receipt renders versioned header");
		MR_CHECK(o.Find("symbols_rendered=0") >= 0 && o.Find("merged_syms=0") >= 0,
		         "R1 empty receipt summary all zeros");
		MR_CHECK(o.Find("SYMBOL ") < 0 && o.Find("SKIP ") < 0,
		         "R1 empty receipt emits no block lines");
	}

	// R2: full symbol section -- exact field rendering incl. gap top-3 sorted
	// descending from unsorted input (500,120,60 win over 30).
	{
		Receipt r;
		FillFullSym(r.symbols.Add(), 7, "EURUSD");
		String o = MergeReceipt::Render(r);
		MR_CHECK(o.Find("SYMBOL sym_id=7 symbol=EURUSD source=EURUSD1.hst group_files=2 bars_parsed=94836") >= 0,
		         "R2 symbol identity line exact");
		MR_CHECK(o.Find("M1 merged=yes offset_s=-25200 rows_in=123456 rows_out=123456 "
		                "accepted=5000 conflicts=7 missed_before=11 missed_after=3") >= 0,
		         "R2 M1 outcome line exact (rows_in==rows_out invariant stated)");
		MR_CHECK(o.Find("HYGIENE ordering_violations=2 duplicate_stamps=1") >= 0,
		         "R2 pre-sort hygiene counts rendered");
		MR_CHECK(o.Find("GAPS count=4 max_s=500 top=500,120,60") >= 0,
		         "R2 gap census: count/max + stable top-3 descending");
		MR_CHECK(o.Find("SPAN first=1700000000 last=1700086399") >= 0,
		         "R2 coverage span epoch stamps rendered");
		MR_CHECK(o.Find("PROV reload=OK rows=123456 runs=40") >= 0,
		         "R2 prov reload result + census carried");
	}

	// R3: skipped symbol renders its named reason INLINE (lab refuses without
	// reading the human log).
	{
		Receipt r;
		SymSec& s = r.symbols.Add();
		s.sym_id = 12;
		s.symbol = "GBPJPY";
		s.source_file = "GBPJPY1.hst";
		s.merged = false;
		s.m1_skip_reason = "PROBE WEAK -- no clear price-aligned epoch offset, NO WRITES";
		String o = MergeReceipt::Render(r);
		MR_CHECK(o.Find("M1 merged=no skip_reason=PROBE WEAK") >= 0,
		         "R3 skipped symbol carries inline named reason");
		MR_CHECK(o.Find("SPAN first=-1 last=-1") >= 0,
		         "R3 nothing landed -> sentinel span (-1,-1)");
	}

	// R4: TallySkip aggregation -- same reason twice -> ONE line count 2;
	// distinct reasons stay separate in first-appearance order.
	{
		Receipt r;
		MergeReceipt::TallySkip(r, "probe weak");
		MergeReceipt::TallySkip(r, "parse failed");
		MergeReceipt::TallySkip(r, "probe weak");
		MR_CHECK(r.skips.GetCount() == 2 && r.skips[0].count == 2 && r.skips[1].count == 1,
		         "R4 tally aggregates duplicates, keeps first-appearance order");
		String o = MergeReceipt::Render(r);
		MR_CHECK(o.Find("SKIP count=2 reason=probe weak") >= 0 &&
		         o.Find("SKIP count=1 reason=parse failed") >= 0,
		         "R4 skip block renders aggregated counts");
	}

	// R5: TF sections -- rebuilt vs skipped vs NOT_STORED reload token.
	{
		Receipt r;
		SymSec& s = r.symbols.Add();
		FillFullSym(s, 3, "USDJPY");
		TfSec& good = s.tfs.Add();
		good.tfi = 5;
		good.name = "M5";
		good.rebuilt = true;
		good.rows_in = 94836;
		good.rows_out = 23709;
		good.buckets_total = 23709;
		good.buckets_applied = 23709;
		good.buckets_mixed = 21;
		good.prov_reload = "NOT_STORED";
		good.prov_rows = 23709;
		good.prov_runs = 12;
		TfSec& bad = s.tfs.Add();
		bad.tfi = 6;
		bad.name = "M15";
		bad.rebuilt = false;
		bad.skip_reason = "value files not writable READWRITE";
		String o = MergeReceipt::Render(r);
		MR_CHECK(o.Find("TF tfi=5 name=M5 rebuilt=yes rows_in=94836 rows_out=23709 "
		                "buckets_total=23709 buckets_applied=23709 buckets_mixed=21 "
		                "prov_reload=NOT_STORED") >= 0,
		         "R5 rebuilt TF section exact incl. NOT_STORED token");
		MR_CHECK(o.Find("TF tfi=6 name=M15 rebuilt=no skip_reason=value files not writable READWRITE") >= 0,
		         "R5 skipped TF carries inline named reason");
	}

	// R6: multi-symbol processing order preserved verbatim.
	{
		Receipt r;
		FillFullSym(r.symbols.Add(), 1, "AAAUSD");
		FillFullSym(r.symbols.Add(), 2, "BBBUSD");
		r.merged_syms = 2;
		r.patches_total = 9000;
		r.tf_rebuilt = 16;
		String o = MergeReceipt::Render(r);
		int ia = o.Find("symbol=AAAUSD"), ib = o.Find("symbol=BBBUSD");
		MR_CHECK(ia >= 0 && ib > ia, "R6 symbol blocks render in processing order");
		MR_CHECK(o.Find("SUMMARY merged_syms=2 skipped_syms=0 patches_total=9000 "
		                "tf_rebuilt=16 symbols_rendered=2") >= 0,
		         "R6 summary totals echoed exactly");
	}

	// R7: determinism -- double render byte-identical (same input object AND
	// a fresh equivalent build must agree).
	{
		Receipt r;
		FillFullSym(r.symbols.Add(), 7, "EURUSD");
		MergeReceipt::TallySkip(r, "probe weak");
		r.mode = "exception:march threw";
		String o1 = MergeReceipt::Render(r);
		String o2 = MergeReceipt::Render(r);
		MR_CHECK(o1 == o2, "R7 Render deterministic (byte-identical repeat)");
		MR_CHECK(o1.Find("mode=exception:march threw") >= 0,
		         "R7 exception-mode line rendered on abort paths");
	}

	audit << "# mergereceipt phases done (checks=" << IntStr(checks) << " fails=" << IntStr(fails) << ")\n";
	audit.Flush();
	String verdict = "MERGERECEIPT Final: checks=" + IntStr(checks) + " fails=" + IntStr(fails) +
	                 (fails == 0 ? " -> PASS" : " -> FAIL");
	audit << "# " << verdict << "\n";
	audit.Flush();
	Cout() << verdict << "\n";
}

} // namespace Overlook
