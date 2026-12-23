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
//   o=open first-quote ask, l/h=min/max of ALL asks seen (price vectors stay
//   ask-side; spread carries the bid relationship), sprd=last positive
//   ask-bid in the second (non-positive = bad tick, held out per issue-#2
//   precedent), n=tick count. Empty seconds: payload zeroed, n=0.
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
// Audit bin\tmp\s1rec.txt. Default seconds = 8640 (one demo hour).
void S1RecorderRun(const Vector<String>& tokens);

} // namespace Overlook

#endif // _Overlook_SubM1Rec_h_