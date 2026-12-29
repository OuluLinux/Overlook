#ifndef _Overlook_HistoricalData_h_
#define _Overlook_HistoricalData_h_

#include "Common.h"
#include "Provenance.h"

namespace Overlook {

// One parsed MT4 terminal history bar (.hst file). 'v' is whatever tick-volume
// value the terminal stored (small integers on Weltrade), NOT traded volume.
struct HstBar : Moveable<HstBar> {
	int64 t;             // epoch seconds
	double o, h, l, c, v;
};

class HistoricalDataImport {
public:
	struct Tick : Moveable<Tick> {
		Time t;
		double o, h, l, c;
		int v;
	};

private:
	// Streaming pipeline (OOM hardening 2026-12-21): the old design held every
	// parsed tick of every pair in RAM (~7 GB for the 21-pair catalog) plus
	// full per-TF AggBar expansions on top, and died with STATUS_BREAKPOINT
	// mid-export. Now each symbol folder is parsed into cur_ticks alone,
	// sorted, staged as binary under tmp/, fed into the union timeline and
	// the prebuilt higher-TF grid indices, then FREED. Export streams one
	// staged symbol back at a time, so peak residency drops to roughly one
	// symbol (~9.3M ticks ~= 450 MB) regardless of catalog size -- which also
	// keeps the design viable once P3/P4 add server-history sources.
	String cur_sym;                 // pair name (folder) currently staging
	Vector<Tick> cur_ticks;         // in-RAM accumulator for cur_sym
	Vector<String> symbols;         // finalized pairs, scan order

	Index<Time> master_keys;        // union minute timeline accumulated during parse
	Vector<Time> master_sorted;     // materialized sorted fill grid

	struct TfPeriod : Moveable<TfPeriod> { // one broker period > M1 + its parse-time grid
		int tfi;                    // index into the System period table
		int secs;                   // bucket length in SECONDS (periods table is seconds-based since 2026-12-23)
		String name;                // e.g. "H1"
		Index<Time> grid;           // union of floored bucket starts over all symbols
	};
	Vector<TfPeriod> tf_periods;    // supported periods only; built while parsing

	String TicksPath(const String& sym) const;   // tmp/<SYM>.m1t  (full tick records)
	String TimesPath(const String& sym) const;   // tmp/<SYM>.times (sorted u64 epochs)
	void InitTfPeriods();           // harvest+validate broker period table once
	void FinalizeSymbol();          // sort acc -> stage files -> feed indices -> free
	bool LoadTicks(const String& sym, Vector<Tick>& out); // stream back from stage

public:
	void Import();
	void ProcessZip(String path);   // parses CSV entries into cur_ticks
	void BuildMasterTimeline();     // materializes master_sorted from master_keys
	void ExportToCache();

	// Phase P3 (server-history layer): overlay parsed MT4 terminal .hst M1
	// bars onto the imported M1 caches under the approved precedence
	// (histdata import > server real > staircase synth > empty), restamp the
	// prov.bin codes, and rebuild every aggregate TF cache of a touched
	// symbol from the merged M1 layer (buckets mixing origins become
	// AGG_MIXED; pure-import buckets stay AGG_FROM_REAL_M1). Epoch alignment
	// between .hst times and cached keys is PROBED per symbol before any
	// write -- a weak/ambiguous alignment skips the symbol with zero writes.
	// Writes go straight over the originals (this fork has no rename
	// primitive and FileOut truncates): sparse coalesced in-place patching
	// for M1, full sequential rewrite for the TF rebuilds. Idempotent.
	// only_sym_id >= 0 restricts the whole sweep to that one symbol (used
	// for staged verification of the seeding path).
	// forced_off_s: supply the server epoch offset EXPLICITLY (seconds, e.g.
	// -25200 = the twice price-gate-verified Weltrade -7h) and the seeding
	// path skips ProbeSeedOffset entirely. Needed because the pre-measurement
	// compares candidate .hst prices against the TEMPLATE's columns -- for
	// MT4-only symbols with no same-family twin nothing can ever agree, which
	// disables seeding run-wide even though the terminal clock offset is a
	// server-wide constant. Default sentinel keeps the measured behavior.
	void MergeServerHistory(const String& hst_dir, int only_sym_id = -1,
	                        int forced_off_s = 2147483647);

private:
	// P3 seeding (MT4-only symbols): materialize grid-aligned cache dirs
	// (M1 + every supported aggregate TF) for a symbol that carries none,
	// templated from a known-good symbol of the same factory. Value columns
	// are created as sparse zero files (NTFS holes read as zero and consume
	// no clusters until a patch dirties them); the M1 time column is
	// HARDLINKED to the template's -- identical across symbols by the
	// hole-free synced-timeline invariant, and never rewritten in place
	// (kMergeBufIds excludes buffer 4). TF time columns are COPIED because
	// the aggregate rewriter does touch buffer 4. core.bin is a template
	// byte-copy with the two row-count integers poked; prov.bin is written
	// all-EMPTY. Member function: needs the private tf_periods table.
	// Returns the row count, or -1 with 'why' filled.
	// Task 043 (Seppo ruling 2026-12-26): grid_file names a shared standalone
	// M1 grid artifact -- when non-empty it REPLACES the template's time
	// column as the linking source and template_id may be -1 (core.bin comes
	// from the embedded golden blob; TF skeletons are deferred). A
	// template_id == sym_id self-twin is refused outright (the 2026-12-26
	// unlink-before-link disaster that orphaned every later seed).
	int SeedEnsureCaches(const String& croot, int sym_id, int template_id,
	                     const String& m1_suffix, String& why,
	                     const String& grid_file = "");
};

// Version-tolerant reader for MT4 terminal .hst files (observed layout
// 2026-12-21: version u32 @0 (401), copyright str @4, symbol char[12] @68,
// timeframe-minutes u32 @80; bar records = u64 time + 4x f64 OHLC + f64 vol,
// stride 60 with 12 trailing zero bytes, first record at byte 148). Record
// geometry is DETECTED by scanning, not assumed from the version number, so
// header drift between terminal builds cannot silently corrupt the parse.
// Parse returns false with a diagnostic in 'info' when no plausible bar
// region is found.
namespace HstFile {
	bool Parse(const String& path, Vector<HstBar>& out, String& info,
	           String* sym_out = NULL, int* tf_min_out = NULL);

