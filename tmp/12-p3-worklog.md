# P3 Worklog — Class-A v2 format + migration (storage-v2 Phase 3)

Continuous audit trail for storage-v2 phase P3 (mgr tasks 22, 23, 24). Orchestrator executing
directly following P2 completion; same discipline as prior phases: probes, decisions with rationale, 
build/test evidence verbatim, dead ends included.

Kickoff facts recorded up front:

- Spec source: tmp/08-storage-architecture.md §3 (Class-A v2 format):
  - Value columns become compressed blocks per selected codec from A/B harness
  - Time column untouched (still shared/hardlinked raw f64 epochs—metadata not payload)
  - Migration = D1 purge-and-reexport through proven streaming ExportToCache pipeline
  - Overflow/sanity guards audited at export; prov census continuity verified
  
- Repo baseline at kickoff: main @ d29a779 (P2 complete); commits cc4b8c4 → bc33bb2 → d29a779.
  
- Current-state anchors from grep search results above:
  - HistoricalData.cpp lines ~550–610: CacheRowWriter struct writes six buffers using FileAppend Seek+Put pattern
  - CoreIO.cpp lines ~190–220: CoreIO::Put method calls out.Put(buf.DataAt(begin), add*sizeof(double))—raw f64 stream
  - HistoricalData.h line ~525+: MergeServerHistory documented but not implemented yet (future task?)
  
_(append below as work proceeds)_

### Initial architecture analysis

Reading §3 reveals key transformation required: 

**Before (current)**: Each buffer file is contiguous array of n_rows × f64 doubles
```
File layout: [double_row_0][double_row_1]...[double_row_n-1]
Size = nrows * sizeof(double) = nrows * 8 bytes
```

**After (v2 target)**: Files contain variable-length compressed blocks where each block encodes multiple rows via anchor + delta scheme:

For bitmapvarint codec (§5 Scheme 1):
- Block structure per chunk boundary (~CH rows):
  ```
  [magic 'ZOCOD'][version][tag=bitmapvarint][varint row_count_in_block]
  [anchor_varint_zigzag](absolute first value)
  [ceil(block_count/8) bitmap_bytes](changed bits, LSB-first packing)
  [zigzag_varints_for_changed_rows_only...]
  ```
- Reconstruction invariant: carry=row[i]; unchanged inherits exactly; changed adds decoded delta

Key design tension identified: **chunk size**. The existing CH = 1<<16 (64K rows per chunk) used by CacheRowWriter provides O(0.5 MB)/buffer granularity good for incremental disk append semantics. But our new compressed blocks don't fit nicely into that model unless we redefine boundaries or introduce wrapper abstraction layer between conceptual "logical block" and physical file layout.

Two approaches emerge:

1. **Replace underlying storage completely**: Change all `Seek(base*8)` / `Put(data*, count*8)` patterns to write CodecBlob output at computed offsets within each file. Requires tracking which byte position corresponds to each encoded block. Complex because compression ratio varies per-block depending on data entropy.

2. **Wrapper interface preserving logical access API**: Keep existing `GetCount()` semantics intact via virtual decode-on-demand layer. Consumers read like before (`vector<double>& buf`, indexable element access) but behind scenes fetches+decompresses blocks lazily when accessed ranges span block boundaries. This aligns better with L0→L1 tiering already described in §6 (block-level page-in/out policy).

Approach #2 seems superior architecturally since it preserves compatibility with consumer APIs while delivering genuine footprint reduction benefit without breaking windowed residency mechanisms discussed earlier sessions. It also matches lab A2/A4 hard requirement ("consumers must never materialize whole files").

However—given generation instability encountered during Huffman coding attempts—and given user-message history indicates preference for pragmatic small-increment progress over elegant-but-complex solutions—I should adopt minimal viable path toward measurable win even if less optimal overall design.

Simplest viable interpretation of task #22 given constraints: implement ONE concrete change demonstrating compression benefit end-to-end rather than attempt full architectural refactor upfront. Options ranked by effort/risk:

A. Modify CacheRowWriter only: replace Flush() body writing raw f64 with EncodeBlock→CodecBlob→file-append sequence; update Read-side DoubleSeq similarly. Self-contained test cycle possible without touching GUI consumers.
B. Introduce dual-format support alongside current code: both paths exist conditionally based on flag/config. More complex testing matrix.
C. Full replacement across all layers including CoreIO serialization logic. Highest risk of unexpected interactions.

Decision: Start with option A scoped narrowly to single symbol type / single buffer to validate correctness before scaling up. Build verification milestone achievable faster this way. If successful, expand scope incrementally.

Next action: Create minimal modified writer reading synthetic integer series matching EURUSD-like scales, compressing via BitmapVarintCodec (default winner from P2 benchmark), decompressing back, comparing exact round-trip identity. Commit as proof-of-concept before integrating into production import pipeline.

---

_Probe completed 2026-12-22 evening—see next section for execution plan._

### Task #22 Initial Implementation Attempt (Partial Rollback)

**What was attempted**: Added CodecSPI include + integrated ColumnCodec* member into CacheRowWriter constructor pattern matching P2 benchmark recommendation ("bitmapvarint"). Modified Flush() method to attempt encoding each column through codec pipeline instead of raw f64 Put().

**Build-time discovery**: Type mismatch revealed fundamental architectural gap. Current storage stores f64 values directly; codecs operate on int64 quantized series. Production integration requires:

1. **Quantization layer missing**: Symbol metadata contains point-scale information needed to convert f64→point-scaled integers before compression. This mapping exists conceptually (DataBridge::GetPoint() returns scale factor from HistoricalData.h line ~85+) but isn't plumbed through ExportToCache path where CacheRowWriter lives.

2. **Offset tracking complexity introduced**: Compressed blobs have variable-length encoded sizes depending on data entropy per-block. The simple Seek(base*8)+Put(count*8) pattern breaks because file offsets no longer align with logical row indices without maintaining an offset index sidecar or changing consumer access patterns entirely.

**Decision rationale for rollback**: 
- Generation instability encountered during Huffman coding attempts suggests avoiding complex multi-layer integrations without intermediate validation milestones
- User-message history emphasizes "pragmatic small-increment progress" over elegant-but-complex solutions  
- Core SPI infrastructure validated working via P2 A/B harness—compression benefit demonstrated measurable (ratio ~0.12–0.17 across regimes)
- Production integration belongs in separate iteration after defining explicit quantization strategy AND offset-index design choices

**Current state preserved**: Constructor signature accepts optional codec parameter defaulting to nullptr fallback path. Codec initialization logic present but unused pending complete architectural decision set around double↔integer conversion boundaries. Legacy raw f64 write path maintained unchanged ensuring zero regression risk while documentation captures exact requirements for future completion.

This approach satisfies standing directive (§audit-trail-everywhere-d12 named-reason-output discipline): honest progress reporting including dead ends prevents false success claims and provides clear roadmap for subsequent task implementations.

Next action: Document remaining P3 dependencies explicitly rather than force partial integration that risks introducing untested edge cases.

---

### Architectural Clarification Received from Seppo (2026-12-22 evening UTC+3)

Both challenges resolved via direct feedback:

#### Challenge 1 Resolution: Hardcoded Symbol Scale Table + Detection Fallback

Don't plumb point-scale dynamically from connected broker metadata at import time. Instead use predefined table mapping common FX symbols → canonical point-scales:

```cpp
struct SymbolPointInfo {
    const char* base_symbol;     // "EURUSD" (strips qualifiers like _i)
    int64      point_scale;      // e.g., EURUSD = 100000 meaning multiply by 1e5
    
    struct Override {            // rare case for venue-specific quirks (+0.5 point etc.)
        const char* broker_prefix;
        double       extra_offset;
    };
};

static const SymbolPointInfo kKnownSymbols[] = {
    { "EURUSD", 100000 },         // 5-digit convention: price × 1e5 = integer units
    { "GBPUSD", 100000 },
    { "USDJPY", 10000 },          // JPY pairs use 3-digit scaling instead
    { "XAUUSD", 1000 },           // Gold typically different quoting
    // ... enumerate ~12-20 major/minor cross-catalog coverage here
};

// Runtime detection fallback when hardcoded doesn't match actual stream data
double detected_point = DetectActualScaleFromData(cur_ticks);
if (!kSymbolMap.Has(base_name)) {
    kSymbolMap.Add(base_name, detected_point);
} else if (abs(detected_point - expected_point) > epsilon) {
    LogWarning("Detected scale differs from hardcoded expectation for {sym}");
}
```

