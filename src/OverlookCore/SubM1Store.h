#ifndef _Overlook_SubM1Store_h_
#define _Overlook_SubM1Store_h_

#include "CodecSPI.h"
#include "CacheV2.h"

namespace Overlook {

// ============================================================================
// Storage-v2 P5 task #27: class-B sub-M1 store (S1/S5/S15/S30) -- shared
// module owning the row-chunk cache writer + class-B layout contract.
// Doc: tmp/08-storage-architecture.md §4; decisions D-P5-27-1..4 in
// tmp/15-p5-worklog.md.
//
// D-P5-27-1: class-B REUSES the class-A v2 physical machinery wholesale
// (this writer + ZOIDX sidecars + registry decode + CacheBudget/L1 wiring +
// -v2audit classification + merge guards). "Designed independently" (§4)
// governs TIMELINE conventions only -- no global-timeline consolidation at
// S1 density. CacheRowWriter lives HERE since both the M1+ import pipeline
// (HistoricalData.cpp) and the S1 recorder daemon (#28) link it.
//
// D-P5-27-2 column-role contract for a class-B directory (by convention;
// enforced by the -subm1bench harness):
//   buf 0 = open          buf 3 = spread (primary venue ask-bid -- spread
//   buf 1 = low              lives OUTSIDE price vectors per §4; one store
//   buf 2 = high           dir PER VENUE so identity is structural)
//   Price columns are BID-side since 2026-12-25 (Seppo ruling): single-side
//   fold matching the imported corpus / server .hst convention; spread slot
//   reconstructs ask exactly (ask = bid + sprd). Pre-ruling stores written
//   ask-side by the daemon were rewritten wholesale from the raw capture.
//   buf 4 = time          epoch SECONDS, raw f64 forever (§3 metadata-not-
//                         payload rule carries over verbatim; NO sidecar)
//   buf 5 = tick_count    ticks folded into that second -- the thin-hour
//                         detector's input (empty/partially-filled seconds
//                         are MARKED via provenance, never interpolated)
// Close derives as next-row-open exactly like class A (no stored column).
// Derived granularities (#29, D14) get their own dirs (S5/S15/S30 suffix),
// produced by folding recorded S1 through the SAME writer -> every reader
// path (CacheBudget funnel, L1, indicators) sees them unchanged.
//
// D-P5-27-3 real-vs-sim separation is PROVENANCE-level: ProvCode 7
// PROV_S1_REAL_TICK / 8 PROV_S1_SIMULATED (Provenance.h). Real stores never
// carry sim rows by construction (separate dirs); simulated data is capped
// + regenerable (D5/D6) -- caps live below as policy constants, enforcement
// belongs to the write paths (#28/#29).
// ============================================================================

// Simulated-store retention policy (D5): REAL S1 is kept losslessly forever
// (no constant, no cap). SIMULATED/backfilled stores are capped and fully
// regenerable -- a sweep may delete any simulated store outright; provenance
// markers make deletion non-lossy for the training corpus.
static const long long kSimS1MaxRowsPerStore = 50LL * 1000 * 1000; // ~578 days of seconds

// ---------------------------------------------------------------------------
// SERVER-day-boundary stamps (D-P5-27-4, lab A3): swap postings roll on
// VENUE-local midnight, never the UTC grid day. The recorder observes each
// server-day rollover and appends the boundary's epoch second here; consumers
// (later phase) binary-search this list instead of re-deriving broker offsets.
// Format v1 (LE, plain bytes): u32 magic 'SDAY' | u32 version(=1) |
//   u32 count | count x i64 epoch_second. Tiny (a year of daily boundaries
//   = 365*12 bytes); rewritten whole on flush, not appended incrementally.
bool WriteDayStamps(const String& dir, const Vector<long long>& epochs);
bool LoadDayStamps(const String& dir, Vector<long long>& out);

// Class-B directory naming: <root>\<venue>-<sym>-S<seconds>. root defaults to
// GetOverlookFile("subm1") when empty. Creates the directory (RealizeDirectory).
String SubM1DirOf(const String& root, const String& venue, const String& sym, int gran_seconds);

// ---------------------------------------------------------------------------
// Row-chunk cache writer (MOVED here from HistoricalData.cpp's anonymous
// namespace -- P5 #27 relocation, call sites unchanged). Appends rows to the
// six value files of a cache dir ("0-<buf>-0.bin", byte-identical naming to
// CoreIO::Put) through fixed chunks (~0.5 MB per buffer) instead of
// materializing whole buffers. Legacy mode (codec==nullptr) writes raw f64
// Seek+Put exactly like pre-storage-v2; compressed mode quantizes by
// point_scale (ROUNDING, round-half-away-from-zero) and stack-appends codec
// blobs with ZOIDX sidecar entries persisted by the destructor -- ONLY on a
// fully successful run (half-indexed stores refuse by omission). Buffer j==4
// (kTimeBuf) is ALWAYS raw fixed-width f64: time is metadata, never payload.
// ---------------------------------------------------------------------------
struct CacheRowWriter {
	static const int CH = 1 << 16;   // rows per chunk (~0.5 MB per buffer)
	FileOut f[6];                    // class-A roles: open, low, high, vol, time, new
	                                 // (class-B roles documented in the banner above)
	double col[6][CH];
	int fill;
	long long written;               // rows flushed to disk
	bool ok;

	// Storage-v2 P3 Task #22: Compressed block encoding integration point.
	ColumnCodec* codec;              // nullptr => legacy raw-f64 writes (safety gate)