	// Header-only facts (symbol char[12] @68, timeframe-minutes u32 @80)
	// without parsing bar records -- lets a merge sweep triage thousands of
	// files by touching ~96 bytes each. False when the file cannot be read.
	bool ReadHeader(const String& path, String& sym, int& tf_min);

	// Walks <dir> for *.hst files, parses each, and writes one result line per
	// file plus a summary to report_path ("" = console summary only). Returns
	// the total number of parsed files.
	int Inventory(const String& dir, const String& report_path);
}

// Downloads free M1 bar zips from histdata.com into data/<SYMBOL>/ so that
// HistoricalDataImport can consume them. Replaces the deprecated Python/gdown
// (Google Drive mirror) flow. Protocol verified live 2026-12-20:
//   GET  .../download-free-forex-historical-data/?/metatrader/1-minute-bar-quotes/<SYM>/<YEAR>
//        -> page contains <form id="file_down" action="/get.php"> with hidden fields
//          tk (per-page token), date, datemonth, platform=MT, timeframe=M1, fxpair
//   POST https://www.histdata.com/get.php  (form-urlencoded body from those fields)
//        REQUIRES Referer = the year page URL and a browser User-Agent; without
//        Referer the server answers 200 with an empty body. No cookies needed.
//        Response: application/octet-stream zip HISTDATA_COM_MT_<SYM>_M1<YEAR>.zip
// Outcome categories for one DownloadYear call. HIST_DL_UNAVAILABLE means the
// server does not offer that year at all (the year page carries no download
// form) -- a fact about histdata.com, not a download failure; it is counted
// separately so genuine failures stay visible in the sweep summary.
enum HistDlResult { HIST_DL_SAVED, HIST_DL_SKIPPED, HIST_DL_UNAVAILABLE, HIST_DL_FAILED };

class HistDataDownloader {
	String filter_symbols; // comma-separated subset; empty = System::allowed_symbols

public:
	void DownloadAll();
	HistDlResult DownloadYear(const String& sym, int year);
	Vector<int> ListYears(const String& sym);

	void SetFilter(const String& csv) {filter_symbols = csv;}
};

// #29 phase 2 stage B -- class-B sub-M1 -> chart-cache materializer.
// Charts render CACHED rows only (the live tick->bar writer is deliberately
// stubbed; see SubM1Rec.h banner), so sub-minute timeframes need their bars
// pushed into the standard corecache shape by an explicit pass. This walk
// enumerates bin\tmp\subm1\<venue>-<sym>-S<n> stores, reads each through the
// real V2/raw readers, translates the class-B column roles onto the class-A
// contract ([0]=open [1]=low [2]=high [3]=vol-slot <- tick_count activity
// proxy, spread stays OUT per D-P5-27-2; [4]=time raw epoch s; [5]=is_new <-
// filled-second flag), and writes a full dir set (six raw-f64 value files +
// template core.bin + re-emitted prov.bin with reload audit) under the
// symbol's runtime cache-dir suffix for the matching S-row period index.
// Every refusal is NAMED (D12): unknown symbol, ambiguous multi-venue store
// (class-A slots carry no venue dimension), missing M1 template dir, row-count
// mismatch, prov load failure. Idempotent: artifacts are deleted and rebuilt
// in place on every run. Optional token[0] = SYMBOL filter (staged runs).
void SeedSubm1Run(const Vector<String>& tokens);

// On-demand sub-minute materialization (#28 follow-up, Seppo 2026-12-23:
// "when user selects S5 in graph, it's calculated then from S1"). Called by
// System::CreateCore for sub-minute TF rows: S1 materializes straight from
// its class-B store; S5/S15/S30 fold from that SAME S1 tape through
// FoldS1Columns (bucket prov rule D-P5-29-2), then land in the runtime cache
// slot through the exact stage-B emitter -- charts render cached rows only,
// unchanged. A per-process freshness gate keyed on the source store's
// rec_cursor + time-column size skips refolds within a session while still
// picking up daemon-tape growth on the next selection. Every refusal is
// NAMED (D12) via `why`; failure leaves the slot as-is (empty chart series,
// the pre-hook behavior). Returns true when the slot is ready-or-fresh.
bool EnsureSubMinuteSlotForTf(int sym_id, int tf_id, String& why);

// Headless probe (Seppo GUI-task follow-up, 2026-12-24): -ondemand [SYMBOL]
// [S<gran>] -- drives the SAME CreateCore hook path as selecting an S-row in
// a chart, without UI interaction. No filter = every symbol x S1/S5/S15/S30.
// Every outcome also lands named in tmp\s1ondemand.txt via the audited fold.
void OnDemandProbeRun(const Vector<String>& tokens);

}

#endif
