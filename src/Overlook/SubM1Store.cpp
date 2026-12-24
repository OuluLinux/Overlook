#include "Overlook.h"      // required first (repo convention)
#include "SubM1Store.h"
#include "Provenance.h"

namespace Overlook {

// ---------------------------------------------------------------------------
// Class-B helpers (P5 #27): directory naming + SERVER-day-boundary stamps.
// Both are deliberately tiny: the heavy lifting is the reused class-A v2
// machinery (CacheRowWriter above + CacheV2 readers). Byte discipline: every
// disk image here is Vector<unsigned char> / raw byte buffers -- Put/Get move
// BYTES (trap documented on CodecBlob::ExtractBytes).
// ---------------------------------------------------------------------------

String SubM1DirOf(const String& root, const String& venue, const String& sym, int gran_seconds) {
	String base = root.IsEmpty() ? GetOverlookFile("subm1") : root;
	String dir = AppendFileName(base, venue + "-" + sym + "-S" + IntStr(gran_seconds));
	RealizeDirectory(dir);
	return dir;
}

bool WriteDayStamps(const String& dir, const Vector<long long>& epochs) {
	Vector<unsigned char> img;
	img.Reserve(12 + 8 * epochs.GetCount());
	for (int i = 0; i < 4; i++) img.Add((unsigned char)"SDAY"[i]);
	for (int i = 0; i < 4; i++) img.Add(0);              // version = 1 LE u32
	img[4] = 1;
	uint32 n = (uint32)epochs.GetCount();
	for (int i = 0; i < 4; i++) img.Add((unsigned char)((n >> (8 * i)) & 0xFF));
	for (int k = 0; k < epochs.GetCount(); k++) {
		uint64 v = (uint64)epochs[k];                     // two's-complement-safe
		for (int i = 0; i < 8; i++) img.Add((unsigned char)((v >> (8 * i)) & 0xFF));
	}
	FileOut out(AppendFileName(dir, "daystamp.bin"));
	if (!out.IsOpen())
		return false;
	out.Put(img.Begin(), img.GetCount());
	return true;
}

bool LoadDayStamps(const String& dir, Vector<long long>& out) {
	out.Clear();
	FileIn in(AppendFileName(dir, "daystamp.bin"));
	if (!in.IsOpen())
		return false;
	int64 size = in.GetSize();
	if (size < 12 || size > (int64)8 * 1024 * 1024)       // sanity bound: stamps are tiny
		return false;
	Vector<unsigned char> raw;
	raw.SetCount((int)size);
	int got = in.Get(raw.Begin(), (int)size);
	if (got != (int)size)
		return false;
	for (int i = 0; i < 4; i++)
		if (raw[i] != (unsigned char)"SDAY"[i])
			return false;
	if (raw[4] != 1)
		return false;                                     // version gate
	uint32 n = 0;
	for (int i = 0; i < 4; i++) n |= ((uint32)raw[8 + i]) << (8 * i);
	if ((int64)size != 12 + (int64)8 * n)
		return false;                                     // length must match exactly
	out.SetCount((int)n);
	for (uint32 k = 0; k < n; k++) {
		uint64 v = 0;
		for (int i = 0; i < 8; i++) v |= ((uint64)raw[12 + (int)k * 8 + i]) << (8 * i);
		out[(int)k] = (long long)v;
	}
	return true;
}

// ---------------------------------------------------------------------------
// -subm1bench headless verification harness (P5 #27). Synthetic per-second
// corpus fed through the REAL CacheRowWriter into a class-B layout dir; the
// REAL CacheV2 readers verify compressed round-trips; provenance mixed-run
// census and day-stamp sidecars verify the class-B contract pieces. Ground
// truth stays tick-grid exact (integer-tick/1e5 prices, integer counts) so
// the v2 precision contract guarantees bit-exact equality.
// Fork constraints honored: no lambdas, no Map<>, IntStr numerics.
// ---------------------------------------------------------------------------
void SubM1BenchRun(const Vector<String>& tokens) {
	int rows = 150000;                       // multi-blob + tail like -v2rt default
	if (!tokens.IsEmpty()) {
		int n = ScanInt(tokens[0]);
		if (n > 0)
			rows = n;
	}

	Cout() << "SUBM1BENCH: starting class-B store verification (rows=" << IntStr(rows) << ")\n";
	FileOut audit(GetOverlookFile("subm1-bench.txt"));
	int checks = 0, fails = 0;
#define SB_CHECK(cond, msg) { checks++; if (!(cond)) { fails++; audit << "FAIL " << IntStr(checks) << ": " << (msg) << "\n"; Cout() << "SUBM1BENCH FAIL: " << (msg) << "\n"; } }

	// ---- synthetic per-second ground truth (class-B column roles) ------------
	// col0 open, col1 low, col2 high, col3 spread, col4 time (epoch secs),
	// col5 tick_count. Epoch base chosen weekday-session-plausible.
	long long t0 = 1735718400LL;             // 2025-01-01T00:00:00Z, arbitrary anchor
	Vector<double> src[6];
	for (int j = 0; j < 6; j++)
		src[j].SetCount(rows);
	long long tick = 1103789;
	for (int k = 0; k < rows; k++) {
		tick += (long long)((k * 1103515245u + 12345u) % 9u) - 4;   // deterministic wander
		double o = (double)tick / 100000.0;
		src[0][k] = o;
		src[1][k] = (double)(tick - 3) / 100000.0;
		src[2][k] = (double)(tick + 6) / 100000.0;
		src[3][k] = (double)((k * 17) % 23) / 100000.0;              // spread 0..22 pips-ish
		src[4][k] = (double)(t0 + k);                                // epoch SECONDS raw
		src[5][k] = (double)((k % 13 == 0) ? 0 : 1 + (k * 31) % 7);  // ticks/sec, zeros = thin seconds
	}

	// ---- W1: compressed class-B store via SubM1DirOf --------------------------
	// Bench namespace: NEVER real broker/symbol names -- fixture stores under
	// look-alike production dirs poisoned daystamps and prov once already
	// (queued worklog item 3). "__bench" cannot collide with a live venue.
	String dir = SubM1DirOf("", "__bench", "BENCHUSD", 1);
	SB_CHECK(!dir.IsEmpty() && DirectoryExists(dir), "SubM1DirOf did not realize dir");
	{
		CacheRowWriter w(dir, CreateBitmapVarintCodec(), 100000, "SUBM1-BENCH");
		SB_CHECK(w.ok, "writer reports not-ok");
		for (int k = 0; k < rows; k++)
			w.Add(src[0][k], src[1][k], src[2][k], src[3][k], src[4][k], src[5][k]);
		w.Flush();
	}   // destructor persists the five sidecar indexes

	static const int cols[5] = { 0, 1, 2, 3, 5 };
	String fp = AppendFileName(dir, Format("%d-%d-%d.bin", 0, 0, 0));
	SB_CHECK(HasV2Index(fp), "compressed col missing sidecar");
	String tfp = AppendFileName(dir, Format("%d-%d-%d.bin", 0, 4, 0));
	SB_CHECK(!HasV2Index(tfp), "time column got a sidecar (must stay raw)");
	{
		FileIn probe(tfp);
		SB_CHECK(probe.IsOpen() && probe.GetSize() == (int64)rows * 8,
		         "time file not fixed-width rows*8");
	}

	// ---- R1/R2: whole-file + windowed read-back exactness ---------------------
	for (int ci = 0; ci < 5; ci++) {
		int j = cols[ci];
		String f = AppendFileName(dir, Format("%d-%d-%d.bin", 0, j, 0));
		Vector<double> got;
		SB_CHECK(ReadV2All(f, got) && got.GetCount() == rows,
		         "ReadV2All short/refused col " + IntStr(j));
		if (got.GetCount() != rows)
			continue;
		int bad = -1;
		for (int k = 0; k < rows; k++)
			if (got[k] != src[j][k]) { bad = k; break; }
		SB_CHECK(bad < 0, "col " + IntStr(j) + " mismatch at row " + IntStr(bad));
	}
	// Windowed shape straddling the CH boundary (same discipline as consumers).
	{
		int lo = (1 << 16) - 77, hi = (1 << 16) + 77;
		if (hi < rows) {
			Vector<double> win;
			SB_CHECK(ReadV2Range(fp, lo, hi, win), "straddle ReadV2Range refused");
			bool exact = win.GetCount() == hi - lo + 1;
			for (int r = lo; exact && r <= hi; r++)
				if (win[r - lo] != src[0][r]) exact = false;
			SB_CHECK(exact, "straddle window values mismatch");
		}
	}

	// ---- W2/R3: LEGACY-mode sibling store (nullptr codec gate) ----------------
	String ldir = SubM1DirOf("", "__bench", "BENCHUSD_LEG", 1);
	{
		CacheRowWriter w(ldir);                 // no codec => legacy raw f64
		SB_CHECK(w.ok, "legacy writer reports not-ok");
		for (int k = 0; k < 4096; k++)
			w.Add(src[0][k], src[1][k], src[2][k], src[3][k], src[4][k], src[5][k]);
		w.Flush();                              // explicit tail push (destructor does NOT flush)
	}
	String lfp = AppendFileName(ldir, Format("%d-%d-%d.bin", 0, 0, 0));
	SB_CHECK(!HasV2Index(lfp), "legacy store grew a sidecar (gate leak)");
	{
		FileIn lin(lfp);
		SB_CHECK(lin.IsOpen() && lin.GetSize() == (int64)4096 * 8, "legacy file wrong width");
		double first = 0.0;
		if (lin.IsOpen()) {
			lin.Seek(0);
			lin.Get(&first, sizeof(double));
		}
		SB_CHECK(first == src[0][0], "legacy raw value mismatch");
	}

	// ---- P: mixed real/sim provenance census ----------------------------------
	{
		Prov::Writer pw;
		for (int k = 0; k < 100; k++)            pw.Add(PROV_S1_REAL_TICK);
		for (int k = 0; k < 7; k++)              pw.Add(PROV_EMPTY);       // thin second
		for (int k = 0; k < 50; k++)             pw.Add(PROV_S1_SIMULATED);
		SB_CHECK(pw.Rows() == 157, "prov writer row count drift");
		SB_CHECK(pw.Save(dir), "prov save failed");
		Vector<Prov::Run> runs;
		int nrows = -1;
		String census;
		SB_CHECK(Prov::Load(dir, runs, nrows, census) && nrows == 157, "prov load failed/short");
		SB_CHECK(census.Find("S1_REAL_TICK=100") >= 0, "census missing real code: " + census);
		SB_CHECK(census.Find("S1_SIMULATED=50") >= 0, "census missing sim code: " + census);
		SB_CHECK(census.Find("EMPTY=7") >= 0, "census missing empty code: " + census);
		audit << "prov census [" << census << "]\n";
	}

	// ---- D: SERVER-day-boundary stamps round-trip ------------------------------
	{
		Vector<long long> days;
		days.Add(t0);
		days.Add(t0 + 86400);
		days.Add(t0 + 5 * 86400 + 3600);        // venue-local midnight off-UTC on purpose
		SB_CHECK(WriteDayStamps(dir, days), "daystamp write failed");
		Vector<long long> back;
		SB_CHECK(LoadDayStamps(dir, back) && back.GetCount() == 3, "daystamp load failed/short");
		bool exact = back.GetCount() == 3;
		for (int i = 0; exact && i < 3; i++)
			if (back[i] != days[i]) exact = false;
		SB_CHECK(exact, "daystamp values mismatch");
		Vector<long long> none;
		SB_CHECK(!LoadDayStamps(AppendFileName(GetOverlookFile("subm1"), "no-such-dir-S1"), none),
		         "daystamp load accepted a missing dir");
	}

	// ---- C: retention policy sanity (constants are the policy surface) --------
	SB_CHECK(kSimS1MaxRowsPerStore > 30LL * 86400, "sim cap below one month of seconds");

	String verdict = fails == 0 ? "PASS" : "FAIL";
	audit << "SUBM1BENCH final: checks=" << IntStr(checks) << " fails=" << IntStr(fails)
	      << " -> " << verdict << "\n";
	audit.Close();
	String sum = "SUBM1BENCH checks=" + IntStr(checks) + " fails=" + IntStr(fails) + " -> " + verdict;
	Cout() << sum << "\n";
	ReleaseLog(sum);
#undef SB_CHECK
}

} // namespace Overlook