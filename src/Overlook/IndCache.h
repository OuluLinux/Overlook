#ifndef _Overlook_IndCache_h_
#define _Overlook_IndCache_h_

#include "Common.h"

namespace Overlook {

// ============================================================================
// Storage-v2 P7 task #32 (§8 + D11): indicator-value cache VALIDITY semantics,
// demander-class recording, and capped eviction ordering -- the layer that
// today's corecache sidecar store (CoreIO::Put/Get raw f64 value files) lacks.
// Doc: tmp/08-storage-architecture.md §8; decisions D-P7-32-1..6 in
// tmp/17-p7-worklog.md.
//
// What already exists (do not rebuild): CoreIO persists every output buffer as
// fixed-width f64 sidecars under corecache\<factory-sym-tf-hash-arghash>\ with
// lazy page-in (cache_file/cached_rows attach). CreateCore loads that cache
// UNGATED -- no input-watermark check, no restamp awareness, no who-demanded-it
// record. This module supplies exactly the missing semantics:
//
//   1. manifest   -- one small 'IDM1' sidecar per core identity under
//                    GetOverlookFile("indcache")\<key>\indmeta.bin, holding the
//                    stored input watermark (row count at store time), a
//                    restamp token, and the demander class. No f64 payload ever
//                    moves through here (D-P7-32-1) -- values stay in the
//                    existing store; only metadata is owned.
//   2. validity   -- Classify(): pure policy, no IO. Old price data never
//                    changes (D11), so with identical parameters a cached
//                    prefix is valid UNTIL THE LAST PROCESSED TIME POINT:
//                      restamp token changed  -> RECOMPUTE (whole entry dies)
//                      rows regressed below W -> RECOMPUTE (hole-free invariant
//                                                violated; distrust prefix)
//                      rows == W              -> FULL
//                      rows >  W              -> PREFIX_EXTEND(valid=W), extend
//                                                the live tail past the watermark
//   3. classes    -- IDC_AUTOMATED (parameter-search-style demand, e.g. the
//                    ScriptCore automation queue) vs IDC_HUMAN (GUI ops). The
//                    cap sweeper evicts LOWER class FIRST regardless of age:
//                    automated entries die before human ones even when the
//                    human entry is OLDER -- that dominance IS §8's "automation
//                    cannot starve interactive work indefinitely" rail. Equal
//                    class falls back to oldest-stamp-first; restart-discovered
//                    manifests (unknown stamp) age out first.
//
// Manifest layout (LE bytes via Put/Get discipline; mirrors ScratchStore 'SF64'):
//   u32 magic 'I','D','M','1' | u32 version=1 | i64 stored_watermark
//   | i64 restamp_token | i32 demander_class          (28 bytes total)
// A manifest that fails magic/version/size checks refuses BY NAME and reads as
// absent (caller recomputes; a corrupt manifest must never resurrect stale
// values silently).
//
// Key discipline: the key IS the future corecache directory name string
// (digits/'-' alphabet by construction, possibly lengthened by the arghash
// component); validated like ScratchStore keys with the limit raised to 96
// chars. Refusals are named, never sanitized (silent rewriting could collide
// two identities onto one manifest). No promotion path into corecache exists.
// ============================================================================

class IndCache {
public:
	// Demander classes (D11). Values are ORDERED for eviction: lower class is
	// harder-to-keep? NO -- lower class is evicted FIRST (automated yields to
	// human). Future classes slot between with explicit renumbering; do not
	// reuse retired numbers.
	enum DemanderClass {
		IDC_AUTOMATED = 0,   // parameter-search / optimization / script automation
		IDC_HUMAN     = 1    // GUI operators, chart work (higher persistence)
	};

	// Validity verdicts of Classify().
	enum UsePolicy {
		IU_FULL,          // cached series covers exactly the current inputs
		IU_PREFIX_EXTEND, // [0, valid_rows) trusted; recompute the tail beyond
		IU_RECOMPUTE      // trust nothing (named why)
	};

	struct Meta {
		int64 watermark = -1;        // input rows at store time (<0 = unset)
		int64 restamp   = 0;         // restamp token observed at store time
		int   demander  = IDC_HUMAN; // who demanded the computation
	};

	struct Verdict {
		UsePolicy use = IU_RECOMPUTE;
		int64 valid_rows = 0;   // meaningful under IU_PREFIX_EXTEND
		String why;             // always populated: the named reason either way
	};

	// Pure eviction-order view for RankIndEvictOrder (same discipline as
	// CacheBudget::EvictOrderView: no dereferences, harness exercises the very
	// function the future sweeper consumes).
	struct EvictView {
		int   demander;  // lower class evicts first (starvation rail)
		int64 last_seq;  // in-process recency; 0 = restart-discovered ages first
	};

	static String RootDir();               // realized <cwd>\tmp\indcache

	static bool ValidateKey(const String& key, String& why);

	// Write/replace this identity's manifest (creates the key dir). False +
	// named why on refusal/IO failure. Stamps recency.
	static bool StampManifest(const String& key, const Meta& meta, String& why);

	// Read + classify against current inputs. cur_restamp is the CURRENT restamp
	// token (0 until a real source lands -- see worklog boundary honesty). A
	// missing/unparseable manifest yields false + v.use=IU_RECOMPUTE + named why;
	// v.watermark carries the parsed watermark on true. Recency touched on parse.
	static bool CheckManifest(const String& key, int64 cur_rows, int64 cur_restamp,
	                          Verdict& v, String& why);

	// Pure classification, exposed for golden testing without touching disk.
	// Precondition-free: bad metas classify to IU_RECOMPUTE with named reasons.
	static Verdict Classify(const Meta& meta, int64 cur_rows, int64 cur_restamp);

	// Delete this identity's manifest (replan/reset). Empty dirs may remain.
	static bool DropKey(const String& key, String& why);

	// LRU-with-class-dominance sweep: remove manifests (oldest-last-used within
	// class; automated class wholly before human) until the tree fits max_bytes.
	// Returns bytes freed; max_bytes <= 0 disables. Thread-safe (internal lock).
	static int64 Sweep(int64 max_bytes);

	static int64 TotalBytes();             // scan-honest after crashes
	static String Describe();              // audit snapshot

	// Pure ranking: fills out_order with manifest indices, evict-first order.
	static void RankIndEvictOrder(const Vector<EvictView>& views, Array<int>& out_order);
};

// P7 headless verification harness (main.cpp dispatch; head-right-away slot).
// -indcache: classification goldens + starvation-rail proofs + manifest
// round-trip/corruption refusals + exact-bytes sweep proof + cap-bound storm.
// Audit tmp\indcache.txt. Optional tokens accepted, currently unused.
void IndCacheRun(const Vector<String>& tokens);

} // namespace Overlook

#endif // _Overlook_IndCache_h_