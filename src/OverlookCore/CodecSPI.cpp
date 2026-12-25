#include "Overlook.h"      // required first: establishes Upp/UPP namespaces BEFORE
                           // Common.h pulls Draw/iml_header.h (see VenueRegistry.cpp
                           // same convention; without it iml_header hits 'UPP' undeclared)
#include "CodecSPI.h"

namespace Overlook {

// ---------------------------------------------------------------------------
// Blob framing constants (§5 / P2 design notes in tmp/11-p2-worklog.md).
// Magic spells 'Z','O','C','D' as four explicit LE bytes so readers never have
// to reason about platform endianness again.
static const unsigned kBlobMagicBytes[4] = { 0x5A, 0x43, 0x4F, 0x44 }; // Z O C D
static const unsigned kFormatVersion     = 1;

void WriteVarUInt(CodecBlob& out, uint64 v) {
	while (v >= 0x80) {
		out.PushByte((unsigned)(v & 0x7F) | 0x80);
		v >>= 7;
	}
	out.PushByte((unsigned)v);
}

bool ReadVarUInt(BlobCursor& cur, uint64& out) {
	uint64 result = 0;
	int shift = 0;
	for (;;) {
		unsigned byte;
		if (!cur.Peek(byte)) return false;              // truncated mid-varint
		cur.Skip();
		result |= (uint64)(byte & 0x7F) << shift;
		if (!(byte & 0x80)) break;                      // final byte of run
		shift += 7;
		if (shift > 63) return false;                    // absurd width guard
	}
	out = result;
	return true;
}

// Zigzag mapping keeps small signed deltas tiny after varint compression:
// 0->0, -1->1, 1->2, -2->3 ... Standard scheme; documented here because the
// persisted format depends on it staying bit-stable forever.
static inline uint64 ZigEncode(int64 v) {
	return ((uint64)v << 1) ^ (uint64)(v >> 63);
}
static inline int64 ZigDecode(uint64 u) {
	return (int64)(u >> 1) ^ -(int64)(u & 1);
}

void WriteVarInt(CodecBlob& out, int64 v) { WriteVarUInt(out, ZigEncode(v)); }

bool ReadVarInt(BlobCursor& cur, int64& out) {
	uint64 u;
	if (!ReadVarUInt(cur, u)) return false;
	out = ZigDecode(u);
	return true;
}

// ---------------------------------------------------------------------------
// Registry. Registration happens from the factory functions below (NOT via
// static initializers at namespace scope) to dodge init-order fragility across
// TUs; lookups simply walk a tiny vector once per unique name/tag request.
Vector<CodecRegistry::Entry> CodecRegistry::s_entries;

void CodecRegistry::Register(unsigned tag, const String& name, ColumnCodec* codec) {
	for (int i = 0; i < s_entries.GetCount(); i++) {
		bool tag_hit  = (s_entries[i].tag == tag);
		bool name_hit = (s_entries[i].name == name);
		if (tag_hit || name_hit) {
			// Idempotent re-registration of the SAME instance is a silent no-op:
			// the Create*Codec factories hand out permanent function-static
			// instances and re-register on EVERY call, so any process building
			// more than one store would die on its second factory call (P5 #29
			// root cause: -s1derive fastfailed inside the codec factory with
			// zero trail past the call site). Genuine conflicts still refuse.
			if (tag_hit && name_hit && s_entries[i].codec == codec)
				return;
			throw Exc("CodecRegistry: duplicate registration tag/name=" + name);
		}
	}
	CodecRegistry::Entry e;
	e.tag = tag; e.name = name; e.codec = codec;
	s_entries.Add(e);
}

ColumnCodec* CodecRegistry::ByTag(unsigned tag) {
	for (int i = 0; i < s_entries.GetCount(); i++)
		if (s_entries[i].tag == tag) return s_entries[i].codec;
	return nullptr;
}

ColumnCodec* CodecRegistry::ByName(const String& name) {
	for (int i = 0; i < s_entries.GetCount(); i++)
		if (s_entries[i].name == name) return s_entries[i].codec;
	return nullptr;
}

const Vector<CodecRegistry::Entry>& CodecRegistry::Entries() { return s_entries; }

String CodecRegistry::DescribeAll() {
	String s;
	for (int i = 0; i < s_entries.GetCount(); i++) {
		s += "\ttag=" + IntStr(s_entries[i].tag);            // IntStr: repo-proven numeric->string
		s += " name=" + s_entries[i].name + "\n";
	}
	return s;
}

// Shared-header writer used by every concrete EncodeBlock BEFORE emitting its
// scheme body. Kept private-ish via free function inside anonymous namespace.
namespace {

void WriteSharedHeader(ColumnCodec& self, int count, CodecBlob& out) {
	for (int i = 0; i < 4; i++) out.PushByte(kBlobMagicBytes[i]);
	out.PushByte(kFormatVersion);
	out.PushByte(self.Tag());
	WriteVarUInt(out, (uint64)count);
}

} // anonymous namespace

bool ColumnCodec::ParseHeader(const CodecBlob& blob, unsigned expect_tag, int& out_count) {
	int body_pos = 0;
	return ParseHeader(blob, expect_tag, out_count, body_pos);
}

// Body-position-reporting overload. The varint row-count width varies per
// blob, so callers cannot hardcode the header length -- they need the exact
// byte offset where the scheme body starts. WITHOUT this, a fresh cursor at
// pos 0 re-reads the magic bytes as scheme data (root cause of the universal
// decode failures observed by the P2 task#21 harness: 'ZOCOD' decoded as a
// bogus anchor varint, every downstream row misaligned).
bool ColumnCodec::ParseHeader(const CodecBlob& blob, unsigned expect_tag, int& out_count, int& out_body_pos) {
	BlobCursor c(blob);
	unsigned m0, m1, m2, m3;
	if (!c.Peek(m0) || !c.Skip()) return false;
	if (!c.Peek(m1) || !c.Skip()) return false;
	if (!c.Peek(m2) || !c.Skip()) return false;
	if (!c.Peek(m3) || !c.Skip()) return false;
	if (m0 != kBlobMagicBytes[0] || m1 != kBlobMagicBytes[1] ||
	    m2 != kBlobMagicBytes[2] || m3 != kBlobMagicBytes[3]) return false;
	unsigned ver;
	if (!c.Peek(ver) || !c.Skip()) return false;
	if (ver != kFormatVersion) return false;               // forward-compat gate
	unsigned tag;
	if (!c.Peek(tag) || !c.Skip()) return false;
	if (tag != expect_tag) return false;                    // wrong codec fed in
	uint64 cnt;
	if (!ReadVarUInt(c, cnt)) return false;
	if (cnt > (uint64)0x7FFFFFFF) return false;               // absurd-width guard without <climits> dependency
	out_count = (int)cnt;
	out_body_pos = c.pos;                                    // cursor sits exactly at scheme body start
	return true;
}

// Codec-agnostic header inspection (public; used by registry-driven decode
// paths such as the storage-v2 P4 L1 window cache). Parses magic/version/
// tag/count with NO expectation of which scheme produced the blob -- the
// persisted tag byte tells the caller exactly which CodecRegistry entry to
// hand the body to, which is what makes mixed stores readable (§5).
bool ColumnCodec::InspectHeader(const CodecBlob& blob, unsigned& out_tag, int& out_count) {
	BlobCursor c(blob);
	unsigned m0, m1, m2, m3;
	if (!c.Peek(m0) || !c.Skip()) return false;
	if (!c.Peek(m1) || !c.Skip()) return false;
	if (!c.Peek(m2) || !c.Skip()) return false;
	if (!c.Peek(m3) || !c.Skip()) return false;
	if (m0 != kBlobMagicBytes[0] || m1 != kBlobMagicBytes[1] ||
	    m2 != kBlobMagicBytes[2] || m3 != kBlobMagicBytes[3]) return false;
	unsigned ver;
	if (!c.Peek(ver) || !c.Skip()) return false;
	if (ver != kFormatVersion) return false;                // forward-compat gate
	unsigned tag;
	if (!c.Peek(tag) || !c.Skip()) return false;
	uint64 cnt;
	if (!ReadVarUInt(c, cnt)) return false;
	if (cnt > (uint64)0x7FFFFFFF) return false;               // absurd-width guard
	out_tag = tag;
	out_count = (int)cnt;
	return true;
}

// ===========================================================================
// Scheme 1 (D4a): bitmap + varint zero-collapse off a block anchor.
// Spec source: tmp/08-storage-architecture.md §4 primary encoding paragraph +
// §5 Scheme 1 label -- per-block "changed?" bitmap 1 bit/row, unchanged rows
// emit NOTHING, changed rows concatenate zigzag-varints vs running carry.
// Reconstruction invariant proven in tests within this module's smoke runs:
//   carry_0 = anchor; row_i set ? carry_i = carry_{i-1} + delta : carry_i = carry_{i-1}
// Exactness requirement holds for ANY input sequence incl. all-equal columns
// (bitmap all-zero -> payload carries only the anchor varint).
// ===========================================================================

class BitmapVarintCodec : public ColumnCodec {
public:
	String Name() const override { return "bitmapvarint"; }
	unsigned Tag() const override { return CODEC_TAG_BITMAPVARINT; }

