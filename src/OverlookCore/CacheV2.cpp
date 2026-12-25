#include "Overlook.h"      // required first: establishes Upp namespaces BEFORE
                           // CodecSPI.h pulls Draw/iml_header.h (repo-wide convention)
#include "CacheV2.h"
#include "L1WindowCache.h"   // P4 task #26: ZOCOD fetcher + wired window reader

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
	// Registry bootstrap BEFORE lookup: this process may never have run a
	// writer factory (reader-only session reading an externally -imported
	// store), and ByTag on an empty registry would refuse a perfectly valid
	// blob -- the exact GraphDump failure mode fixed 2026-12-25.
	EnsureBuiltinCodecRegistrations();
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

// ---------------------------------------------------------------------------
// P4 task #26: real-consumer wiring -- L1 served THROUGH the disk-backed seam.
//
//   L0 (blob files + ZOIDX sidecars, this file's IO layer)
//     -> ZocodBlockFetcher (key{file,entry} -> compressed blob bytes)
//       -> L1WindowCache::Acquire (registry decode, hit/miss/pin policy)
//         -> V2ReadRowsThroughL1 (window assembly + sidecar-scale dequantize)
//           -> CacheBudget::ReadRowsLocked v2 branch (ALL consumer shapes:
//              chart GetBufferValue spans, batch buf.Get(i) marches, EA last-N)
//
// Refusal discipline (D12): every failure path names itself in release.log and
// returns false so the caller falls back to direct ReadV2Range -- degraded to
// pre-#26 behavior, never to wrong data. Whole-file promotion (ReadV2All) is
// deliberately NOT routed here: full materialization lands in L2 f64 residency
// already; caching every block in L1 too would double-reside the same history.
// ---------------------------------------------------------------------------

namespace {

// Last path component (fork has no global ExtractFileName; same idiom as
// HistoricalData.cpp PathBase).
String ZPathBase(const String& p) {
	int i = -1;
	for (int k = 0; k < p.GetCount(); k++)
		if (p[k] == '\\' || p[k] == '/')
			i = k;
	return i < 0 ? p : p.Mid(i + 1);
}

// Best-effort audit identity parse from a production cache-file path:
//   <...>\<factory>-<sym_id>-<tf_id>-<hash>-<arghash>\<i>-<j>-<sub>.bin
// Only tokens 1..2 of each are parsed (always non-negative); hash/arghash may
// be negative integers whose '-' chars poison later token positions by design
// (HistoricalData.cpp GetCacheDirectory comment), which is exactly why we stop
// at tf_id. Parse failures leave fields -1 -- the FILE PATH remains the true
// window identity in the key either way (D-P4-6), these are audit sugar.
void ParseCacheFileIdentity(const String& file, int& sym_id, int& tf_id, int& col) {
	sym_id = tf_id = col = -1;
	String base = ZPathBase(file);                    // "0-3-0.bin"
	int dot = -1;                                     // no String::RFind in this fork
	for (int k = base.GetCount() - 1; k >= 0; k--)
		if (base[k] == '.') { dot = k; break; }
	if (dot > 0)
		base = base.Left(dot);
	Vector<String> ft = Split(base, '-');
	if (ft.GetCount() == 3)
		col = ScanInt(ft[1]);
	int slash = -1;
	for (int k = 0; k < file.GetCount(); k++)
		if (file[k] == '\\' || file[k] == '/')
			slash = k;
	if (slash < 0)
		return;
	String dir_base = ZPathBase(file.Left(slash));    // "0-7-0-hash-arg"
	Vector<String> dt = Split(dir_base, '-');
	if (dt.GetCount() >= 3) {
		sym_id = ScanInt(dt[1]);
		tf_id  = ScanInt(dt[2]);
	}
}

// Disk-backed fetcher: one L1Key{file_path, entry-index} -> that blob's raw
// compressed bytes. Decode stays inside Acquire's registry seam (InspectHeader
// discovers the scheme FROM the blob -- §5 mixed-store rule), so this class
// touches no codec specifics. Static-lifetime instance installed once.
class ZocodBlockFetcher : public L1BlockFetcher {
public:
	virtual bool Fetch(const L1Key& key, CodecBlob& out_blob) {
		if (key.file_path.IsEmpty()) {
			ReleaseLog("L1WIRE refuse fetch: key without file_path " + key.Describe());
			return false;
		}
		int64 scale = 0;                          // unused here; structure check only
		Vector<V2IdxEntry> entries;
		if (!LoadV2Index(V2IndexPathOf(key.file_path), scale, entries)) {
			ReleaseLog("L1WIRE refuse fetch: sidecar unreadable " + key.file_path);
			return false;
		}
		if (key.block < 0 || key.block >= entries.GetCount()) {
			ReleaseLog("L1WIRE refuse fetch: entry " + IntStr(key.block) + " out of range (" +
			           IntStr(entries.GetCount()) + ") " + key.file_path);
			return false;
		}
		const V2IdxEntry& e = entries[key.block];
		FileIn in(key.file_path);
		if (!in.IsOpen()) {
			ReleaseLog("L1WIRE refuse fetch: value file unreadable " + key.file_path);
			return false;
		}
		in.Seek(e.offset);
		Vector<unsigned char> raw;                // byte-width discipline: 1 elem == 1 byte
		raw.SetCount((int)e.len);
		int got = in.Get(raw.Begin(), (int)e.len);
		if (got != (int)e.len) {
			ReleaseLog("L1WIRE refuse fetch: short blob read " + key.Describe());
			return false;
		}
		out_blob.Reserve((int)e.len);
		out_blob.Append(raw.Begin(), (int)e.len);
		return true;
	}
};

ZocodBlockFetcher g_zocod_fetcher;                // static lifetime, never deleted

} // anonymous namespace

