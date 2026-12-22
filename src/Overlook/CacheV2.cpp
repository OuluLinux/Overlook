#include "Overlook.h"      // required first: establishes Upp namespaces BEFORE
                           // CodecSPI.h pulls Draw/iml_header.h (repo-wide convention)
#include "CacheV2.h"

namespace Overlook {

// ============================================================================
// P3 task #23 implementation: sidecar index IO + windowed/whole-file decode.
// Sidecar wire format (all little-endian, fixed width -- no varints here):
//   [0..3]  magic 'Z','O','I','X'
//   [4]     version = 1
//   [5..12] i64 point_scale      (quantization factor the writer multiplied by)
//   [13..16] u32 entry_count
//   then entry_count x { i64 byte_offset, i64 byte_len, i32 rows }  (20 B each)
// ============================================================================

namespace {

const unsigned kIdxMagic[4] = { 'Z', 'O', 'I', 'X' };
const unsigned kIdxVersion  = 1;

// BYTE-WIDTH DISCIPLINE (trap hit in #23 build 1): every disk-boundary image
// here is Vector<unsigned char> -- one element == one file byte. Vector<unsigned>
// elements are FOUR bytes wide while FileOut::Put/FileIn::Get move BYTES, so a
// u32-element image silently truncates on write and desynchronizes on read.
void PutU32LE(Vector<unsigned char>& out, uint32 v) {
	for (int i = 0; i < 4; i++) out.Add((unsigned char)((v >> (8 * i)) & 0xFF));
}
void PutU64LE(Vector<unsigned char>& out, uint64 v) {
	for (int i = 0; i < 8; i++) out.Add((unsigned char)((v >> (8 * i)) & 0xFF));
}

// Cursor-based LE readers over a raw byte image; all bounds-checked (a short or
// malformed sidecar fails loudly rather than yielding plausible numbers).
struct IdxCursor {
	const Vector<unsigned char>* b;
	int pos;
	explicit IdxCursor(const Vector<unsigned char>& src) : b(&src), pos(0) {}
	bool U32(uint32& out) {
		if (pos + 4 > b->GetCount()) return false;
		uint32 v = 0;
		for (int i = 0; i < 4; i++) v |= ((uint32)(*b)[pos + i]) << (8 * i);
		pos += 4; out = v; return true;
	}
	bool U64(uint64& out) {
		if (pos + 8 > b->GetCount()) return false;
		uint64 v = 0;
		for (int i = 0; i < 8; i++) v |= ((uint64)(*b)[pos + i]) << (8 * i);
		pos += 8; out = v; return true;
	}
	bool Magic() {
		if (pos + 4 > b->GetCount()) return false;
		for (int i = 0; i < 4; i++)
			if ((unsigned)(*b)[pos + i] != kIdxMagic[i]) return false;
		pos += 4; return true;
	}
	bool Byte(unsigned& out) {
		if (pos + 1 > b->GetCount()) return false;
		out = (unsigned)(*b)[pos]; pos += 1; return true;
	}
};

// Load one blob's bytes from the value file and decode it through the registry
// (tag discovered FROM the blob via InspectHeader -- §5 mixed-store rule).
bool DecodeBlobAt(const String& value_file, const V2IdxEntry& e, int64 scale,
                  Vector<int64>& scratch_out)
{
	FileIn in(value_file);
	if (!in.IsOpen())
		return false;
	in.Seek(e.offset);
	Vector<unsigned char> raw;                  // uchar == 1 byte/file byte (see top)
	raw.SetCount((int)e.len);
	int got = in.Get(raw.Begin(), (int)e.len);   // ACTUAL byte count semantics
	if (got != (int)e.len)
		return false;                            // torn/blob-spanning corruption

	CodecBlob blob;
	blob.Reserve((int)e.len);
	blob.Append(raw.Begin(), (int)e.len);

	unsigned tag = 0;
	int count = 0;
	if (!ColumnCodec::InspectHeader(blob, tag, count))
		return false;
	if (count != e.rows || count <= 0)
		return false;                            // index/blob disagreement: refuse
	ColumnCodec* codec = CodecRegistry::ByTag(tag);
	if (!codec)
		return false;                            // scheme not compiled in: named refusal
	scratch_out.SetCount(count);
	if (!codec->DecodeBlock(blob, scratch_out.Begin()))
		return false;
	return true;
}

// Dequantized fill of caller window out[] (out[r-lo]) from ONE decoded blob:
// absolute rows [a..b] intersect the blob covering [blk_lo..blk_hi]. Indexing
// discipline (bug hit in #23 build 2, caught by the R2 window-shape checks):
// q[] is BLOB-RELATIVE (DecodeBlock fills it from row 0), so the source index
// is r - blk_lo ALWAYS -- never r - a, which silently shifts every window that
// does not start at the blob head. Plain division q/(double)scale, NOT a
// reciprocal multiply: for tick-integral values this lands on exactly the same
// nearest double as the original literal (exactness contract in CacheV2.h).
void FillDequantized(Vector<double>& out, int lo, const Vector<int64>& q,
                     int blk_lo, int a, int b, int64 scale)
{
	for (int r = a; r <= b; r++)
		out[r - lo] = (double)q[r - blk_lo] / (double)scale;
}

} // anonymous namespace

String V2IndexPathOf(const String& value_file) {
	return value_file + ".idx";
}

bool HasV2Index(const String& value_file) {
	FileIn probe(V2IndexPathOf(value_file));
	return probe.IsOpen();
}

long long V2IndexTotalRows(const Vector<V2IdxEntry>& entries) {
	long long t = 0;
	for (int i = 0; i < entries.GetCount(); i++)
		t += entries[i].rows;
	return t;
}

int FindV2Entry(const Vector<V2IdxEntry>& entries, int row) {
	int n = entries.GetCount();
	if (n <= 0 || row < 0)
		return -1;
	// Cumulative rows are strictly increasing (every blob carries >= 1 row),
	// so plain binary search over prefix sums is valid without materializing them.
	int lo = 0, hi = n - 1;
	while (lo < hi) {
		int mid = (lo + hi) / 2;
		long long cum_mid = 0;
		for (int k = 0; k <= mid; k++)
			cum_mid += entries[k].rows;
		if ((int)cum_mid <= row)
			lo = mid + 1;
		else
			hi = mid;
	}
	// Guard the far tail: row beyond total rows is out of range.
	long long total = V2IndexTotalRows(entries);
	if ((long long)row >= total)
		return -1;
	return lo;
}

bool WriteV2Index(const String& idx_path, int64 scale, const Vector<V2IdxEntry>& entries) {
	Vector<unsigned char> img;   // 1 element == 1 file byte (byte-width discipline)
	img.Reserve(17 + 20 * entries.GetCount());
	for (int i = 0; i < 4; i++) img.Add((unsigned char)kIdxMagic[i]);
	img.Add((unsigned char)kIdxVersion);
	PutU64LE(img, (uint64)scale);
	PutU32LE(img, (uint32)entries.GetCount());
	for (int i = 0; i < entries.GetCount(); i++) {
		PutU64LE(img, (uint64)entries[i].offset);
		PutU64LE(img, (uint64)entries[i].len);
		PutU32LE(img, (uint32)entries[i].rows);
	}
	FileOut out(idx_path);
	if (!out.IsOpen())
		return false;
	out.Put(img.Begin(), img.GetCount());
	out.Close();
	return true;
}

bool LoadV2Index(const String& idx_path, int64& scale_out, Vector<V2IdxEntry>& entries_out) {
	FileIn in(idx_path);
	if (!in.IsOpen())
		return false;
	int64 size = in.GetSize();
	if (size < 17 || size > (int64)512 * 1024 * 1024)   // sanity bound; indexes are tiny
		return false;
	Vector<unsigned char> raw;                  // uchar image: Put/Get move bytes
	raw.SetCount((int)size);
	int got = in.Get(raw.Begin(), (int)size);
	if (got != (int)size)
		return false;

	IdxCursor c(raw);
	if (!c.Magic())
		return false;
	unsigned ver;
	if (!c.Byte(ver) || ver != kIdxVersion)
		return false;
	uint64 scale_u;
	if (!c.U64(scale_u))
		return false;
	scale_out = (int64)scale_u;
	uint32 count;
	if (!c.U32(count))
		return false;
	if (count > 5000000)
		return false;                            // absurd entry count guard
	entries_out.SetCount((int)count);
	for (uint32 i = 0; i < count; i++) {
		uint64 off, len;
		uint32 rows;
		if (!c.U64(off) || !c.U64(len) || !c.U32(rows))
			return false;                        // truncated/malformed sidecar
		V2IdxEntry e((long long)off, (long long)len, (int)rows);
		if (e.offset < 0 || e.len <= 0 || e.rows <= 0)
			return false;                        // structural nonsense: refuse loudly
		entries_out[i] = e;
	}
	return true;
}

bool ReadV2Range(const String& value_file, int lo, int hi, Vector<double>& out) {
	int64 scale = 0;
	Vector<V2IdxEntry> entries;
	if (!LoadV2Index(V2IndexPathOf(value_file), scale, entries))
		return false;
	long long total = V2IndexTotalRows(entries);
	if (total <= 0 || lo < 0 || hi < lo || (long long)hi >= total)
		return false;                            // caller contract violation: refuse

	out.SetCount(hi - lo + 1);
	int ei = FindV2Entry(entries, lo);
	if (ei < 0)
		return false;

	// The running cursor MUST start at the absolute row where entry ei begins
	// (prefix sum of all earlier entries), NOT at 0: a request landing
	// mid-file would otherwise decode entries[ei] while computing row math
	// against blob 0 -- off-by-one-entry corruption on every multi-blob store
	// (hit in #23 build 3 at 200k rows; single-blob corpora masked it).
	long long cursor_ll = 0;
	for (int k = 0; k < ei; k++)
		cursor_ll += entries[k].rows;
	int cursor = (int)cursor_ll;
	while (ei < entries.GetCount() && cursor <= hi) {
		const V2IdxEntry& e = entries[ei];
		int blk_lo = cursor;
		int blk_hi = cursor + e.rows - 1;
		cursor = blk_hi + 1;
		ei++;
		if (blk_hi < lo)
			continue;                             // blob entirely before the request
		// Decode only blobs that actually intersect [lo..hi] (A2/A4 contract).
		Vector<int64> q;
		if (!DecodeBlobAt(value_file, e, scale, q))
			return false;
		int a = blk_lo > lo ? blk_lo : lo;
		int b = blk_hi < hi ? blk_hi : hi;
		FillDequantized(out, lo, q, blk_lo, a, b, scale);
	}
	return true;
}

bool ReadV2All(const String& value_file, Vector<double>& out) {
	int64 scale = 0;
	Vector<V2IdxEntry> entries;
	if (!LoadV2Index(V2IndexPathOf(value_file), scale, entries))
		return false;
	long long total = V2IndexTotalRows(entries);
	if (total <= 0)
		return false;
	out.SetCount((int)total);
	int w = 0;                                    // write cursor into out
	for (int k = 0; k < entries.GetCount(); k++) {
		Vector<int64> q;
		if (!DecodeBlobAt(value_file, entries[k], scale, q))
			return false;
		for (int i = 0; i < q.GetCount(); i++)
			out[w++] = (double)q[i] / (double)scale;
	}
	return w == (int)total;
}

} // namespace Overlook