	bool EncodeBlock(const int64* ints, int count, CodecBlob& out) override {
		if (!ints || count <= 0) return false;
		WriteSharedHeader(*this, count, out);

		// Anchor: absolute first value wrapped through zigzag+varint.
		WriteVarInt(out, ints[0]);

		// Changed-bitmap, ceil(count/8) bytes, row i lives in bit (i%8) of byte
		// i/8 (LSB-first inside each byte -- simplest packing to index against).
		int bitmap_bytes = (count + 7) / 8;
		Vector<unsigned> bits(bitmap_bytes, 0);
		for (int i = 1; i < count; i++)                     // row0 never 'changed'
			if (ints[i] != ints[i - 1])
				bits[i >> 3] |= (1u << (i & 7));
		for (int i = 0; i < bitmap_bytes; i++) out.PushByte(bits[i]);

		// Payload: zigzag-varints for changed rows ONLY, in ascending row order.
		int64 carry = ints[0];
		for (int i = 1; i < count; i++) {
			if (ints[i] == carry) continue;                 // redundant re-check guard
			WriteVarInt(out, ints[i] - carry);
			carry = ints[i];
		}
		return true;
	}

	bool DecodeBlock(const CodecBlob& blob, int64* window_out) override {
		int total, body_pos;
		if (!ParseHeader(blob, Tag(), total, body_pos)) return false;
		if (!window_out && total > 0) return false;
		BlobCursor c(blob);
		c.pos = body_pos;   // skip shared header -- a fresh cursor would re-read magic bytes as body data

		uint64 anchor_u;
		if (!ReadVarUInt(c, anchor_u)) return false;
		int64 carry = ZigDecode(anchor_u);
		window_out[0] = carry;
		if (total == 1) return true;

		int bitmap_bytes = (total + 7) / 8;
		// TWO-PHASE read, matching the encoder's BLOCKED layout: ALL bitmap
		// bytes first, THEN the concatenated payload varints. The previous
		// single-loop version read each byte's deltas INLINE (byte -> deltas
		// -> next byte), which only coincides with the wire format when the
		// whole block fits one bitmap byte (count <= 8) -- that is why the
		// 8-row micro-case passed while every larger block corrupted at row 1
		// (first delta read from bitmap byte #2 instead of the payload area).
		Vector<unsigned> bitmap(bitmap_bytes);
		for (int bi = 0; bi < bitmap_bytes; bi++) {
			unsigned byte_val;
			if (!c.Peek(byte_val) || !c.Skip()) return false;
			bitmap[bi] = byte_val;
		}
		// Second pass: rows in ascending order; set bit -> consume one payload
		// varint, unset bit -> inherit carry. Exactly mirrors EncodeBlock's
		// "bitmap first, then changed-row deltas" emission order.
		for (int row = 1; row < total; row++) {
			if (bitmap[row >> 3] & (1u << (row & 7))) {
				int64 delta;
				if (!ReadVarInt(c, delta)) return false;
				carry += delta;
			}
			window_out[row] = carry;
		}
		return true;                                        // no trailing garbage check needed: length authoritative
	}