	// Quantization parameters set during construction based on symbol metadata lookup.
	int64    point_scale;             // Multiply raw price by this → integer units
	String   sym_name_for_logging;    // For warning messages when detection deviates

	// Storage-v2 P3 task #23: sequential blob layout bookkeeping. Compressed
	// files stack blobs from offset 0 with NO Seek ever again; pos[j] tracks
	// each file's append frontier, ents[j] collects the block-boundary entries
	// persisted as ".bin.idx" sidecars by ~CacheRowWriter.
	static const int kTimeBuf = 4;
	String   fpath[6];                // full path per value file (sidecar derivation)
	long long pos[6];                 // next append byte offset per file
	Vector<V2IdxEntry> ents[6];       // per-file block index (compressed bufs only)

	explicit CacheRowWriter(const String& dir, ColumnCodec* c = nullptr,
	                         int64 scale = 100000, const String& name = "") :
	    fill(0), written(0), ok(true), codec(c), point_scale(scale),
	    sym_name_for_logging(name) {

		for (int j = 0; j < 6; j++)
			pos[j] = 0;

		for (int j = 0; j < 6; j++) {
			String file = AppendFileName(dir, Format("%d-%d-%d.bin", 0, j, 0));
			fpath[j] = file;
			if (!f[j].Open(file))
				ok = false;
		}

		// TASK #23 FIX (safety gate): NO auto codec creation here. A nullptr
		// codec means legacy raw-f64 writes -- the compress_v2=false gate at
		// both construction sites depends on this staying nullptr.

		if (!sym_name_for_logging.IsEmpty()) {
			String mode = codec ? String("compressed") : String("legacy-raw-f64");
			LOG("CacheRowWriter initialized: sym=" + sym_name_for_logging +
			    " scale=x" + IntStr(point_scale) +
			    " codec=" + String(codec ? codec->Name() : "(none)") +
			    " mode=" + mode);
		}
	}

	~CacheRowWriter() {
		// Persist sidecar indexes ONLY for a fully successful compressed run
		// (task #23). Half-indexed stores are worse than none: refuse by
		// omission rather than publish an index that lies.
		if (!codec || !ok || written <= 0)
			return;
		for (int j = 0; j < 6; j++) {
			if (j == kTimeBuf || ents[j].IsEmpty())
				continue;
			if (!WriteV2Index(V2IndexPathOf(fpath[j]), point_scale, ents[j]))
				Cout() << "ERROR: V2 index write failed sym=" + sym_name_for_logging +
				       " file=" + fpath[j] + "\n";
		}
	}

	void Add(double o, double l, double h, double v, double t, double is_new) {
		col[0][fill] = o;
		col[1][fill] = l;
		col[2][fill] = h;
		col[3][fill] = v;
		col[4][fill] = t;
		col[5][fill] = is_new;
		if (++fill == CH)
			Flush();
	}

	void Flush() {
		if (!ok || !fill)
			return;

		long long base = written;

		bool use_compression = (codec != nullptr);

		if (use_compression) {
			// Sequential blob append (task #23): NO Seek on compressed files.
			for (int j = 0; j < 6; j++) {
				if (j == kTimeBuf) {
					// §3 contract: time stays raw shared-grid f64 forever.
					f[j].Seek(base * sizeof(double));
					f[j].Put(col[j], fill * sizeof(double));
					continue;
				}

				// ROUNDING quantization (task #23 fix): truncation lost a unit
				// when col*scale landed a hair below an integer tick.
				Vector<int64> quantized(fill);
				for (int i = 0; i < fill; i++) {
					double s = col[j][i] * (double)point_scale;
					quantized[i] = (int64)(s >= 0 ? s + 0.5 : s - 0.5);
				}

				CodecBlob encoded_blob;
				if (!codec->EncodeBlock(quantized.Begin(), fill, encoded_blob)) {
					ok = false;
					Cout() << "ERROR: Codec encode failed for sym=" + sym_name_for_logging +
					       " buffer=" + IntStr(j) + " rows=" + IntStr(fill) + "\n";
					break;
				}

				V2IdxEntry e((long long)pos[j], (long long)encoded_blob.Size(), fill);
				ents[j].Add(e);
				pos[j] += encoded_blob.Size();

				// Disk boundary: put moves BYTES; pack via ExtractBytes
				// (byte-width trap documented on CodecBlob::ExtractBytes).
				Vector<unsigned char> pack;
				encoded_blob.ExtractBytes(pack);
				f[j].Put(pack.Begin(), pack.GetCount());
			}

			written += fill;
			fill = 0;
		} else {
			// Legacy raw f64 write path preserved as fallback (zero regression).
			for (int j = 0; j < 6; j++) {
				f[j].Seek(base * sizeof(double));
				f[j].Put(col[j], fill * sizeof(double));
			}

			written += fill;
			fill = 0;
		}
	}

	long long Rows() const { return written + fill; }
};

// -subm1bench headless verification harness (P5 #27): synthetic per-second
// corpus through the REAL writer -> class-B dir contract, compressed + legacy
// round-trips via the REAL CacheV2 readers, mixed real/sim provenance census,
// day-stamp sidecar round-trip, sim-cap policy sanity. Audit bin\tmp\
// subm1-bench.txt. Optional token[0] = row count override (default 150000 =
// multi-blob + tail like -v2rt).
void SubM1BenchRun(const Vector<String>& tokens);

} // namespace Overlook

#endif // _Overlook_SubM1Store_h_