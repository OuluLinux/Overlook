#ifndef _Overlook_CacheV2_h_
#define _Overlook_CacheV2_h_

#include "CodecSPI.h"

namespace Overlook {

// ============================================================================
// Storage-v2 P3 task #23: block-boundary index + reader path for compressed
// value files (doc tmp/08-storage-architecture.md §3 Class-A v2 format).
//
// Layout contract:
//   - Value files written with compression hold SEQUENTIAL ZOCOD blobs from
//     offset 0 (one blob per writer flush; variable length each).
//   - A sidecar "<valuefile>.idx" maps logical rows to blob bytes:
//       [magic 'Z','O','I','X'][u8 ver=1][i64 point_scale][u32 count]
//       count x { i64 byte_offset, i64 byte_len, i32 rows }   (all LE)
//   - Sidecar ABSENCE is the format discriminator: legacy raw-f64 stores have
//     no sidecar and keep the fixed-width Seek(row*8) access exactly as before
//     (mixed stores readable, §5). The quantization scale travels IN the
//     sidecar so a future change to kKnownSymbols[] can never silently rescale
//     old caches (D-P3-23-2 in tmp/12-p3-worklog.md).
//   - Decode honours the lab A2/A4 chunked contract: ReadV2Range touches only
//     the blobs spanning [lo..hi]; nothing else is decoded or materialized.
//
// Precision contract (D-P3-23-6): round-trip is bit-exact for inputs whose
// scaled representation is integral within float noise -- tick-precision
// prices, integer volumes, 0/1 flags. Sub-tick fractions are lost by design
// (integer persistence is the settled format decision).
//
// Fork constraints honored: Moveable<> on Vector elements, no Map<>, no
// lambdas, element-wise copies instead of Vector copy-assign, IntStr numerics,
// FileIn::Get returns ACTUAL byte count (short reads guarded explicitly).
// ============================================================================

struct V2IdxEntry : Moveable<V2IdxEntry> {
	long long offset = 0;   // byte offset of the blob inside the value file
	long long len = 0;      // blob byte length (exact -- random access needs it)
	int rows = 0;           // logical rows carried by this blob

	V2IdxEntry() {}
	V2IdxEntry(long long o, long long l, int r) : offset(o), len(l), rows(r) {}
};

// Sidecar path for a value file ("...\0-1-0.bin" -> "...\0-1-0.bin.idx").
String V2IndexPathOf(const String& value_file);

// Existence probe (opens the sidecar; false when absent/unreadable). Called on
// page-in paths -- one stat-cost open per cold access is negligible next to any
// decode; caching the verdict behind a Buffer flag is a later optimization.
bool HasV2Index(const String& value_file);

long long V2IndexTotalRows(const Vector<V2IdxEntry>& entries);

// Index of the entry carrying absolute row `row` (cumulative rows strictly
// increase; binary search). -1 when out of range.
int FindV2Entry(const Vector<V2IdxEntry>& entries, int row);

bool WriteV2Index(const String& idx_path, int64 scale, const Vector<V2IdxEntry>& entries);
bool LoadV2Index(const String& idx_path, int64& scale_out, Vector<V2IdxEntry>& entries_out);

// Windowed read: rows [lo..hi] inclusive dequantized to doubles (q / scale).
// Decodes ONLY spanning blobs. False on any structural failure (missing/corrupt
// index or blob, codec not compiled in, count mismatch) -- callers surface a
// miss rather than publishing plausible zeros.
bool ReadV2Range(const String& value_file, int lo, int hi, Vector<double>& out);

// Whole-file sequential decode into `out` (SetCount + indexed fill; replaces
// content). Returns row count via true/false + out.GetCount().
bool ReadV2All(const String& value_file, Vector<double>& out);

// -v2rt headless harness (implemented beside CacheRowWriter in
// HistoricalData.cpp so the test drives the REAL production writer + these
// REAL reader primitives end-to-end). Optional token[0] = row count override.
void V2RoundTripRun(const Vector<String>& tokens);

// -v2audit headless census probe (P3 task #24): classifies every corecache
// dir LEGACY/V2/MIXED, enforces cross-column row alignment + prov continuity,
// writes tmp/v2audit.txt. Read-only; optional token[0] = alternative cache root.
void V2AuditRun(const Vector<String>& tokens);

// ---------------------------------------------------------------------------
// P4 task #26: real-consumer wiring of L1 through the disk-backed fetch seam.
//
// ZocodBlockFetcher (installed once via L1WindowCache::SetFetcher by the
// lazy installer below) turns an L1Key{file_path, block} into the COMPRESSED
// blob bytes; decode stays inside L1WindowCache::Acquire's registry seam --
// same "one tiering brain" contract as the bench fetcher.
//
// V2ReadRowsThroughL1 serves absolute rows [lo..hi] of a sidecar'd value file
// window-by-window THROUGH L1: each intersecting blob-entry is Acquire()d
// (hit or miss+fetch), quantized windows concatenate, and dequantization uses
// the scale stored IN the sidecar (same discipline as ReadV2Range). Returns
// false -- with a named ReleaseLog refusal -- on ANY structural failure
// (no sidecar, unreadable index, Acquire failure); callers fall back to the
// direct ReadV2Range path rather than serving degraded data. Whole-file
// materialization (ReloadBufferLocked -> ReadV2All) deliberately BYPASSES L1:
// full promotion already lands in L2 f64 residency, caching every block in
// L1 too would double-reside the same history.
bool V2ReadRowsThroughL1(const String& value_file, int lo, int hi, Vector<double>& out);

// Idempotent: installs the ZOCOD fetcher into the global L1 instance if none
// is set yet. Called lazily by V2ReadRowsThroughL1; safe headless.
void V2InstallZocodFetcher();

// -l1wire headless verification harness (implemented beside CacheRowWriter in
// HistoricalData.cpp so it drives the REAL writer + REAL wired reader path):
// production-named compressed corpus -> chart-span page-in shapes (cold exact
// + warm hits + blob-straddling windows), live-EA last-N pinning under forced
// sweeps, legacy named-refusal guard. Optional token[0] = row count override.
void V2WireRun(const Vector<String>& tokens);

} // namespace Overlook

#endif // _Overlook_CacheV2_h_