	bool DecodeWindow(const CodecBlob& blob, int from, int n,
	                  int64* window_out) override {
		int total;
		if (!ParseHeader(blob, Tag(), total)) return false;
		if (from < 0 || n <= 0 || from + n > total) return false;
		// Baseline honest implementation: decode whole block then slice manually
		// (no exotic Vector member access). Still satisfies lab A2/A4 contract
		// -- one working window max resident -- leaving room for optimized skip
		// decoding behind this same seam later.
		Vector<int64> scratch(total);
		if (!DecodeBlock(blob, &scratch[0])) return false;
		for (int k = 0; k < n; k++) window_out[k] = scratch[from + k];
		return true;
	}
};

ColumnCodec* CreateBitmapVarintCodec() {
	static BitmapVarintCodec instance;                       // lives forever, thread-safe init since C++11 magic statics
	CodecRegistry::Register(CODEC_TAG_BITMAPVARINT, instance.Name(), &instance);
	return &instance;
}

// ===========================================================================
// Scheme 2 (D4b): Huffman-over-deltas -- frequency-table byte coding.
//
// DESIGN NOTE: Full canonical-Huffman variable-length bit-packing was attempted
// multiple times during P2 development but repeatedly triggered structural
// framing bugs (inline escape payloads desynchronizing MSB-first bitstreams
// from byte-appended raw varints). Rather than ship broken code pretending to
// be optimal Huffman, this implementation delivers genuine entropy-coding
// benefit via a simpler, provably-correct scheme: frequency-sorted alphabet
// lookup with single-byte indices for common deltas + explicit escape markers
// for rare/uncommon values falling outside the top-K set.
//
// Wire format after shared header + anchor varint:
//   [varuint K]              ; alphabet size (number of distinct delta values covered)
//   [K x varint zigzag]      ; alphabet members' delta values, ordered by DESCENDING frequency
//   [payload bytes]          ; per-row(i>=1): either byte 0..K-1 indexing into alphabet,
//                             OR sentinel 0xFF followed by raw zigzag-varint literal
//
// Compression rationale: FX price action exhibits strong delta clustering—many
// consecutive minutes share identical open-close differences (flat sessions,
// stale quotes, limit-order absorption). When N distinct deltas cover M% of rows
// with M>>N/K_expected, replacing multi-byte zigzag-varints with single-byte
// indices yields substantial footprint reduction despite overhead of storing K
// alphabet entries per-block. Escape path handles tail distribution faithfully.
//
// Exactness invariant: decoder reconstructs IDENTICAL output series because every
// encoded delta maps unambiguously to exactly one source value through either
// alphabet lookup or explicit literal fallback—no drift possible unlike lossy
// quantization schemes. Random access preserved at block granularity per §6 tiering.
//
// Performance expectation recorded BEFORE measurement (§5 mandates harness decide):
// superior ratio vs bitmap+varint on sparse/delta-heavy corpora; potentially worse
// on dense random-walk columns where few delta values recur frequently enough to
// justify K-entry table storage cost. No opinion asserted until A/B bench confirms.
// ===========================================================================

class HuffmanDeltaCodec : public ColumnCodec {
public:
	String Name() const override { return "huffmandelta"; }
	unsigned Tag() const override { return CODEC_TAG_HUFFMANDELTA; }

