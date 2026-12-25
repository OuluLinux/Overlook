#ifndef _Overlook_SubM1Rec_h_
#define _Overlook_SubM1Rec_h_

#include "SubM1Store.h"

namespace Overlook {

// ============================================================================
// Storage-v2 P5 task #28: S1 recorder -- folds live/piped quotes into
// 1-second buckets and persists them through the class-B contract
// (SubM1Store.h). This is the RE-IMPLEMENTATION of the deliberately-stubbed
// live tick->bar path (DataBridge::RefreshFromAskBid/SyncData empty since
// before storage-v2; exploration confirmed -- resurrect nothing here).
//
// Feed reality (exploration 2026-12-22): the finest quote feed MT4 serves is
// askbid.bin records -- i32 epoch SECONDS | char[6] zero-padded symbol |
// f64 ask | f64 bid -- pulled over the terminal's file-server port (+100).
// The daemon cannot beat 1 Hz resolution without MQL4-side changes; that
// limit is DOCUMENTED, not hidden. Thin seconds are MARKED (PROV_EMPTY
// rows with zeroed payload + tick_count 0), never interpolated (D5).
//
// Injection seams (headless-first doctrine):
//   - FoldTickSourceFeed(): PURE fold, zero IO -- turns quote records into
//     complete bucket rows. All correctness verification runs through this.
//   - SynthQuoteGen(): deterministic LCG quote stream generator (no terminal
//     needed) used by -s1rec synth and the bench harnesses.
//   - Cursor persistence: one int per store dir ("rec_cursor" = last folded
//     byte offset); restart resumes mid-file exactly like the spread guard.
//     Truncated/replaced feeds reset the cursor to 0 (whole-file refold).
//
// Idempotence note: CacheRowWriter TRUNCATES its six files on Open, so a
// resume run must re-fold the WHOLE feed from 0 and rewrite the store whole.
// The cursor therefore gates WHICH RECORDS COUNT AS NEW (prov/daystamp
// accounting + audit deltas), not the physical write span. A day-long S1
// store is ~86k rows x 6 cols -- a full refold is seconds of work; revisit
// only if stores grow past minutes-of-refold territory.
// ============================================================================

// One quote record as served in askbid.bin (symbol filtered upstream).
struct S1Quote {
	int      epoch;     // i32 seconds (TimeCurrent() at MT4 side)
	double   ask;
	double   bid;
};

// Fold output: one row per covered second, aligned t0..t1 inclusive.
// Columns follow the class-B contract exactly:
//   o=open first-quote BID, l/h=min/max of ALL bids seen -- SINGLE-SIDE fold,
//   Seppo ruling 2026-12-25: bid chosen over ask because the imported corpus
//   and server .hst candles are bid-based, so every layer shares one price
//   basis (an ask-side fold sat ~spread/2 above everything else). Spread is
//   stored separately: sprd=last positive ask-bid in the second (non-positive
//   = bad tick, held out per issue-#2 precedent); ask = bid + sprd exactly
//   when needed. n=tick count. Empty seconds: payload zeroed, n=0.
struct S1BucketRow {
	long long t;       // epoch second
	double o, l, h, sprd, n;
	bool has_data;     // false => PROV_EMPTY thin second (NEVER interpolated)
};

// Pure fold: consecutive S1Quotes -> complete second-aligned rows covering
// [quotes[0].epoch .. quotes[n-1].epoch]. Gap-free by construction: interior
// seconds without quotes emit has_data=false rows. Quotes MUST be sorted by
// epoch ascending (asserted cheaply: out-of-order epoch refuses the batch).
bool FoldTickSourceFeed(const Vector<S1Quote>& quotes, Vector<S1BucketRow>& out,
                        String& why);

// Deterministic synthetic quote stream (ticks/sec varies 0..9 to exercise
// thin hours; integer-tick/1e5 prices keep the v2 precision contract exact).
// NOT random-seeded: same seed -> same tape, forever comparable.
void SynthQuoteGen(Vector<S1Quote>& out, int seconds_span, int seed = 7);

// Venue-local offset hours applied to UTC epochs when detecting SERVER-day
// rollovers (lab A3: swap postings roll on venue-local midnight). Passed by
// the caller (MetaTrader::time_offset knowledge belongs to the bridge);
// the fold stays venue-agnostic. Returns the list of local-midnight epochs
// crossed while advancing from prev_epoch to cur_epoch.
Vector<long long> S1DayCrossings(long long prev_epoch, long long cur_epoch, int utc_offset_hours);

// -s1rec headless harness/daemon entry (main.cpp dispatch). Tokens:
//   synth [seconds]        -- generate + fold + persist one store, report
//   replay <askbid-file>   -- fold a REAL askbid.bin capture (first sym only,
//                             diagnostics printed; requires no terminal)
//   daemon [poll_secs=30] [total_minutes=0=forever] [venue=weltrade]
//                          -- ALWAYS-ON recorder tail (#28): fetches the MT4
//                         feed into a DEDICATED tmp\s1cap\askbid.bin (public
//                         DownloadRemoteFile seam, offset-resume built in; the
//                         GUI/spread-shared tmp\askbid.bin is never touched),
//                         re-folds the whole capture per symbol each pass and
//                         rewrites stores whole (writer truncates on Open --
//                         see idempotence note above). rec_cursor per store dir
//                         gates NEW-record accounting only; truncated captures
//                         reset to 0. Day stamps use the LIVE bridge's UTC
//                         offset with cross-pass dedup. 30d span ceiling: as
//                         of 2026-12-24 a WARN-and-CONTINUE policy (was
//                         log-and-skip) -- capture-side rotation proved
//                         impossible under the local-size resume protocol;
//                         bounded-work fix = tail-scan + append-persist
//                         redesign, tracked as mgr follow-up. Connection loss
//                         degrades to logged passes with re-Init attempts,
//                         never process death.
// Audit bin\tmp\s1rec.txt. Default seconds = 8640 (one demo hour).
void S1RecorderRun(const Vector<String>& tokens);

// ---------------------------------------------------------------------------
// P5 task #29: derive S5/S15/S30 from a recorded S1 store (D14 -- ONE
// recording path, derived granularities are folds of the same tape). The
// fold is standalone here on purpose: the -import machinery (FoldTickIntoBar/
// CloseBarApply, HistoricalData.cpp anon namespace) is minute-grid, wall-clock
// floored and not linkable; class-B stores need neither carry-forward nor
// volume sums -- flooring is plain epoch-divisible (t / gran_seconds).
//
// Bucket provenance rule (D-P5-29-2, conservative under D6): ALL data-bearing
// constituents PROV_S1_REAL_TICK -> bucket PROV_S1_REAL_TICK; ANY simulated
// constituent -> PROV_S1_SIMULATED (never masquerade as real tape); zero
// data-bearing constituents -> PROV_EMPTY. Field rules (D-P5-29-3): o=first
// data-bearing second's open, l/h=extremes over those, sprd=LAST positive
// spread (current condition dominates), n=SUM of tick_counts (density signal
// survives derivation exactly). Day stamps pass through (D-P5-29-4).
// ---------------------------------------------------------------------------

struct S1AggRow {
	long long t;       // bucket-start epoch (divisible by gran_seconds)
	double  o, l, h, sprd, n;
	bool    has_data;  // false => prov EMPTY thin bucket
	byte    prov;      // ProvCode for this row (7/8/0 per D-P5-29-2)
};

// Pure column fold: source arrays must be equal-length, time-sorted ascending,
// epoch-aligned rows read back from an S1 store. src_prov carries each source
// row's ProvCode (7/8/0 drive the D-P5-29-2 bucket rule -- sim-vs-real is NOT
// inferable from tick counts). Refuses misaligned/unsorted input BY NAME via
// `why`.
bool FoldS1Columns(const Vector<double>& t, const Vector<double>& o,
                   const Vector<double>& lo, const Vector<double>& hi,
                   const Vector<double>& sprd, const Vector<double>& cnt,
                   const Vector<byte>& src_prov, int gran_seconds,
                   Vector<S1AggRow>& out, String& why);

// -s1derive headless verification: builds a synthetic S1 corpus (mixed
// real/sim/thin content), reads it back through the REAL readers, derives
// S5/S15/S30 into sibling dirs through the REAL writer+prov stack, and checks
// every layer against independently computed expectations (golden fixture +
// whole-corpus rescan). Optional token[0] = corpus seconds (default 90000).
// Audit bin\tmp\s1derive.txt.
void S1DeriveRun(const Vector<String>& tokens);

} // namespace Overlook

#endif // _Overlook_SubM1Rec_h_