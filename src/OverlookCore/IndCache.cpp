#include "Overlook.h"        // required FIRST: establishes Upp/UPP namespaces (house rule)
#include "IndCache.h"

namespace Overlook {

// ---------------------------------------------------------------------------
// P7 #32 internals. Fork notes honored throughout (P6 lessons applied up
// front): no Map<>, no lambdas, Put/Get move BYTES (images are Vector<unsigned
// char>), sized Vector ctor never initializes (explicit fills), Array<> -- NOT
// Vector<> -- for the recency table (fork Vector demands trivially-relocatable
// elements), IntStr64 for 64-bit formatting, manual swaps in sorts. Lock
// discipline mirrors ScratchStore: g_ind_lock guards the touch table + scan
// mutations; ManTouchStampOf/ScanManifests run only under that lock or
// single-threaded (harness).
// ---------------------------------------------------------------------------

static const int kManifestSize = 28;   // 4+4+8+8+4, see header layout spec
static const char* kManifestName = "indmeta.bin";

static Mutex     g_ind_lock;
static int64     g_ind_seq = 0;

struct ManTouch {
	String path;
	int64  last_seq;
};
static Array<ManTouch> g_man_touches;

static void TouchManifest(const String& path) {
	g_ind_lock.Enter();
	int64 now = ++g_ind_seq;
	bool found = false;
	for (int i = 0; i < g_man_touches.GetCount(); i++) {
		if (g_man_touches[i].path == path) {
			g_man_touches[i].last_seq = now;
			found = true;
			break;
		}
	}
	if (!found) {
		ManTouch t;
		t.path = path;
		t.last_seq = now;
		g_man_touches.Add(t);
	}
	g_ind_lock.Leave();
}

static int64 ManTouchStampOf(const String& path) {   // caller holds g_ind_lock
	int64 stamp = 0;   // unknown (restart-discovered) ages out FIRST
	for (int i = 0; i < g_man_touches.GetCount(); i++)
		if (g_man_touches[i].path == path) {
			stamp = g_man_touches[i].last_seq;
			break;
		}
	return stamp;
}

// LE scalar helpers (internal linkage; deliberate duplication of the tiny
// ScratchStore equivalents rather than a shared util -- house rule: three
// similar lines beat a premature abstraction). Names carry the Man-prefix
// because uppbuilder's BLITZ unity path concatenates every package .cpp into
// ONE translation unit: file-scope names must be unique package-wide or the
// unity compile dies with C2371 redefinitions (hit 2026-12-23, p6-build-1).
static void ImgPutU32(Vector<unsigned char>& img, uint32 v) {
	for (int i = 0; i < 4; i++)
		img.Add((unsigned char)((v >> (8 * i)) & 0xFF));
}
static void ImgPutI64(Vector<unsigned char>& img, int64 v) {
	uint64 u = (uint64)v;   // two's-complement-safe reinterpret
	for (int i = 0; i < 8; i++)
		img.Add((unsigned char)((u >> (8 * i)) & 0xFF));
}
static uint32 ManBufGetU32(const unsigned char* b) {
	return (uint32)b[0] | ((uint32)b[1] << 8) | ((uint32)b[2] << 16) | ((uint32)b[3] << 24);
}
static int64 ManBufGetI64(const unsigned char* b) {
	uint64 u = 0;
	for (int i = 0; i < 8; i++)
		u |= ((uint64)b[i]) << (8 * i);
	return (int64)u;
}

// --- public surface ------------------------------------------------------------

String IndCache::RootDir() {
	String dir = GetOverlookFile("indcache");
	RealizeDirectory(dir);
	return dir;
}

bool IndCache::ValidateKey(const String& key, String& why) {
	why.Clear();
	if (key.IsEmpty()) {
		why = "empty key refused";
		return false;
	}
	if (key == "." || key == "..") {
		why = "relative-path key refused";
		return false;
	}
	if (key.GetCount() > 96) {   // corecache identity names lengthen with arghash
		why = "key longer than 96 chars refused";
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

static String ManKeyDirRealized(const String& key) {
	String dir = AppendFileName(IndCache::RootDir(), key);
	RealizeDirectory(dir);
	return dir;
}

bool IndCache::StampManifest(const String& key, const Meta& meta, String& why) {
	why.Clear();
	if (!ValidateKey(key, why))
		return false;
	if (meta.watermark < 0) {
		why = "watermark must be >= 0 rows (got " + IntStr64(meta.watermark) + ")";
		return false;
	}
	if (meta.demander != IDC_AUTOMATED && meta.demander != IDC_HUMAN) {
		why = "unknown demander class " + IntStr(meta.demander) + " refused";
		return false;
	}
	Vector<unsigned char> img;
	img.Reserve(kManifestSize);
	img.Add('I'); img.Add('D'); img.Add('M'); img.Add('1');
	ImgPutU32(img, 1);
	ImgPutI64(img, meta.watermark);
	ImgPutI64(img, meta.restamp);
	ImgPutU32(img, (uint32)meta.demander);
	String path = AppendFileName(ManKeyDirRealized(key), kManifestName);
	FileOut out(path);
	if (!out.IsOpen()) {
		why = "cannot open manifest " + path;
		return false;
	}
	out.Put(img.Begin(), img.GetCount());
	TouchManifest(path);
	return true;
}

// Parse helper: reads + validates the whole manifest. On failure, why names
// the defect and meta stays untouched.
static bool ParseManifest(const String& path, IndCache::Meta& meta, String& why) {
	why.Clear();
	FileIn in(path);
	if (!in.IsOpen()) {
		why = "manifest absent: " + path;
		return false;
	}
	int64 size = in.GetSize();
	if (size != kManifestSize) {
		why = "corrupt: manifest size " + IntStr64(size) + " != " + IntStr(kManifestSize);
		return false;
	}
	unsigned char hdr[kManifestSize];
	if (in.Get(hdr, kManifestSize) != kManifestSize) {
		why = "corrupt: manifest short read";
		return false;
	}
	if (!(hdr[0] == 'I' && hdr[1] == 'D' && hdr[2] == 'M' && hdr[3] == '1')) {
		why = "corrupt: bad magic";
		return false;
	}
	if (ManBufGetU32(hdr + 4) != 1) {
		why = "corrupt: unsupported version " + IntStr(ManBufGetU32(hdr + 4));
		return false;
	}
	meta.watermark = ManBufGetI64(hdr + 8);
	meta.restamp   = ManBufGetI64(hdr + 16);
	meta.demander  = (int)ManBufGetU32(hdr + 24);
	if (meta.demander != IndCache::IDC_AUTOMATED && meta.demander != IndCache::IDC_HUMAN) {
		why = "corrupt: unknown demander class " + IntStr(meta.demander);
		return false;
	}
	return true;
}

IndCache::Verdict IndCache::Classify(const Meta& meta, int64 cur_rows, int64 cur_restamp) {
	Verdict v;
	if (meta.watermark < 0) {
		v.use = IU_RECOMPUTE;
		v.why = "recompute: stored watermark unset (" + IntStr64(meta.watermark) + ")";
		return v;
	}
	if (cur_rows < 0) {
		v.use = IU_RECOMPUTE;
		v.why = "recompute: negative current rows " + IntStr64(cur_rows);
		return v;
	}
	if (meta.restamp != cur_restamp) {
		v.use = IU_RECOMPUTE;
		v.why = "recompute: input restamped since store (token " + IntStr64(meta.restamp) +
		        " -> " + IntStr64(cur_restamp) + "); D11 kills the whole entry";
		return v;
	}
	if (cur_rows < meta.watermark) {
		v.use = IU_RECOMPUTE;
		v.why = "recompute: rows regressed below cached watermark (" + IntStr64(cur_rows) +
		        " < " + IntStr64(meta.watermark) + "); hole-free invariant violated, distrust prefix";
		return v;
	}
	if (cur_rows == meta.watermark) {
		v.use = IU_FULL;
		v.valid_rows = cur_rows;
		v.why = "full: inputs unchanged since store (rows " + IntStr64(cur_rows) + ")";
		return v;
	}
	v.use = IU_PREFIX_EXTEND;
	v.valid_rows = meta.watermark;
	v.why = "extend: rows [0," + IntStr64(meta.watermark) + ") valid until the last processed"
	        " time point; recompute live tail [" + IntStr64(meta.watermark) + ", " +
	        IntStr64(cur_rows) + ")";
	return v;
}

bool IndCache::CheckManifest(const String& key, int64 cur_rows, int64 cur_restamp,
                             Verdict& v, String& why) {
	why.Clear();
	v = Verdict();   // fail-closed default: IU_RECOMPUTE
	if (!ValidateKey(key, why))
		return false;
	String path = AppendFileName(AppendFileName(RootDir(), key), kManifestName);
	IndCache::Meta meta;
	if (!ParseManifest(path, meta, why))
		return false;
	TouchManifest(path);
	v = Classify(meta, cur_rows, cur_restamp);
	return true;
}

bool IndCache::DropKey(const String& key, String& why) {
	why.Clear();
	if (!ValidateKey(key, why))
		return false;
	String path = AppendFileName(AppendFileName(RootDir(), key), kManifestName);
	DeleteFile(path);
	ReleaseLog("MEMDBG indcache drop key=" + key);
	return true;
}

// Gather every manifest under the indcache root (one key-dir level deep).
static void ScanManifests(Vector<String>& paths) {
	paths.Clear();
	FindFile fd(AppendFileName(IndCache::RootDir(), "*"));
	while (fd) {
		bool is_dir = fd.IsFolder();
		String here = fd.GetPath();
		fd.Next();
		if (!is_dir)
			continue;
		String p = AppendFileName(here, kManifestName);
		FileIn probe(p);
		if (probe.IsOpen())
			paths.Add(p);
	}
}

void IndCache::RankIndEvictOrder(const Vector<EvictView>& views, Array<int>& out_order) {
	out_order.SetCount(views.GetCount());
	for (int i = 0; i < views.GetCount(); i++)
		out_order[i] = i;
	// Selection sort, evict-first: LOWER demander class first (starvation rail:
	// automated yields to human regardless of age), then oldest stamp first,
	// restart-discovered (stamp 0) ahead of any touched entry. Strict-less
	// comparisons keep scan order among equals (documented, adequate policy).
	for (int a = 0; a < out_order.GetCount(); a++)
		for (int b = a + 1; b < out_order.GetCount(); b++) {
			const EvictView& va = views[out_order[a]];
			const EvictView& vb = views[out_order[b]];
			if (vb.demander < va.demander ||
			    (vb.demander == va.demander && vb.last_seq < va.last_seq)) {
				int t = out_order[a];   // manual swap (fork: no Swap guarantee)
				out_order[a] = out_order[b];
				out_order[b] = t;
			}
		}
}

int64 IndCache::Sweep(int64 max_bytes) {
	if (max_bytes <= 0)
		return 0;
	g_ind_lock.Enter();
	Vector<String> paths;
	ScanManifests(paths);
	Vector<int64> sizes;
	for (int i = 0; i < paths.GetCount(); i++) {
		FileIn probe(paths[i]);
		sizes.Add(probe.IsOpen() ? probe.GetSize() : 0);
	}
	int64 total = 0;
	for (int i = 0; i < sizes.GetCount(); i++)
		total += sizes[i];
	int64 freed = 0;
	// Build eviction views: parseable manifests carry their recorded class;
	// unparseable ones are garbage -- they rank as AUTOMATED/stamp-0 and die
	// first (named by the sweep log line below, never silently kept).
	Vector<EvictView> views;
	for (int i = 0; i < paths.GetCount(); i++) {
		EvictView ev;
		String why;
		IndCache::Meta meta;
		if (ParseManifest(paths[i], meta, why)) {
			ev.demander = meta.demander;
		}
		else {
			ev.demander = IDC_AUTOMATED;   // corrupt => first to die
		}
		ev.last_seq = ManTouchStampOf(paths[i]);
		views.Add(ev);
	}
	Array<int> order;
	RankIndEvictOrder(views, order);
	for (int k = 0; k < order.GetCount() && total > max_bytes; k++) {
		int i = order[k];
		DeleteFile(paths[i]);
		total -= sizes[i];
		freed += sizes[i];
	}
	g_ind_lock.Leave();
	if (freed > 0)
		ReleaseLog("MEMDBG indcache sweep freed=" + IntStr64(freed) +
		           " total_now=" + IntStr64(total) + " cap=" + IntStr64(max_bytes));
	return freed;
}

int64 IndCache::TotalBytes() {
	Vector<String> paths;
	g_ind_lock.Enter();
	ScanManifests(paths);
	g_ind_lock.Leave();
	int64 total = 0;
	for (int i = 0; i < paths.GetCount(); i++) {
		FileIn probe(paths[i]);
		if (probe.IsOpen())
			total += probe.GetSize();
	}
	return total;
}

String IndCache::Describe() {
	Vector<String> paths;
	g_ind_lock.Enter();
	ScanManifests(paths);
	g_ind_lock.Leave();
	int64 total = 0;
	int humans = 0, automated = 0, unreadable = 0;
	for (int i = 0; i < paths.GetCount(); i++) {
		FileIn probe(paths[i]);
		if (probe.IsOpen())
			total += probe.GetSize();
		IndCache::Meta meta;
		String why;
		if (ParseManifest(paths[i], meta, why)) {
			if (meta.demander == IDC_HUMAN) humans++; else automated++;
		}
		else
			unreadable++;
	}
	return "indcache manifests=" + IntStr(paths.GetCount()) +
	       " human=" + IntStr(humans) + " automated=" + IntStr(automated) +
	       " unreadable=" + IntStr(unreadable) + " bytes=" + IntStr64(total);
}

// ===========================================================================
// P7 #32 harness: -indcache
// ===========================================================================

#define IC_CHECK(cond, text) \
	{ checks++; if (!(cond)) { fails++; audit << "FAIL: " << text << "\n"; } }

void IndCacheRun(const Vector<String>& tokens) {
	FileOut audit(GetOverlookFile("indcache.txt"));
	int checks = 0, fails = 0;
	audit << "# INDICACHE entry tokens=" << IntStr(tokens.GetCount())
	      << " config_cap_mb=" << IntStr(Config::indcache_mb) << "\n";
	audit.Flush();

	String why;

	// V1: classification matrix -- pure policy, no IO. Old price data never
	// changes (D11): the watermark alone governs validity.
	{
		IndCache::Meta m;
		m.watermark = 1000;
		m.restamp = 7;
		m.demander = IndCache::IDC_HUMAN;
		IndCache::Verdict v;
		v = IndCache::Classify(m, 1500, 7);
		IC_CHECK(v.use == IndCache::IU_PREFIX_EXTEND && v.valid_rows == 1000,
		         "V1 growth past watermark extends trusted prefix to 1000");
		IC_CHECK(v.why.Find("valid until") >= 0, "V1 extend reason names the watermark rule");
		v = IndCache::Classify(m, 1000, 7);
		IC_CHECK(v.use == IndCache::IU_FULL, "V1 equal rows = FULL");
		v = IndCache::Classify(m, 999, 7);
		IC_CHECK(v.use == IndCache::IU_RECOMPUTE && v.why.Find("regress") >= 0,
		         "V1 row regression refuses prefix by name");
		v = IndCache::Classify(m, 2000, 8);
		IC_CHECK(v.use == IndCache::IU_RECOMPUTE && v.why.Find("restamp") >= 0,
		         "V1 restamp token mismatch kills the WHOLE entry (even grown rows)");
		m.watermark = -1;
		v = IndCache::Classify(m, 100, 7);
		IC_CHECK(v.use == IndCache::IU_RECOMPUTE, "V1 unset watermark recomputes");
		m.watermark = 1000;
		v = IndCache::Classify(m, -5, 7);
		IC_CHECK(v.use == IndCache::IU_RECOMPUTE, "V1 negative current rows recompute");
	}

	// E1: eviction ranking goldens -- class DOMINATES age (starvation rail):
	// automated entries die before human ones even when the human entry is
	// OLDER. views: 0=h_old{H,3} 1=a_new{A,9} 2=h_new{H,8} 3=a_old{A,1}
	// expected evict-first order: a_old, a_new, h_old, h_new = {3,1,0,2}.
	{
		using EV = IndCache::EvictView;
		Vector<EV> views;
		EV e0; e0.demander = IndCache::IDC_HUMAN;     e0.last_seq = 3; views.Add(e0);
		EV e1; e1.demander = IndCache::IDC_AUTOMATED; e1.last_seq = 9; views.Add(e1);
		EV e2; e2.demander = IndCache::IDC_HUMAN;     e2.last_seq = 8; views.Add(e2);
		EV e3; e3.demander = IndCache::IDC_AUTOMATED; e3.last_seq = 1; views.Add(e3);
		Array<int> order;
		IndCache::RankIndEvictOrder(views, order);
		IC_CHECK(order.GetCount() == 4 && order[0] == 3 && order[1] == 1 &&
		         order[2] == 0 && order[3] == 2,
		         "E1 class-dominant order {a_old,a_new,h_old,h_new}");
		IC_CHECK(order.GetCount() == 4 && order[2] == 0,
		         "E1 starvation rail: OLD human survives NEWER automated (age does not override class)");
	}

	// E2: within-class LRU + restart-discovered dominance + tie stability.
	{
		using EV = IndCache::EvictView;
		Vector<EV> views;
		EV z; z.demander = IndCache::IDC_HUMAN; z.last_seq = 0; views.Add(z);       // restart leftover
		EV o; o.demander = IndCache::IDC_HUMAN; o.last_seq = 5; views.Add(o);
		EV n; n.demander = IndCache::IDC_HUMAN; n.last_seq = 9; views.Add(n);
		EV t1; t1.demander = IndCache::IDC_HUMAN; t1.last_seq = 5; views.Add(t1);   // ties keep scan order
		Array<int> order;
		IndCache::RankIndEvictOrder(views, order);
		IC_CHECK(order.GetCount() == 4 && order[0] == 0,
		         "E2 restart-discovered (stamp 0) ages out first within class");
		IC_CHECK(order.GetCount() == 4 && order[1] == 1 && order[2] == 3 && order[3] == 2,
		         "E2 equal stamps keep scan order (stable policy), newest survives");
		// Cross-class with zero stamp: class still dominates recency.
		Vector<EV> x;
		EV a; a.demander = IndCache::IDC_AUTOMATED; a.last_seq = 5; x.Add(a);
		EV h; h.demander = IndCache::IDC_HUMAN;     h.last_seq = 0; x.Add(h);
		IndCache::RankIndEvictOrder(x, order);
		IC_CHECK(order.GetCount() == 2 && order[0] == 0,
		         "E2 automated outranks human even at younger stamp");
		// Degenerate inputs.
		Vector<EV> empty_views;
		IndCache::RankIndEvictOrder(empty_views, order);
		IC_CHECK(order.IsEmpty(), "E2 empty input ranks to empty order");
	}

	// F1: manifest round-trip + corruption refusals through REAL disk IO.
	{
		IndCache::Meta m;
		m.watermark = 1234;
		m.restamp = 77;
		m.demander = IndCache::IDC_AUTOMATED;
		IC_CHECK(IndCache::StampManifest("IC-RT-1", m, why),
		         "F1 stamp ok (why: " + why + ")");
		IndCache::Verdict v;
		IC_CHECK(IndCache::CheckManifest("IC-RT-1", 2000, 77, v, why),
		         "F1 check parses own manifest");
		IC_CHECK(v.use == IndCache::IU_PREFIX_EXTEND && v.valid_rows == 1234,
		         "F1 round-tripped watermark classifies exactly");
		// Full case echoes back unchanged.
		IC_CHECK(IndCache::CheckManifest("IC-RT-1", 1234, 77, v, why) &&
		         v.use == IndCache::IU_FULL,
		         "F1 equal-rows FULL through disk round-trip");
		// Restamp mismatch through the real path.
		IC_CHECK(IndCache::CheckManifest("IC-RT-1", 5000, 78, v, why) &&
		         v.use == IndCache::IU_RECOMPUTE,
		         "F1 restamp refusal through disk round-trip");
		// Negative-watermark stamp refused by name BEFORE touching disk.
		m.watermark = -3;
		IC_CHECK(!IndCache::StampManifest("IC-RT-1", m, why) && !why.IsEmpty(),
		         "F1 negative watermark stamp refused: " + why);
		// Corruption: smash the magic wholesale.
		String path = AppendFileName(AppendFileName(IndCache::RootDir(), "IC-RT-1"), "indmeta.bin");
		Vector<unsigned char> bogus;
		bogus.SetCount(kManifestSize);
		for (int i = 0; i < bogus.GetCount(); i++)
			bogus[i] = 0x58;   // 'X' fill -- explicit init (fork sized ctor trap)
		{
			FileOut cw(path);
			IC_CHECK(cw.IsOpen(), "F1 corrupt-writer opened");
			cw.Put(bogus.Begin(), bogus.GetCount());
		}
		IC_CHECK(!IndCache::CheckManifest("IC-RT-1", 2000, 77, v, why) &&
		         v.use == IndCache::IU_RECOMPUTE && why.Find("magic") >= 0,
		         "F1 corrupt magic refuses fail-closed: " + why);
		// Wrong version next.
		bogus[0] = 'I'; bogus[1] = 'D'; bogus[2] = 'M'; bogus[3] = '1';
		bogus[4] = 9; bogus[5] = 0; bogus[6] = 0; bogus[7] = 0;   // version = 9
		{
			FileOut cw(path);
			cw.Put(bogus.Begin(), bogus.GetCount());
		}
		IC_CHECK(!IndCache::CheckManifest("IC-RT-1", 2000, 77, v, why) &&
		         why.Find("version") >= 0,
		         "F1 bad version refuses fail-closed: " + why);
		// Short file next (truncation).
		bogus.SetCount(10);
		{
			FileOut cw(path);
			cw.Put(bogus.Begin(), bogus.GetCount());
		}
		IC_CHECK(!IndCache::CheckManifest("IC-RT-1", 2000, 77, v, why) &&
		         why.Find("size") >= 0,
		         "F1 truncated manifest refuses fail-closed: " + why);
		// Absent-manifest case is a NAMED miss, not a failure storm.
		IC_CHECK(!IndCache::CheckManifest("IC-NOPE-1", 100, 0, v, why) &&
		         v.use == IndCache::IU_RECOMPUTE && why.Find("absent") >= 0,
		         "F1 absent manifest = named first-computation path: " + why);
	}

	// F2: EXACT sweep proof on a drained baseline (scratchbench P7 discipline):
	// all-HUMAN trio first (pure LRU within class), then the class-dominance
	// live proof (young automated dies before OLD human -- pure LRU would kill
	// the human first; class dominance must override). Foreign manifests can
	// pollute footprint equalities, so drop known keys and drain to empty.
	{
		IndCache::DropKey("IC-RT-1", why);
		IndCache::DropKey("IC-SW-A", why);
		IndCache::DropKey("IC-SW-B", why);
		IndCache::DropKey("IC-SW-C", why);
		int64 drained = IndCache::Sweep(1);   // empties the tree completely
		audit << "# F2 re-drain freed=" << IntStr64(drained) << "\n";
		audit.Flush();
		IC_CHECK(IndCache::TotalBytes() == 0, "F2 tree drained for exact proofs");

		// Part 1: same-class LRU -- A < B < C stamp order; cap leaves room for
		// B+C only, so freed must be EXACTLY A's bytes.
		int64 t0 = IndCache::TotalBytes();
		IndCache::Meta m;
		m.watermark = 10;
		m.restamp = 0;
		m.demander = IndCache::IDC_HUMAN;
		IC_CHECK(IndCache::StampManifest("IC-SW-A", m, why), "F2 A stamped");
		int64 t1 = IndCache::TotalBytes();
		IC_CHECK(IndCache::StampManifest("IC-SW-B", m, why), "F2 B stamped");
		int64 t2 = IndCache::TotalBytes();
		IC_CHECK(IndCache::StampManifest("IC-SW-C", m, why), "F2 C stamped");
		int64 t3 = IndCache::TotalBytes();
		int64 s = t1 - t0;   // one manifest's byte cost
		IC_CHECK(s == kManifestSize && t2 - t1 == s && t3 - t2 == s,
		         "F2 each manifest occupies exactly 28 bytes");
		int64 cap = t3 - s;
		int64 freed = IndCache::Sweep(cap);
		IC_CHECK(freed == s, "F2 freed == bytes(A) exactly (" + IntStr64(freed) + ")");
		IndCache::Verdict v;
		IC_CHECK(!IndCache::CheckManifest("IC-SW-A", 100, 0, v, why),
		         "F2 oldest-in-class A fully evicted");
		IC_CHECK(IndCache::CheckManifest("IC-SW-B", 100, 0, v, why) &&
		         IndCache::CheckManifest("IC-SW-C", 100, 0, v, why),
		         "F2 newer same-class survivors intact");
		IC_CHECK(IndCache::Sweep(cap) == 0, "F2 sweep idempotent at same cap");

		// Part 2: class dominance beats stamps -- H (human) stamped FIRST (older
		// stamp, pure-LRU victim), then N (automated, younger). Cap forces one
		// deletion: N must die, H must survive despite its older stamp.
		IndCache::DropKey("IC-SW-N", why);
		m.demander = IndCache::IDC_HUMAN;
		IC_CHECK(IndCache::StampManifest("IC-SW-H", m, why), "F2 old-human stamped");
		m.demander = IndCache::IDC_AUTOMATED;
		IC_CHECK(IndCache::StampManifest("IC-SW-N", m, why), "F2 young-automated stamped");
		int64 cap2 = IndCache::TotalBytes() - kManifestSize;
		freed = IndCache::Sweep(cap2);
		IC_CHECK(freed == kManifestSize, "F2 exactly one manifest freed");
		IC_CHECK(!IndCache::CheckManifest("IC-SW-N", 100, 0, v, why),
		         "F2 STARVATION RAIL: automated N died despite NEWER stamp");
		IC_CHECK(IndCache::CheckManifest("IC-SW-H", 100, 0, v, why),
		         "F2 old human H survived (class dominance over age)");
	}

	// F3: cap-bounded storm under a forced tiny cap, then full cleanup.
	{
		IndCache::Meta m;
		m.watermark = 5;
		m.restamp = 0;
		for (int round = 0; round < 40; round++) {
			m.demander = (round % 2) ? IndCache::IDC_HUMAN : IndCache::IDC_AUTOMATED;
			IC_CHECK(IndCache::StampManifest("IC-STORM-" + IntStr(round), m, why),
			         "F3 storm stamp round " + IntStr(round));
		}
		int64 big = IndCache::TotalBytes();
		IC_CHECK(big >= 40 * kManifestSize, "F3 storm footprint grew (" + IntStr64(big) + ")");
		int64 freed = IndCache::Sweep(1024);   // forced 1 KB cap
		IC_CHECK(freed > 0, "F3 storm sweep freed something");
		IC_CHECK(IndCache::TotalBytes() <= 1024,
		         "F3 post-sweep footprint under 1 KB cap (" + IntStr64(IndCache::TotalBytes()) + ")");
		for (int round = 0; round < 40; round++)
			IndCache::DropKey("IC-STORM-" + IntStr(round), why);
		IndCache::DropKey("IC-SW-B", why);
		IndCache::DropKey("IC-SW-C", why);
		IndCache::DropKey("IC-SW-H", why);
		IndCache::DropKey("IC-NOPE-1", why);
		audit << "# F3 describe: " << IndCache::Describe() << "\n";
		audit.Flush();
	}

	audit << "# indicache phases done (checks=" << IntStr(checks) << " fails=" << IntStr(fails) << ")\n";
	audit.Flush();
	String verdict = "INDICACHE Final: checks=" + IntStr(checks) + " fails=" + IntStr(fails) +
	                 (fails == 0 ? " -> PASS" : " -> FAIL");
	audit << "# " << verdict << "\n";
	audit.Flush();
	Cout() << verdict << "\n";
}

} // namespace Overlook