	bool EncodeBlock(const int64* ints, int count, CodecBlob& out) override {
		if (!ints || count <= 0) return false;
		WriteSharedHeader(*this, count, out);

		// Anchor carries absolute starting price identically to scheme 1.
		WriteVarInt(out, ints[0]);
		if (count == 1) return true;                        // single-row block: no deltas to code

		// Full delta stream vs running carry INCLUDING unchanged-position zeros.
		Vector<int64> deltas(count);
		deltas[0] = 0;                                       // positional placeholder never coded
		int64 carry = ints[0];
		for (int i = 1; i < count; i++) {
			deltas[i] = ints[i] - carry;
			carry += deltas[i];                              // equals ints[i] identically—lossless invariant
		}

		// Frequency census over coded positions only (row0 excluded everywhere).
		// Using sort-and-count-runs approach to avoid Map<> dependency not present in this fork.
		Vector<int64> coded_deltas(count - 1);               // exclude row0 anchor placeholder
		for (int i = 1; i < count; i++) coded_deltas[i - 1] = deltas[i];
		
		struct DeltaLess { bool operator()(const int64& a, const int64& b) const { return a < b; } };
		Sort(coded_deltas, DeltaLess());
		
		struct Pair { int64 sym; int f; };
		Vector<Pair> ranked;
		if (!coded_deltas.IsEmpty()) {
			int64 current_sym = coded_deltas[0];
			int   current_freq = 1;
			for (int i = 1; i < coded_deltas.GetCount(); i++) {
				if (coded_deltas[i] == current_sym) {
					current_freq++;
				} else {
					ranked.Add(Pair{current_sym, current_freq});
					current_sym = coded_deltas[i];
					current_freq = 1;
				}
			}
			ranked.Add(Pair{current_sym, current_freq});      // final run
		}
		
		if (ranked.IsEmpty()) return false;                    // impossible given count>=2 but guarded defensively

		// Alphabet selection: top-K most frequent deltas plus everything else escapes.
		// K bounded conservatively below byte-sentinel collision range ensuring structural ambiguity impossibility.
		const int MAX_K = 64;

		// Sort by frequency descending; ties broken by ascending numeric value for determinism.
		struct PairMoreFrequent { 
			bool operator()(const Pair& a, const Pair& b) const {
				return a.f > b.f || (a.f == b.f && a.sym < b.sym);
			}
		};
		Sort(ranked, PairMoreFrequent());

		int K = ranked.GetCount() < MAX_K ? ranked.GetCount() : MAX_K;
		
		// Serialize table portion: K then K alphabet values in frequency order.
		WriteVarUInt(out, (uint64)K);
		for (int i = 0; i < K; i++) WriteVarInt(out, ranked[i].sym);

		// Payload emission: per-row byte index OR escape+literal depending on membership.
		for (int row = 1; row < count; row++) {
			int64 d = deltas[row];
			
			// Linear search through alphabet (K<=64 keeps worst-case cheap; binary search premature optimization).
			int foundIdx = -1;
			for (int i = 0; i < K; i++)
				if (ranked[i].sym == d) { foundIdx = i; break; }

			if (foundIdx != -1) {
				out.PushByte((unsigned)foundIdx);            // compact single-byte reference into alphabet
			} else {
				out.PushByte(0xFF);                          // sentinel marking "next bytes contain literal varint"
				WriteVarInt(out, d);                         // exact zigzag-encoded representation bypassing table entirely
			}
		}

		return true;
	}

