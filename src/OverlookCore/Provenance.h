#ifndef _Overlook_Provenance_h_
#define _Overlook_Provenance_h_

#include "Common.h"

namespace Overlook {

// ---------------------------------------------------------------------------
// Per-row data provenance for corecache buffers (server-history layer P2).
//
// Every OHLCV cache row carries a one-byte origin code so later merge passes
// (P3) can tell real ticks from synthesized or forward-filled filler without
// re-deriving anything, and so the census of each symbol x timeframe stays
// auditable forever. Codes are STABLE -- persisted in prov.bin sidecars and
// quoted in import-report.txt -- never reorder them.
//
// Storage: one Uint8-RLE stream per core cache directory ("prov.bin" next to
// core.bin), index-aligned with the timeframe's buffer rows (row i = grid/
// timeline slot i). No timestamps live here: alignment IS the time reference,
// which is exactly the hole-free synced-timeline invariant the caches obey.
// v1 file layout (little-endian, plain bytes):
//   u32 magic 'PROV' | u32 version(=1) | u32 n_rows | u32 n_runs |
//   n_runs x (u32 run_length, byte code)
// A 9.2M-row M1 buffer that is mostly one long real-data run compresses to
// tens of runs -> a few hundred bytes.
//
// Code semantics under the approved merge priority rules:
//   0 PROV_EMPTY                  no real data in this row (gap, pre-first
//                                  tick prefix, post-last-bar carry-fill)
//   1 PROV_IMPORT_REAL_M1         M1 row from an imported histdata.com tick
//   2 PROV_SERVER_REAL_M1         M1 row read from an MT4 terminal .hst file
//   3 PROV_SYNTH_STAIRCASE        M1 row synthesized by staircase spread
//                                  from a slower-TF parent bar
//   4 PROV_AGG_FROM_REAL_M1       higher-TF bucket derived purely from
//                                  PROV_IMPORT_REAL_M1 source rows
//   5 PROV_AGG_MIXED              higher-TF bucket whose source M1 rows mix
//                                  several origins (import/server/synth)
//   6 PROV_SERVER_REAL_NATIVE_TF  higher-TF row straight from an .hst file
//                                  (native TF), not aggregated at all
//   7 PROV_S1_REAL_TICK          sub-M1 class-B row folded from a live tick
//                                  stream by the S1 recorder (P5, D5 retention:
//                                  kept losslessly forever -- training corpus)
//   8 PROV_S1_SIMULATED          simulated/backfilled sub-M1 row (D15 ladder):
//                                  capped + regenerable, ALWAYS marked, never
//                                  indistinguishable from real ticks (D6)
// Codes are STABLE -- appending only, never reorder. kProvCodeBuckets below
// must grow in lockstep with new codes.
// ---------------------------------------------------------------------------

enum ProvCode {
	PROV_EMPTY                 = 0,
	PROV_IMPORT_REAL_M1        = 1,
	PROV_SERVER_REAL_M1        = 2,
	PROV_SYNTH_STAIRCASE       = 3,
	PROV_AGG_FROM_REAL_M1      = 4,
	PROV_AGG_MIXED             = 5,
	PROV_SERVER_REAL_NATIVE_TF = 6,
	PROV_S1_REAL_TICK          = 7,   // P5 #27: real recorded sub-M1 second
	PROV_S1_SIMULATED          = 8,   // P5 #27: simulated/backfilled second
};

// Highest bucket the census/Load totals arrays cover (slack past last code).
const int kProvCodeBuckets = 12;

// Human-readable name; "UNKNOWN(n)" outside the table above.
const char* ProvCodeName(int code);

namespace Prov {

// One RLE segment: `count` consecutive rows share `code`.
struct Run : Moveable<Run> {
	int count;
	byte code;
};

// Accumulates row codes as runs while the export fill marches forward.
// Add() once per buffer row; Save() writes the sidecar into the given cache
// directory. Rows() gives the total fed so far (callers cross-check it
// against the buffer length they just stored).
class Writer : Moveable<Writer> {
public:
	void    Add(int code);          // append one row (merges into Top run when equal)
	int     Rows() const;           // total rows added
	const Vector<Run>& Runs() const { return runs; }
	bool    Save(const String& cache_dir) const;  // writes <dir>/prov.bin
	String  Census() const;         // "EMPTY=123 IMPORT_REAL_M1=9876 ..." (nonzero only)

private:
	Vector<Run> runs;
};

// Reads back what Writer::Save wrote. Returns false on missing file, bad
// magic/version, or run-length sum != stored n_rows. `census_out` receives
// the same string Writer::Census would produce (used for round-trip audit).
bool Load(const String& cache_dir, Vector<Run>& out, int& n_rows, String& census_out);

} // namespace Prov
} // namespace Overlook

#endif