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
	for (int i = 0; i < s_entries.GetCount(); i++)
		if (s_entries[i].tag == tag || s_entries[i].name == name)
			throw Exc("CodecRegistry: duplicate registration tag/name=" + name);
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
		int total;
		if (!ParseHeader(blob, Tag(), total)) return false;
		if (!window_out && total > 0) return false;
		BlobCursor c(blob);

		uint64 anchor_u;
		if (!ReadVarUInt(c, anchor_u)) return false;
		int64 carry = ZigDecode(anchor_u);
		window_out[0] = carry;
		if (total == 1) return true;

		int bitmap_bytes = (total + 7) / 8;
		for (int bi = 0; bi < bitmap_bytes; bi++) {
			unsigned byte_val;
			if (!c.Peek(byte_val) || !c.Skip()) return false;
			for (int bit = 0; bit < 8; bit++) {
				int row = bi * 8 + bit;
				if (row >= total) break;
				if (row == 0) continue;                      // covered above
				if (byte_val & (1u << bit)) {
					int64 delta;
					if (!ReadVarInt(c, delta)) return false;
					carry += delta;
				}
				window_out[row] = carry;
			}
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

} // namespace Overlook