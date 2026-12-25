#ifndef _Overlook_CodecSPI_h_
#define _Overlook_CodecSPI_h_

#include "Common.h"

namespace Overlook {

// ============================================================================
// Storage-v2 P2: generic pluggable codec interface for ONE integer value column
// block (doc tmp/08-storage-architecture.md §5 / D4). The storage layer feeds
// quantized-int series (point-scaled prices/volumes etc.) column-by-column; the
// codec turns a BLOCK of them into bytes and back. Both schemes shipped fully
// (D4a bitmap+varint zero-collapse, D4b Huffman-over-deltas); which one produced
// a given blob is recorded IN THE BLOB ITSELF so mixed stores stay readable
// (§5 requirement) without any sidecar metadata.
//
// Blob framing shared by every scheme (little-endian throughout):
//   [u32 magic 0x444F435A 'ZOCOD'] [u8 format_version] [u8 codec_tag]
//   [varint row_count]               ; zigzag-free plain varint
//   [scheme-specific body...]        ; self-describing from here on
//
// Chunked-decode discipline (lab A2/A4, HARD requirement): consumers must never
// materialize whole files. All decode entry points operate on single blocks or
// caller-provided windows; DecodeWindow() exists precisely so L1/L2 tiering can
// page in only the rows it touches. Whole-file iteration belongs to the future
// block-index store (P3/P4 task #26), built ON TOP of these primitives.
//
// Reliability notes carried from P1 lessons (tmp/10-p1-worklog.md):
// - Every struct stored in a Vector<T> carries the Moveable<> relocation tag
//   this fork's container machinery trusts (see VenueRegistry.h top comment).
// - No free Mid(String,int[,int]) in this tree; member syntax only.
// ============================================================================

// Raw byte buffer kept allocation-simple on purpose: Vector<unsigned> avoids
// betting on U++ Bytes availability quirks across forks while staying trivially
// copyable/relocatable for containers. Access is exclusively via [] / GetCount
// so nothing depends on exotic Vector member spellings in this tree.
struct CodecBlob : Moveable<CodecBlob> {
	Vector<unsigned> b;

	// Vector in this U++ fork has a user-defined move constructor, which
	// IMPLICITLY DELETES its copy ctor/operator=. Any struct carrying a Vector
	// member therefore needs hand-rolled element-wise copy semantics (build
	// error C2280 at Vcont.h(168) otherwise -- hit by the P4 -l1bench corpus
	// fetcher copying blobs). Same pattern proven in CacheBudget.cpp stash
	// handling (SetCount + explicit loop).
	CodecBlob() {}
	CodecBlob(const CodecBlob& src) { CopyFrom(src); }
	CodecBlob& operator=(const CodecBlob& src) {
		if (this != &src)
			CopyFrom(src);
		return *this;
	}
	void CopyFrom(const CodecBlob& src) {
		int n = src.b.GetCount();
		b.SetCount(n);
		for (int i = 0; i < n; i++)
			b[i] = src.b[i];
	}

	unsigned Size() const { return (unsigned)b.GetCount(); }
	void Reserve(int n) { b.Reserve(n); }
	void PushByte(unsigned v) { b.Add(v & 0xFF); }
	unsigned At(int i) const { return b[i]; }
	// Append raw memory span.
	void Append(const void* src, int len) {
		const unsigned char* p = (const unsigned char*)src;
		for (int i = 0; i < len; i++) b.Add(p[i]);
	}
	// Pack payload into a contiguous byte image for raw stream IO.
	// TRAP (hit twice in P3 task #23): Vector<unsigned> elements are FOUR bytes
	// wide while FileOut::Put/FileIn::Get move BYTES -- passing b.Begin() with a
	// GetCount() byte length silently truncates/corrupts. Always extract through
	// here (or copy byte-by-byte) at every disk boundary, both directions.
	void ExtractBytes(Vector<unsigned char>& out) const {
		int n = b.GetCount();
		out.SetCount(n);
		for (int i = 0; i < n; i++)
			out[i] = (unsigned char)(b[i] & 0xFF);
	}
};

// Read cursor over an existing blob shared by every decode entry point.
struct BlobCursor : Moveable<BlobCursor> {
	const CodecBlob* blob;
	int pos;

	BlobCursor() : blob(nullptr), pos(0) {}
	explicit BlobCursor(const CodecBlob& src) : blob(&src), pos(0) {}

	// Bounds-checked single byte fetch; false at/past EOF.
	bool Peek(unsigned& out) const {
		if (!blob || pos < 0 || pos >= (int)blob->Size()) return false;
		out = blob->At(pos);
		return true;
	}
	bool Skip(int n = 1) { // bounds-checked advance; false if would overrun
		if (!blob || n < 0 || pos + n > (int)blob->Size()) return false;
		pos += n;
		return true;
	}
	int Remaining() const { return blob ? (int)blob->Size() - pos : 0; }
};

// Plain unsigned-varint writers/readers (LEB128-style, 7 data bits per byte,
// high bit = continuation). Zigzag variant maps signed deltas onto small ints.
// Readers fail loudly (false + untouched output) on truncation rather than
// guessing -- corrupted blocks must never silently produce plausible numbers.
void WriteVarUInt(CodecBlob& out, uint64 v);
bool ReadVarUInt(BlobCursor& cur, uint64& out);
void WriteVarInt(CodecBlob& out, int64 v);                  // zigzag wrapped
bool ReadVarInt(BlobCursor& cur, int64& out);

// Abstract single-column codec. Implementations MUST be exact-lossless over
// their input domain and deterministic (same input -> identical bytes) so the
// A/B harness numbers mean something. Tag values are part of the persisted
// format: NEVER reuse or renumber an existing tag.
class ColumnCodec {
public:
	virtual ~ColumnCodec() {}