void V2InstallZocodFetcher() {
	L1WindowCache& l1 = L1WindowCache::Get();
	if (l1.HasFetcher())
		return;                                   // first-wins: never clobber an owner
	l1.SetFetcher(&g_zocod_fetcher);
	ReleaseLog("L1WIRE install zocod fetcher");
}

bool V2ReadRowsThroughL1(const String& value_file, int lo, int hi, Vector<double>& out) {
	if (!HasV2Index(value_file)) {
		ReleaseLog("L1WIRE refuse: legacy store (no sidecar) " + value_file);
		return false;                             // caller falls back to fixed-width path
	}
	V2InstallZocodFetcher();

	int64 scale = 0;
	Vector<V2IdxEntry> entries;
	if (!LoadV2Index(V2IndexPathOf(value_file), scale, entries)) {
		ReleaseLog("L1WIRE refuse: sidecar unreadable " + value_file);
		return false;
	}
	long long total = V2IndexTotalRows(entries);
	if (total <= 0 || lo < 0 || hi < lo || (long long)hi >= total)
		return false;                             // contract violation: direct path owns diagnostics

	out.SetCount(hi - lo + 1);
	int ei = FindV2Entry(entries, lo);
	if (ei < 0)
		return false;

	// Audit identity is best-effort sugar only -- the window identity carried
	// in every key is (file_path, entry index). See ParseCacheFileIdentity.
	int sym_id = -1, tf_id = -1, col = -1;
	ParseCacheFileIdentity(value_file, sym_id, tf_id, col);

	// Same cursor-seeding discipline as ReadV2Range (#23 build-3 bug class):
	// prefix-sum absolute row start BEFORE the intersecting entry, never 0.
	long long cursor_ll = 0;
	for (int k = 0; k < ei; k++)
		cursor_ll += entries[k].rows;
	int cursor = (int)cursor_ll;
	while (ei < entries.GetCount() && cursor <= hi) {
		const V2IdxEntry& e = entries[ei];
		int blk_lo = cursor;
		int blk_hi = cursor + e.rows - 1;
		int blk_index = ei;                       // L1 block := sidecar entry index
		cursor = blk_hi + 1;
		ei++;
		if (blk_hi < lo)
			continue;                              // blob entirely before the request

		L1Key key(sym_id, tf_id, col, blk_index, value_file);
		Vector<int64> q;
		if (!L1WindowCache::Get().Acquire(key, q)) {
			ReleaseLog("L1WIRE refuse: L1 Acquire failed " + key.Describe());
			return false;                         // named refusal; caller uses direct decode
		}
		if (q.GetCount() != e.rows) {
			ReleaseLog("L1WIRE refuse: decoded rows " + IntStr(q.GetCount()) +
			           " != indexed " + IntStr(e.rows) + " " + key.Describe());
			return false;
		}
		// Blob-relative indexing (FillDequantized discipline): q[] starts at the
		// BLOB HEAD, source index is always r - blk_lo. Division by the sidecar
		// scale (not reciprocal multiply) keeps tick-integral round-trips exact.
		int a = blk_lo > lo ? blk_lo : lo;
		int b = blk_hi < hi ? blk_hi : hi;
		for (int r = a; r <= b; r++)
			out[r - lo] = (double)q[r - blk_lo] / (double)scale;
	}
	return true;
}

} // namespace Overlook