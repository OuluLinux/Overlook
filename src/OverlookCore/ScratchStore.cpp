#include "Overlook.h"        // required FIRST: establishes Upp/UPP namespaces (house rule)
#include "System.h"
#include "ScratchStore.h"    // Job (System.h via Overlook.h) needed by the -winpolicy harness

namespace Overlook {

// ---------------------------------------------------------------------------
// P6 #31 facility internals. Fork notes honored throughout: no Map<> (flat
// Vectors + linear probes at scratch scale), no lambdas (manual selection
// sorts), Put/Get move BYTES (every image is Vector<unsigned char>), sized
// Vector construction never initializes elements (explicit fills everywhere).
// Lock discipline: g_scratch_lock guards the touch table + scan mutations;
// TouchStampOf/ScanSegments are internal helpers called only while the caller
// already holds the lock (Sweep/TotalBytes) or single-threaded (harness).
// ---------------------------------------------------------------------------

static Mutex     g_scratch_lock;
static int64     g_scratch_seq = 0;

struct SegTouch {
	String path;
	int64  last_seq;
};
static Array<SegTouch> g_touches;   // in-process recency; restart-discovered => stamp 0
                                    // (Array, not Vector: fork Vector demands
                                    // trivially-relocatable/Moveable elements)

static void TouchSegment(const String& path) {
	g_scratch_lock.Enter();
	int64 now = ++g_scratch_seq;
	bool found = false;
	for (int i = 0; i < g_touches.GetCount(); i++) {
		if (g_touches[i].path == path) {
			g_touches[i].last_seq = now;
			found = true;
			break;
		}
	}
	if (!found) {
		SegTouch t;
		t.path = path;
		t.last_seq = now;
		g_touches.Add(t);
	}
	g_scratch_lock.Leave();
}

static int64 TouchStampOf(const String& path) {   // caller holds g_scratch_lock
	int64 stamp = 0;   // unknown (restart-discovered) ages out FIRST
	for (int i = 0; i < g_touches.GetCount(); i++)
		if (g_touches[i].path == path) {
			stamp = g_touches[i].last_seq;
			break;
		}
	return stamp;
}

// --- little-endian scalar helpers (house byte discipline; no host-order assumptions)

static void ImgAddU32(Vector<unsigned char>& img, uint32 v) {
	for (int i = 0; i < 4; i++)
		img.Add((unsigned char)((v >> (8 * i)) & 0xFF));
}
static void ImgAddI64(Vector<unsigned char>& img, int64 v) {
	uint64 u = (uint64)v;   // two's-complement-safe reinterpret
	for (int i = 0; i < 8; i++)
		img.Add((unsigned char)((u >> (8 * i)) & 0xFF));
}
static uint32 BufGetU32(const unsigned char* b) {
	return (uint32)b[0] | ((uint32)b[1] << 8) | ((uint32)b[2] << 16) | ((uint32)b[3] << 24);
}
static int64 BufGetI64(const unsigned char* b) {
	uint64 u = 0;
	for (int i = 0; i < 8; i++)
		u |= ((uint64)b[i]) << (8 * i);
	return (int64)u;
}

// --- public surface ------------------------------------------------------------

String ScratchStore::RootDir() {
	String dir = GetOverlookFile("scratch");
	RealizeDirectory(dir);
	return dir;
}

bool ScratchStore::ValidateKey(const String& key, String& why) {
	why.Clear();
	if (key.IsEmpty()) {
		why = "empty key refused";
		return false;
	}
	if (key == "." || key == "..") {
		why = "relative-path key refused";
		return false;
	}
	if (key.GetCount() > 48) {
		why = "key longer than 48 chars refused";
		return false;
	}
	for (int i = 0; i < key.GetCount(); i++) {
		unsigned char ch = (unsigned char)key[i];
		bool ok = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
		          (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' || ch == '-';
		if (!ok) {
			why = "illegal char code " + IntStr(ch) + " at position " + IntStr(i) +
			      " (alphabet [A-Za-z0-9._-] only; separators could escape the root)";
			return false;
		}
	}
	return true;
}

static String KeyDirRealized(const String& key) {
	String dir = AppendFileName(ScratchStore::RootDir(), key);
	RealizeDirectory(dir);
	return dir;
}

bool ScratchStore::DumpRange(const String& key, long long lo, long long hi,
                             const double* rows, String& why) {
	why.Clear();
	if (!ValidateKey(key, why))
		return false;
	if (lo < 0 || hi <= lo) {
		why = "range must satisfy 0 <= lo < hi (got [" + IntStr64(lo) + ", " + IntStr64(hi) + "))";
		return false;
	}
	if (lo % ScratchStore::kChunkRows != 0) {
		why = "dump start must be chunk-aligned (multiple of " + IntStr(ScratchStore::kChunkRows) +
		      "); silent re-alignment would invent rows (D5)";
		return false;
	}
	if (!rows) {
		why = "null rows pointer";
		return false;
	}
	String dir = KeyDirRealized(key);
	long long c0 = lo / ScratchStore::kChunkRows;
	long long cl = (hi - 1) / ScratchStore::kChunkRows;
	for (long long c = c0; c <= cl; c++) {
		long long seg_lo = c * (long long)ScratchStore::kChunkRows;
		long long seg_hi = hi < seg_lo + ScratchStore::kChunkRows ? hi : seg_lo + ScratchStore::kChunkRows;
		long long count  = seg_hi - seg_lo;                     // <= kChunkRows, > 0
		Vector<unsigned char> img;
		img.Reserve((int)(24 + count * 8));
		img.Add('S'); img.Add('F'); img.Add('6'); img.Add('4'); // magic in file order
		ImgAddU32(img, 1);                                      // version
		ImgAddI64(img, seg_lo);
		ImgAddI64(img, count);
		const unsigned char* pb = (const unsigned char*)(rows + (seg_lo - lo));
		for (long long i = 0; i < count * 8; i++)               // f64 bits verbatim
			img.Add(pb[i]);
		String path = AppendFileName(dir, IntStr64(c) + ".seg");
		FileOut out(path);
		if (!out.IsOpen()) {
			why = "cannot open segment " + path;
			return false;
		}
		out.Put(img.Begin(), img.GetCount());
		TouchSegment(path);
	}
	return true;
}

bool ScratchStore::LoadRange(const String& key, long long lo, long long hi,
                             Vector<double>& out, String& why) {
	why.Clear();
	out.Clear();
	if (!ValidateKey(key, why))
		return false;
	if (lo < 0 || hi <= lo) {
		why = "range must satisfy 0 <= lo < hi (got [" + IntStr64(lo) + ", " + IntStr64(hi) + "))";
		return false;
	}
	String dir = AppendFileName(RootDir(), key);
	out.SetCount((int)(hi - lo));
	long long c0 = lo / ScratchStore::kChunkRows;
	long long cl = (hi - 1) / ScratchStore::kChunkRows;
	for (long long c = c0; c <= cl; c++) {
		long long chunk_base = c * (long long)ScratchStore::kChunkRows;
		long long req_lo = lo > chunk_base ? lo : chunk_base;
		long long chunk_end = chunk_base + ScratchStore::kChunkRows;
		long long req_hi = hi < chunk_end ? hi : chunk_end;
		long long need   = req_hi - req_lo;
		String path = AppendFileName(dir, IntStr64(c) + ".seg");
		FileIn in(path);
		if (!in.IsOpen()) {
			out.Clear();
			why = "gap: chunk " + IntStr64(c) + " absent for key " + key;
			return false;
		}
		int64 size = in.GetSize();
		if (size < 24) {
			out.Clear();
			why = "corrupt: chunk " + IntStr64(c) + " header short (" + IntStr64(size) + " bytes)";
			return false;
		}
		unsigned char hdr[24];
		if (in.Get(hdr, 24) != 24) {
			out.Clear();
			why = "corrupt: chunk " + IntStr64(c) + " header unreadable";
			return false;
		}
		if (!(hdr[0] == 'S' && hdr[1] == 'F' && hdr[2] == '6' && hdr[3] == '4')) {
			out.Clear();
			why = "corrupt: chunk " + IntStr64(c) + " bad magic";
			return false;
		}
		if (BufGetU32(hdr + 4) != 1) {
			out.Clear();
			why = "corrupt: chunk " + IntStr64(c) + " unsupported version";
			return false;
		}
		int64 seg_lo = BufGetI64(hdr + 8);
		int64 cnt    = BufGetI64(hdr + 16);
		if (seg_lo != chunk_base || cnt <= 0 || cnt > ScratchStore::kChunkRows ||
		    size != 24 + cnt * 8) {
			out.Clear();
			why = "corrupt: chunk " + IntStr64(c) + " header/size mismatch";
			return false;
		}
		// A short chunk is legal ONLY when the request ends inside it; a short
		// chunk with successors requested is a genuine mid-tape hole.
		if (cnt < ScratchStore::kChunkRows && req_hi != chunk_base + cnt) {
			out.Clear();
			why = "hole: chunk " + IntStr64(c) + " stores " + IntStr64(cnt) +
			      " rows but the request reaches past its end";
			return false;
		}
		if (need > cnt) {
			out.Clear();
			why = "gap: chunk " + IntStr64(c) + " stores " + IntStr64(cnt) +
			      " rows, request needs " + IntStr64(need) + " from it";
			return false;
		}
		Vector<unsigned char> payload((int)(cnt * 8));
		if (in.Get(payload.Begin(), payload.GetCount()) != payload.GetCount()) {
			out.Clear();
			why = "corrupt: chunk " + IntStr64(c) + " payload short read";
			return false;
		}
		const double* pd = (const double*)payload.Begin();
		long long src_off = req_lo - chunk_base;
		double* dst = out.Begin() + (req_lo - lo);
		for (long long i = 0; i < need; i++)
			dst[i] = pd[src_off + i];
		TouchSegment(path);
	}
	return true;
}

bool ScratchStore::DropKey(const String& key, String& why) {
	why.Clear();
	if (!ValidateKey(key, why))
		return false;
	String dir = AppendFileName(RootDir(), key);
	FindFile ff(AppendFileName(dir, "*.seg"));
	int removed = 0;
	while (ff) {
		String p = ff.GetPath();
		ff.Next();
		DeleteFile(p);
		removed++;
	}
	ReleaseLog("MEMDBG scratch drop key=" + key + " segments_removed=" + IntStr(removed));
	return true;
}

// Gather every *.seg under the scratch root (one key-dir level deep).
static void ScanSegments(Vector<String>& paths, Vector<int64>& sizes) {
	paths.Clear();
	sizes.Clear();
	FindFile fd(AppendFileName(ScratchStore::RootDir(), "*"));
	while (fd) {
		bool is_dir = fd.IsFolder();
		String here = fd.GetPath();
		fd.Next();
		if (!is_dir)
			continue;
		FindFile ff(AppendFileName(here, "*.seg"));
		while (ff) {
			String p = ff.GetPath();
			ff.Next();
			FileIn probe(p);
			paths.Add(p);
			sizes.Add(probe.IsOpen() ? probe.GetSize() : 0);
		}
	}
}

int64 ScratchStore::Sweep(int64 max_bytes) {
	if (max_bytes <= 0)
		return 0;
	g_scratch_lock.Enter();
	Vector<String> paths;
	Vector<int64> sizes;
	ScanSegments(paths, sizes);
	int64 total = 0;
	for (int i = 0; i < sizes.GetCount(); i++)
		total += sizes[i];
	int64 freed = 0;
	// Evict-first order: stamp ascending (restart-discovered stamp 0 first);
	// strict-less comparisons keep scan order among equals (effectively stable
	// -- adequate for scratch policy, documented in the header banner).
	Array<int> order;
	for (int i = 0; i < paths.GetCount(); i++)
		order.Add(i);
	for (int a = 0; a < order.GetCount(); a++)
		for (int b = a + 1; b < order.GetCount(); b++) {
			if (TouchStampOf(paths[order[b]]) < TouchStampOf(paths[order[a]])) {
				int t = order[a];               // manual swap (fork: no Swap guarantee)
				order[a] = order[b];
				order[b] = t;
			}
		}
	for (int k = 0; k < order.GetCount() && total > max_bytes; k++) {
		int i = order[k];
		DeleteFile(paths[i]);
		total -= sizes[i];
		freed += sizes[i];
	}
	g_scratch_lock.Leave();
	if (freed > 0)
		ReleaseLog("MEMDBG scratch sweep freed=" + IntStr64(freed) +
		           " total_now=" + IntStr64(total) + " cap=" + IntStr64(max_bytes));
	return freed;
}

int64 ScratchStore::TotalBytes() {
	Vector<String> paths;
	Vector<int64> sizes;
	g_scratch_lock.Enter();
	ScanSegments(paths, sizes);
	g_scratch_lock.Leave();
	int64 total = 0;
	for (int i = 0; i < sizes.GetCount(); i++)
		total += sizes[i];
	return total;
}

String ScratchStore::Describe() {
	Vector<String> paths;
	Vector<int64> sizes;
	g_scratch_lock.Enter();
	ScanSegments(paths, sizes);
	g_scratch_lock.Leave();
	int64 total = 0;
	for (int i = 0; i < sizes.GetCount(); i++)
		total += sizes[i];
	// Distinct key dirs: count root subfolders holding >= 1 segment.
	int keys = 0;
	FindFile fd(AppendFileName(RootDir(), "*"));
	while (fd) {
		bool is_dir = fd.IsFolder();
		String here = fd.GetPath();
		fd.Next();
		if (!is_dir)
			continue;
		FindFile probe(AppendFileName(here, "*.seg"));
		if (probe)
			keys++;
	}
	return "scratch bytes=" + IntStr64(total) + " segments=" + IntStr(paths.GetCount()) +
	       " keys>=" + IntStr(keys);
}

// ===========================================================================
// P6 #30 harness: -winpolicy
// ===========================================================================

#define WP_CHECK(cond, text) \
	{ checks++; if (!(cond)) { fails++; audit << "FAIL: " << text << "\n"; } }

void WinPolicyRun(const Vector<String>& tokens) {
	FileOut audit(GetOverlookFile("winpolicy.txt"));
	int checks = 0, fails = 0;
	audit << "# WINPOLICY entry tokens=" << IntStr(tokens.GetCount()) << "\n";
	audit.Flush();

	using V = CacheBudget::EvictOrderView;

	// G1: mixed bands -- lowest priority evicts first; equal priorities fall
	// back to oldest idle stamp. views: a=(chart,100,seq1) b=(sci,0,seq5)
	// c=(mid,50,seq2) d=(sci,0,seq3) -> evict order d,b,c,a (idx 3,1,2,0).
	{
		Vector<V> views;
		V a; a.priority = 100; a.last_seq = 1; views.Add(a);
		V b; b.priority = 0;   b.last_seq = 5; views.Add(b);
		V c; c.priority = 50;  c.last_seq = 2; views.Add(c);
		V d; d.priority = 0;   d.last_seq = 3; views.Add(d);
		Array<int> order;
		CacheBudget::RankEvictOrder(views, order);
		WP_CHECK(order.GetCount() == 4, "G1 ranked count");
		WP_CHECK(order.GetCount() == 4 && order[0] == 3, "G1 first evicted = prio-0 oldest stamp (idx3)");
		WP_CHECK(order.GetCount() == 4 && order[1] == 1, "G1 second = prio-0 newer stamp (idx1, tie broken by recency)");
		WP_CHECK(order.GetCount() == 4 && order[2] == 2, "G1 third = mid band");
		WP_CHECK(order.GetCount() == 4 && order[3] == 0, "G1 last = reserved chart band");
	}

	// G2: equal priorities degenerate to pure LRU (oldest stamp first).
	{
		Vector<V> views;
		V a; a.priority = 0; a.last_seq = 7; views.Add(a);
		V b; b.priority = 0; b.last_seq = 2; views.Add(b);
		V c; c.priority = 0; c.last_seq = 9; views.Add(c);
		Array<int> order;
		CacheBudget::RankEvictOrder(views, order);
		WP_CHECK(order.GetCount() == 3 && order[0] == 1, "G2 oldest stamp first");
		WP_CHECK(order.GetCount() == 3 && order[1] == 0, "G2 middle stamp second");
		WP_CHECK(order.GetCount() == 3 && order[2] == 2, "G2 newest stamp last");
	}

	// G3: degenerate inputs.
	{
		Vector<V> empty_views;
		Array<int> order;
		CacheBudget::RankEvictOrder(empty_views, order);
		WP_CHECK(order.IsEmpty(), "G3 empty input ranks to empty order");
		Vector<V> one;
		V s; s.priority = 9; s.last_seq = 4; one.Add(s);
		CacheBudget::RankEvictOrder(one, order);
		WP_CHECK(order.GetCount() == 1 && order[0] == 0, "G3 single element ranks to itself");
	}

	// G4: band clamp proofs -- the reserved chart band is unreachable from
	// task declarations BY CONSTRUCTION.
	{
		WP_CHECK(CacheBudget::ClampTaskPriority(-100000) == 0,  "G4 lower clamp");
		WP_CHECK(CacheBudget::ClampTaskPriority(0) == 0,        "G4 zero passthrough");
		WP_CHECK(CacheBudget::ClampTaskPriority(50) == 50,      "G4 mid passthrough");
		WP_CHECK(CacheBudget::ClampTaskPriority(99) == 99,      "G4 upper passthrough");
		WP_CHECK(CacheBudget::ClampTaskPriority(100) == 99,     "G4 chart band clamped down");
		WP_CHECK(CacheBudget::ClampTaskPriority(1000000) == 99, "G4 far overflow clamped");
		bool unreachable = true;
		int samples[] = {-7, 0, 1, 42, 99, 100, 101, 999, 1000000};
		for (int i = 0; i < 9; i++)
			if (CacheBudget::ClampTaskPriority(samples[i]) >= 100)
				unreachable = false;
		WP_CHECK(unreachable, "G4 chart band unreachable for every sample");
	}

	// G5: budget-cutoff mirror arithmetic -- consumes the PRODUCTION ranking
	// and simulates Enforce's accumulate-until-budget loop on byte weights
	// (accumulation is trivial consumer arithmetic, not policy logic).
	{
		Vector<V> views;
		V a; a.priority = 50;  a.last_seq = 1; views.Add(a);   // 20 bytes
		V b; b.priority = 0;   b.last_seq = 2; views.Add(b);   // 30 bytes
		V c; c.priority = 100; c.last_seq = 3; views.Add(c);   // 40 bytes
		V d; d.priority = 0;   d.last_seq = 4; views.Add(d);   // 10 bytes
		int64 bytes[] = {20, 30, 40, 10};
		Array<int> order;
		CacheBudget::RankEvictOrder(views, order);
		int64 budget = 45, spent = 0;
		Array<int> evicted;
		for (int k = 0; k < order.GetCount() && spent < budget; k++) {
			evicted.Add(order[k]);
			spent += bytes[order[k]];
		}
		// Rank: b(0,2), d(0,4), a(50,1), c(100,3) -> spend 30, +10=40, +20=60
		// crosses budget once then stop => victims {b,d,a}; chart survives.
		WP_CHECK(evicted.GetCount() == 3, "G5 three victims consumed");
		WP_CHECK(evicted.GetCount() == 3 && evicted[0] == 1 && evicted[1] == 3 && evicted[2] == 0,
		         "G5 victim set {b,d,a} in rank order");
		WP_CHECK(spent == 60, "G5 spend crosses budget once then the loop stops");
	}

	// G6: Job declaration surface (#30 wiring proof). Defaults + setters +
	// persistence-field integrity. Serialization neutrality rests on
	// Serialize() listing ONLY the Persistent quadruple (source-level field-
	// list check -- no string-stream idiom exists in this fork to compare
	// encodings at runtime; recorded honestly rather than faked).
	{
		Job j;
		WP_CHECK(j.window_mode == Job::WM_PARALLEL, "G6 default mode = status quo");
		WP_CHECK(j.task_priority == 0,              "G6 default priority = 0");
		WP_CHECK(j.state == Job::INIT,              "G6 default state INIT");
		WP_CHECK(j.title.IsEmpty() && j.actual == 0 && j.total == 0,
		         "G6 persistent fields start clean");
		Job& r = j.SetWindowMode(Job::WM_SEMI_PARALLEL).SetTaskPriority(42);
		WP_CHECK(&r == &j,                          "G6 setters chain on self");
		WP_CHECK(j.window_mode == Job::WM_SEMI_PARALLEL, "G6 mode setter lands");
		WP_CHECK(j.task_priority == 42,             "G6 priority setter lands (raw declaration)");
		WP_CHECK(j.state == Job::INIT && j.title.IsEmpty() && j.actual == 0 && j.total == 0,
		         "G6 persistent quadruple untouched by declarations");
		j.SetTaskPriority(-5);
		WP_CHECK(j.task_priority == -5, "G6 Job stores RAW declaration (clamp lives at Acquire)");
	}

	audit << "# winpolicy goldens done (checks=" << IntStr(checks) << " fails=" << IntStr(fails) << ")\n";
	audit.Flush();
	String verdict = "WINPOLICY Final: checks=" + IntStr(checks) + " fails=" + IntStr(fails) +
	                 (fails == 0 ? " -> PASS" : " -> FAIL");
	audit << "# " << verdict << "\n";
	audit.Flush();
	Cout() << verdict << "\n";
}

// ===========================================================================
// P6 #31 harness: -scratchbench
// ===========================================================================

#define SC_CHECK(cond, text) \
	{ checks++; if (!(cond)) { fails++; audit << "FAIL: " << text << "\n"; } }

// Deterministic integer-tick-space corpus (house precision discipline: build
// in tick integers, divide once). Same seed -> same tape forever.
static void BenchCorpus(Vector<double>& v, int n, uint64 seed) {
	v.SetCount(n);
	uint64 st = seed;
	for (int i = 0; i < n; i++) {
		st = st * 6364136223846793005ULL + 1442695040888963407ULL;
		int tick = (int)((st >> 33) % 5000000);
		v[i] = 2000000.0 / 100000.0 + (double)tick / 100000.0;
	}
}

// all[from .. from+n) must equal part (n defaults to part.GetCount()), BIT-exactly.
static bool CorpusExact(const Vector<double>& all, const Vector<double>& part, int from = 0, int len = -1) {
	int n = len < 0 ? part.GetCount() : len;
	if (part.GetCount() != n || all.GetCount() - from < n)
		return false;
	for (int i = 0; i < n; i++)
		if (all[from + i] != part[i])   // BIT-exact comparison, not epsilon
			return false;
	return true;
}

void ScratchBenchRun(const Vector<String>& tokens) {
	FileOut audit(GetOverlookFile("scratch.txt"));
	int checks = 0, fails = 0;
	audit << "# SCRATCHBENCH entry tokens=" << IntStr(tokens.GetCount())
	      << " config_cap_mb=" << IntStr(Config::scratch_mb) << "\n";
	audit.Flush();

	const int CR = ScratchStore::kChunkRows;
	String why;
	Vector<double> out;

	// P0: drain the tree first so every later footprint/order assertion is an
	// EXACT equality, not a lower bound. NOTE: this sweeps ANY foreign scratch
	// segments too -- scratch is ephemeral by contract (spec: never permanent
	// residence), and this harness owns the scratch tree on a dev machine.
	{
		int64 pre = ScratchStore::TotalBytes();
		int64 freed = ScratchStore::Sweep(1);
		audit << "# P0 pre-sweep drained bytes=" << IntStr64(pre) << " freed=" << IntStr64(freed) << "\n";
		audit.Flush();
		SC_CHECK(ScratchStore::TotalBytes() == 0, "P0 sweeper drains the whole tree");
	}

	// P1: key validation refusals (named, never silent).
	{
		Vector<String> bad;
		bad.Add("");
		bad.Add(".");
		bad.Add("..");
		String longkey;
		for (int i = 0; i < 49; i++)
			longkey += "x";
		bad.Add(longkey);
		bad.Add("BAD/KEY");
		bad.Add("BAD KEY");
		bad.Add("BAD:KEY");
		for (int i = 0; i < bad.GetCount(); i++) {
			bool ok = ScratchStore::ValidateKey(bad[i], why);
			SC_CHECK(!ok && !why.IsEmpty(),
			         "P1 bad key refused with reason (code " + IntStr(i) + "): " + why);
		}
		String k48;
		for (int i = 0; i < 48; i++)
			k48 += "y";
		SC_CHECK(ScratchStore::ValidateKey(k48, why), "P1 48-char key accepted at limit");
		SC_CHECK(ScratchStore::ValidateKey("BENCH-A-M1-o", why), "P1 venue-style key accepted");
	}

	// P2: range refusals on an accepted key (nothing may be written).
	{
		Vector<double> c4(4);
		c4[0] = 1.0; c4[1] = 2.0; c4[2] = 3.0; c4[3] = 4.0;
		SC_CHECK(!ScratchStore::DumpRange("BENCH-RJ-M1-o", 10, 100, c4.Begin(), why),
		         "P2 unaligned dump start refused");
		SC_CHECK(!why.IsEmpty(), "P2 unaligned refusal names a reason");
		SC_CHECK(!ScratchStore::DumpRange("BENCH-RJ-M1-o", 0, 0, c4.Begin(), why),
		         "P2 empty range refused");
		SC_CHECK(!ScratchStore::DumpRange("BENCH-RJ-M1-o", 100, 50, c4.Begin(), why),
		         "P2 inverted range refused");
		SC_CHECK(!ScratchStore::DumpRange("BENCH-RJ-M1-o", -8, 8, c4.Begin(), why),
		         "P2 negative lo refused");
		SC_CHECK(!ScratchStore::DumpRange("BENCH-RJ-M1-o", 0, 8, (const double*)NULL, why),
		         "P2 null rows refused");
		SC_CHECK(ScratchStore::TotalBytes() == 0, "P2 refusals wrote nothing to disk");
	}

	// P3: dump/load bit-exactness incl. short final chunk + boundary spans.
	int n_main = 2 * CR + 5000;                 // chunks 0,1 full + 2 short
	Vector<double> corpus;
	BenchCorpus(corpus, n_main, 0x5DEECE66DULL);
	{
		SC_CHECK(ScratchStore::DumpRange("BENCH-A-M1-o", 0, n_main, corpus.Begin(), why),
		         "P3 main dump ok (why: " + why + ")");
		int64 expect_bytes = 3 * 24 + (int64)n_main * 8;
		SC_CHECK(ScratchStore::TotalBytes() == expect_bytes,
		         "P3 exact footprint 3 headers + payload (want " + IntStr64(expect_bytes) +
		         " got " + IntStr64(ScratchStore::TotalBytes()) + ")");
		SC_CHECK(ScratchStore::LoadRange("BENCH-A-M1-o", 0, n_main, out, why),
		         "P3 full reload ok (why: " + why + ")");
		SC_CHECK(out.GetCount() == n_main && CorpusExact(out, corpus),
		         "P3 full reload BIT-exact");
		SC_CHECK(ScratchStore::LoadRange("BENCH-A-M1-o", CR - 192, CR + 192, out, why),
		         "P3 boundary-crossing span ok");
		SC_CHECK(out.GetCount() == 384 && out[0] == corpus[CR - 192] && out[383] == corpus[CR + 191],
		         "P3 boundary span content exact");
		SC_CHECK(ScratchStore::LoadRange("BENCH-A-M1-o", 2 * CR + 3000, n_main, out, why),
		         "P3 short-final-chunk tail span ok");
		SC_CHECK(CorpusExact(corpus, out, 2 * CR + 3000), "P3 tail span content exact");
	}

	// P3b: non-zero aligned lo exercises the rows-source offset path.
	{
		SC_CHECK(ScratchStore::DumpRange("BENCH-A2-M1-o", CR, 2 * CR + 100,
		                                 corpus.Begin() + CR, why),
		         "P3b offset dump ok (why: " + why + ")");
		SC_CHECK(ScratchStore::LoadRange("BENCH-A2-M1-o", CR, 2 * CR + 100, out, why),
		         "P3b offset load ok");
		SC_CHECK(CorpusExact(corpus, out, CR, CR + 100), "P3b offset dump/load content exact");
	}

	// P4: idempotent re-dump (overwrite in place; recency bumps).
	{
		int64 before = ScratchStore::TotalBytes();
		SC_CHECK(ScratchStore::DumpRange("BENCH-A-M1-o", 0, n_main, corpus.Begin(), why),
		         "P4 re-dump ok");
		SC_CHECK(ScratchStore::TotalBytes() == before,
		         "P4 re-dump overwrote in place (footprint stable)");
		SC_CHECK(ScratchStore::LoadRange("BENCH-A-M1-o", 0, n_main, out, why) &&
		         CorpusExact(out, corpus),
		         "P4 still bit-exact after re-dump");
	}

	// P5: cross-key isolation + named gap refusal.
	{
		Vector<double> cb(2 * CR);
		BenchCorpus(cb, 2 * CR, 0x2545F4914F6CDD1DULL);
		SC_CHECK(ScratchStore::DumpRange("BENCH-B-M1-o", 0, 2 * CR, cb.Begin(), why),
		         "P5 key B dump ok");
		SC_CHECK(ScratchStore::LoadRange("BENCH-B-M1-o", 0, 2 * CR, out, why) &&
		         CorpusExact(out, cb),
		         "P5 key B loads independently");
		SC_CHECK(!ScratchStore::LoadRange("BENCH-B-M1-o", 0, 2 * CR + 100, out, why),
		         "P5 beyond-stored-span refused");
		SC_CHECK(why.Find("gap") >= 0 || why.Find("hole") >= 0,
		         "P5 refusal names the gap/hole: " + why);
		SC_CHECK(out.IsEmpty(), "P5 failed load leaves output cleared");
		// Key A untouched by B's writes:
		SC_CHECK(ScratchStore::LoadRange("BENCH-A-M1-o", 0, n_main, out, why) &&
		         CorpusExact(out, corpus),
		         "P5 key A unaffected by key B activity");
	}

	// P6: corrupt-magic refusal, then restoration by re-dump. Rewrite the
	// chunk-1 file wholesale (FileOut truncates on open; no seek needed).
	{
		String chunk1 = AppendFileName(AppendFileName(ScratchStore::RootDir(), "BENCH-B-M1-o"), "1.seg");
		Vector<double> cb(2 * CR);
		BenchCorpus(cb, 2 * CR, 0x2545F4914F6CDD1DULL);
		Vector<unsigned char> bogus(24 + (int64)(2 * CR) * 8);
		bogus[0] = 'X'; bogus[1] = 'X'; bogus[2] = 'X'; bogus[3] = 'X';   // smash magic
		for (int i = 4; i < bogus.GetCount(); i++)
			bogus[i] = (unsigned char)(i * 31);                            // junk payload
		FileOut cw(chunk1);
		SC_CHECK(cw.IsOpen(), "P6 corrupt-writer opened");
		cw.Put(bogus.Begin(), bogus.GetCount());
		cw.Close();   // release the handle: the re-dump below must reopen for write
		SC_CHECK(!ScratchStore::LoadRange("BENCH-B-M1-o", 0, 2 * CR, out, why),
		         "P6 corrupt-magic load refused");
		SC_CHECK(why.Find("magic") >= 0, "P6 refusal names bad magic: " + why);
		SC_CHECK(ScratchStore::DumpRange("BENCH-B-M1-o", 0, 2 * CR, cb.Begin(), why),
		         "P6 re-dump restored segment");
		SC_CHECK(ScratchStore::LoadRange("BENCH-B-M1-o", 0, 2 * CR, out, why) &&
		         CorpusExact(out, cb),
		         "P6 restored load bit-exact");
	}

	// P7: LRU eviction order under a forced cap -- EXACT. Phase keys written
	// by earlier phases could pollute footprint equalities, so drop them all
	// and re-drain; then the trio runs on an empty tree where every stamp is
	// the in-process dump order (A < B < C) and no foreign segment can be
	// evicted in between.
	{
		ScratchStore::DropKey("BENCH-A-M1-o", why);
		ScratchStore::DropKey("BENCH-A2-M1-o", why);
		ScratchStore::DropKey("BENCH-B-M1-o", why);
		int64 drained = ScratchStore::Sweep(1);
		audit << "# P7 re-drain freed=" << IntStr64(drained) << "\n";
		audit.Flush();
		SC_CHECK(ScratchStore::TotalBytes() == 0, "P7 tree drained for exact-order proof");

		Vector<double> ca(CR), cb2(CR), cc2(CR);
		BenchCorpus(ca, CR, 111);
		BenchCorpus(cb2, CR, 222);
		BenchCorpus(cc2, CR, 333);
		int64 t0 = ScratchStore::TotalBytes();
		SC_CHECK(ScratchStore::DumpRange("LRU-A", 0, CR, ca.Begin(), why), "P7i A dumped");
		int64 t1 = ScratchStore::TotalBytes();
		SC_CHECK(ScratchStore::DumpRange("LRU-B", 0, CR, cb2.Begin(), why), "P7i B dumped");
		int64 t2 = ScratchStore::TotalBytes();
		SC_CHECK(ScratchStore::DumpRange("LRU-C", 0, CR, cc2.Begin(), why), "P7i C dumped");
		int64 t3 = ScratchStore::TotalBytes();
		int64 ba = t1 - t0;   // only A's footprint matters for the freed==bytes(A) proof
		// Cap leaves room for B+C only: A (oldest stamps) must die entirely.
		int64 cap = t3 - ba;
		int64 freed = ScratchStore::Sweep(cap);
		SC_CHECK(freed == ba, "P7 freed == bytes(A) exactly (" + IntStr64(freed) + " vs " + IntStr64(ba) + ")");
		SC_CHECK(!ScratchStore::LoadRange("LRU-A", 0, CR, out, why), "P7 A fully evicted");
		SC_CHECK(ScratchStore::LoadRange("LRU-B", 0, CR, out, why) && CorpusExact(out, cb2),
		         "P7 B survived bit-exact");
		SC_CHECK(ScratchStore::LoadRange("LRU-C", 0, CR, out, why) && CorpusExact(out, cc2),
		         "P7 C survived bit-exact");
		// P8: sweep idempotence at the same cap.
		SC_CHECK(ScratchStore::Sweep(cap) == 0, "P8 second sweep at same cap frees nothing");
	}

	// P9: cap-bounded write storm.
	{
		Vector<double> storm(CR);
		BenchCorpus(storm, CR, 777);
		for (int round = 0; round < 25; round++) {
			String k = "STORM-" + IntStr(round);
			SC_CHECK(ScratchStore::DumpRange(k, 0, CR, storm.Begin(), why),
			         "P9 storm dump round " + IntStr(round));
		}
		int64 big = ScratchStore::TotalBytes();
		SC_CHECK(big > 25 * CR * 8 / 2, "P9 storm footprint grew substantially (" + IntStr64(big) + ")");
		int64 freed = ScratchStore::Sweep(1024 * 1024);   // forced 1 MB cap
		SC_CHECK(freed > 0, "P9 storm sweep freed something");
		SC_CHECK(ScratchStore::TotalBytes() <= 1024 * 1024,
		         "P9 post-sweep footprint under 1 MB cap (" + IntStr64(ScratchStore::TotalBytes()) + ")");
		for (int round = 0; round < 25; round++)
			ScratchStore::DropKey("STORM-" + IntStr(round), why);
	}

	// P10: DropKey removal + final cleanup + describe snapshot.
	{
		SC_CHECK(ScratchStore::DropKey("LRU-B", why), "P10 drop LRU-B");
		SC_CHECK(ScratchStore::DropKey("LRU-C", why), "P10 drop LRU-C");
		SC_CHECK(!ScratchStore::LoadRange("LRU-B", 0, CR, out, why), "P10 dropped key refuses load");
		audit << "# P10 describe: " << ScratchStore::Describe() << "\n";
		audit.Flush();
	}

	audit << "# scratchbench phases done (checks=" << IntStr(checks) << " fails=" << IntStr(fails) << ")\n";
	audit.Flush();
	String verdict = "SCRATCHBENCH Final: checks=" + IntStr(checks) + " fails=" + IntStr(fails) +
	                 (fails == 0 ? " -> PASS" : " -> FAIL");
	audit << "# " << verdict << "\n";
	audit.Flush();
	Cout() << verdict << "\n";
}

} // namespace Overlook