	// Human name for audit streams ("bitmapvarint", "huffmandelta"...).
	virtual String Name() const = 0;

	// Persisted codec_tag byte (blob header field 2). Stable forever.
	virtual unsigned Tag() const = 0;

	// Encode ONE block of exactly-count quantized integers starting AT anchor
	// semantics chosen per scheme (bitmap+varint treats ints[0] as absolute
	// anchor carrying forward; see impl comments). Returns true on success.
	virtual bool EncodeBlock(const int64* ints, int count, CodecBlob& out) = 0;

	// Decode ONE complete blob produced above into caller-owned window buffer
	// sized for the encoded row count. Row-count mismatch vs buffer capacity
	// contract => caller passes its own length via DecodeWindowEx overload
	// below; base path decodes whatever the blob declares.
	virtual bool DecodeBlock(const CodecBlob& blob, int64* window_out) = 0;

	// Lazy WINDOW decode (§6 access shapes): pull rows [from, from+n) of a
	// logical block-stream WITHOUT decoding untouched neighbours where the
	// scheme allows skipping. Baseline implementations may decode-and-slice
	// (still O(block)); smarter schemes optimize later behind this seam.
	virtual bool DecodeWindow(const CodecBlob& blob, int from, int n,
	                          int64* window_out) {
		BlobCursor probe(blob);
		int total = 0;
		uint64 magic = 0;
		if (!ReadVarUInt(probe, magic)) return false;      // magic placeholder slot
		return false; // overridden in concrete classes with real parse paths
	}

	// Public header inspector for self-describing blobs (§5 mixed-store readability):
	// validates magic/version then reports WHICH codec tag produced the blob plus its
	// declared row count, WITHOUT assuming any particular codec up front. Registry-
	// driven decode paths (storage-v2 P4 L1WindowCache) discover the scheme FROM the
	// blob and look it up via CodecRegistry::ByTag before calling DecodeBlock.
	static bool InspectHeader(const CodecBlob& blob, unsigned& out_tag, int& out_count);

protected:
	// Shared header parse used by subclasses & registry validation: verifies
	// magic/framing basics then reports declared row count. Advances nothing
	// beyond header consumption itself. The 4-arg overload ALSO reports the
	// exact byte offset where the scheme body starts (varint count width
	// varies per blob -- callers need this to position their own cursor;
	// without it a fresh cursor re-reads magic as body data).
	static bool ParseHeader(const CodecBlob& blob, unsigned expect_tag, int& out_count);
	static bool ParseHeader(const CodecBlob& blob, unsigned expect_tag, int& out_count, int& out_body_pos);
};

// Registry of compiled-in codecs keyed by persisted tag. Lookup by tag walks
// the table once per process startup worst-case (tiny). Order decides nothing
// except duplicate-tag detection during registration asserts below.
class CodecRegistry {
public:
	struct Entry : Moveable<Entry> {
		unsigned tag;
		String   name;
		ColumnCodec* codec;   // owning module keeps static instances alive
	};

	static void Register(unsigned tag, const String& name, ColumnCodec* codec);
	static ColumnCodec* ByTag(unsigned tag);
	static ColumnCodec* ByName(const String& name);
	static const Vector<CodecRegistry::Entry>& Entries();
	static String DescribeAll();      // audit-friendly one-line-per-codec dump

private:
	static Vector<CodecRegistry::Entry> s_entries;
};

// Concrete scheme tags (persisted; do not renumber):
enum {
	CODEC_TAG_BITMAPVARINT = 1,   // D4a
	CODEC_TAG_HUFFMANDELTA = 2,   // D4b
};

// Bootstrap every compiled-in scheme into the registry. Registration is done
// exclusively by the Create*Codec() factories below -- a PROCESS THAT ONLY
// READS stores would otherwise never instantiate a factory, leaving s_entries
// empty while blobs on disk carry live tags (hit 2026-12-25: GraphDump reading
// a previously -imported corecache refused every page-in with ByTag(1)==null;
// the reader-pass discipline documented in HistoricalData.cpp SeedSubm1Run is
// too easy to forget at each new call site). Factories hand out permanent
// function-static instances and re-registration of the SAME instance is a
// silent no-op, so this helper is safe to call anywhere, any number of times.
// Every registry-driven decode seam (CacheV2 DecodeBlobAt, L1WindowCache
// Acquire) must call it BEFORE its ByTag lookup.
void EnsureBuiltinCodecRegistrations();

// ---- Scheme 1 (task #19): bitmap + varint deltas off a block anchor --------
// Per-block "changed?" bitmap, 1 bit/row LSB-first packed; unchanged rows emit
// NO payload bytes (zero-collapse, D4 keyword). Body layout after shared header:
//   [varint anchor_value (= ints[0], zigzag-wrapped)]
//   [ceil(count/8) bitmap bytes]
//   [concatenated zigzag-varints for changed rows only, in row order]
// Reconstruction: carry = anchor; for each row set-carry += delta else carry
// stays -- exact, drift-free, random access preserved at block granularity.
ColumnCodec* CreateBitmapVarintCodec();

// ---- Scheme 2 (task #20): Huffman over deltas -------------------------------
// Delta stream (every row vs previous reconstructed value, incl. zeros) gets
// entropy-coded per-block with canonical Huffman tables derived FROM THE BLOCK'S
// OWN histogram; rare/uncommon symbols escape to raw zigzag varints after an
// ESCAPE code. Alphabet cap documented in impl; MSB-first bit packing.
ColumnCodec* CreateHuffmanDeltaCodec();

} // namespace Overlook

#endif // _Overlook_CodecSPI_h_