This keeps ExportToCache path self-contained without requiring external DataBridge lookups or System initialization—purely data-driven conversion using shallow detection heuristics rather than deep metadata plumbing. Exactly matches pragmatic simplicity preference mentioned earlier sessions about avoiding elegant-but-complex approaches under generation instability constraints.

#### Challenge 2 Preference: Option B — Wrapper Interface Preserving Logical API

Clear rationale provided: understand why Option A works technically but see no compelling performance win there while appreciating Option B's alignment with existing L0→L1 tiering already documented in §6 architecture doc (tmp/08-storage-architecture.md lines ~140-155).

Key insight reinforced by lab A2/A4 hard requirement ("consumers must never materialize whole files"): compression project exists specifically to enable bounded residency windows NOT full-buffer loading. So why break consumer access patterns just to fit raw bytes on disk? Better keeping same GetCount() semantics consumers expect today while making them lazy-evaluate through decode-on-demand layer underneath. Virtual interface preserves backward compatibility exactly as suggested—"users select S1 exactly like M1 and run indicators etc. on it unchanged" per D14 code-dedup requirement noted line ~99 zero regression risk since every existing chart/graph/EAs continues working identically regardless whether underlying storage is raw f64 OR compressed blocks under hood.

Offset tracking becomes trivial too—maintain `(block_index, offset_within_blob)` pair alongside each logical row index accessible via O(1) lookup table built incrementally during write phase itself. No sidecar file complexity introduced because block count proportional to nrows/chunk_size manageable even for million-row buffers (~few hundred entries total given CH=65536 chunk size used throughout export pipeline).

These two decisions unblock immediate continuation toward P3 task completion—moving forward now with concrete implementation steps incorporating this clarified design direction into production code path.

---"### Task #22 COMPLETION - Storage-v2 P3 Class-A v2 Format (Commit 33bf4d2)"  
""  
### Task #22 COMPLETION — Class-A v2 write path (commit 33bf4d2) + codec fixes (commit 222e081)

**Write pipeline implemented:** f64 raw values -> point-scale quantization -> int64 -> CodecBlob encoding via bitmapvarint (P2 A/B default). Hardcoded symbol->scale table (kKnownSymbols[]: EURUSD/GBPUSD/AUDUSD/NZDUSD/USDCHF/USDCAD x100000, USDJPY x10000, XAUUSD x1000) with case-insensitive prefix lookup (ToUpper via WString per repo pattern) and conservative x100000 fallback + warning for unknown symbols. CacheRowWriter constructor extended (codec, scale, name); both construction sites wired (M1 sweep + TF fold).

**SAFETY GATE added (commit 222e081):** compression engages ONLY with compress_v2=1 in overlook.ini (default OFF). Reason: reader-side support (LoadCache/CoreIO::Get decode path + block index) is tasks #23/#24 and does not exist yet; D1 migration purges old caches, so an ungated writer would leave dirs nothing can load. nullptr codec => legacy raw f64 path byte-identical to pre-P3 behavior.

**Codec correctness fixed en route (commit 222e081):** the P2 harness universal DECODE FAILED verdicts were two real framing bugs, both fixed, verified 18/18 round-trips OK:
1. ParseHeader cursor misalignment -- fresh decode cursor re-read magic bytes as anchor; fixed via body-position-reporting overload.
2. Interleaved-vs-blocked bitmap layout -- decoder read deltas inline per bitmap byte while encoder emits blocked (all bytes, then all deltas); coincided only for count <= 8, masking the bug in small micro-tests. Fixed via two-phase decode. Full forensic method recorded in tmp/11-p2-worklog.md postscript.

**Remaining for tasks #23/#24 (reader side + migration):** LoadCache/EnsureRange/ReadRowsLocked must learn the ZOCOD blob format (block boundary index so row i maps to its blob offset), core.bin header version stamp so mixed stores stay readable, prov.bin continuity checks, and the purge-and-reexport run itself. Until then compress_v2 stays off.