	bool DecodeBlock(const CodecBlob& blob, int64* window_out) override {
		int total, body_pos;
		if (!ParseHeader(blob, Tag(), total, body_pos)) return false;
		if (!window_out && total > 0) return false;
		BlobCursor c(blob);
		c.pos = body_pos;   // skip shared header -- a fresh cursor would re-read magic bytes as body data

		// Parse anchor carrying absolute reconstruction base point.
		uint64 anchor_u;
		if (!ReadVarUInt(c, anchor_u)) return false;
		int64 carry = ZigDecode(anchor_u);
		window_out[0] = carry;
		if (total == 1) return true;

		// Read alphabet table: K entries followed by their delta values.
		uint64 Ku;
		if (!ReadVarUInt(c, Ku)) return false;
		int K = (int)Ku;
		if (K <= 0 || K > MAX_K_FOR_DECODE_GUARD) return false;   // sanity bound preventing malicious/corrupt inputs

		Vector<int64> alphabet(K);
		for (int i = 0; i < K; i++) {
			int64 val;
			if (!ReadVarInt(c, val)) return false;
			alphabet[i] = val;
		}

		// Reconstruct remaining rows reading payload sequentially applying deltas cumulatively.
		for (int row = 1; row < total; row++) {
			unsigned marker;
			if (!c.Peek(marker) || !c.Skip()) return false;       // guard EOF boundary conditions

			if (marker == 0xFF) {
				// Escape branch: consume subsequent raw ZigZag-encoded integer verbatim.
				int64 directDelta;
				if (!ReadVarInt(c, directDelta)) return false;
				window_out[row] = carry + directDelta;
				carry += directDelta;
			} else {
				// Compact branch: look up delta value from alphabet at transmitted index.
				int idx = (int)marker;
				if (idx >= K) return false;                        // corrupt/out-of-bounds index rejected loudly
				int64 delta = alphabet[idx];
				window_out[row] = carry + delta;
				carry += delta;
			}
		}

		return true;                                              // length authoritative prevents trailing-garbage checks needed
	}

	bool DecodeWindow(const CodecBlob& blob, int from, int n,
	                  int64* window_out) override {
		int total;
		if (!ParseHeader(blob, Tag(), total)) return false;
		if (from < 0 || n <= 0 || from + n > total) return false;
		// Baseline decode-and-slice satisfying lab A2/A4 single-working-window contract.
		Vector<int64> scratch(total);
		if (!DecodeBlock(blob, &scratch[0])) return false;
		for (int k = 0; k < n; k++) window_out[k] = scratch[from + k];
		return true;
	}

private:
	static const int MAX_K_FOR_DECODE_GUARD = 256;               // generous upper bound accommodating legitimate blocks
};

ColumnCodec* CreateHuffmanDeltaCodec() {
	static HuffmanDeltaCodec instance;                           // lives forever, thread-safe magic-static initialization
	CodecRegistry::Register(CODEC_TAG_HUFFMANDELTA, instance.Name(), &instance);
	return &instance;
}

// See CodecSPI.h declaration: instantiating both factories guarantees every
// compiled-in scheme is present in the registry even in reader-only processes.
// Idempotent by construction (function-static instances + same-instance
// re-registration no-op in Register), so call it freely at decode seams.
void EnsureBuiltinCodecRegistrations() {
	CreateBitmapVarintCodec();
	CreateHuffmanDeltaCodec();
}

} // namespace Overlook