#include "Overlook.h"        // required FIRST: house-rule core shim (Core + libmt, no GUI stack)
#include "BatchEngine.h"

#include <OverlookCore/Common.h>       // Config, CacheBudget, GetOverlookFile, UserExc, TestExtremumCache
#include <OverlookCore/System.h>       // GetSystem / CreateSingle chain
#include <OverlookCore/Core.h>         // Core buffers for the dump verbs
#include <OverlookCore/HistoricalData.h>  // HstFile::Inventory, HistDataDownloader, HistoricalDataImport
#include <OverlookCore/VenueRegistry.h>
#include <OverlookCore/CodecSPI.h>
#include <OverlookCore/L1WindowCache.h>
#include <OverlookCore/CacheV2.h>
#include <OverlookCore/SubM1Store.h>
#include <OverlookCore/SubM1Rec.h>
#include <OverlookCore/ScratchStore.h>
#include <OverlookCore/IndCache.h>
#include <OverlookCore/MergeReceipt.h>
#include <OverlookCore/OrderRouter.h>
#include <OverlookCore/ViewBoundary.h>
#include <OverlookCore/Calendar.h>     // calexport: CalEvent store reader

#ifdef PLATFORM_WIN32
#include <windows.h>       // GetTickCount, GetLocalTime, wsprintfA (harness timing), ExitProcess
#endif

using namespace Overlook;namespace Overlook {

// TEMP(diag): case-insensitive ASCII upper for symbol/period name matching
String DiagUpper(String s) {
	String r;
	for (int i = 0; i < s.GetCount(); i++) {
		char ch = s[i];
		if (ch >= 'a' && ch <= 'z')
			ch = (char)(ch - 32);
		r << ch;
	}
	return r;
}

// TEMP(diag): strict integer parse (ScanInt overloads don't take String+default here)
bool DiagIsInt(const String& s, int& out) {
	if (s.IsEmpty())
		return false;
	int i = (s[0] == '-' || s[0] == '+') ? 1 : 0;
	if (i >= s.GetCount())
		return false;
	int64 v = 0;
	for (; i < s.GetCount(); i++) {
		if (s[i] < '0' || s[i] > '9')
			return false;
		v = v * 10 + (s[i] - '0');
	}
	if (s[0] == '-')
		v = -v;
	out = (int)v;
	return true;
}


// Resolve the MT4 terminal .hst history directory: explicit argument >
// "hst_dir=" in tmp\overlook.ini > default Weltrade-Demo history folder of
// the local terminal data root. Shared by -hstinfo (P1) and -merge (P3).
static String ResolveHstDir(const String& arg) {
	String dir = arg;
	if (dir.IsEmpty()) {
		FileIn ini(GetOverlookFile("overlook.ini"));
		if (ini.IsOpen()) {
			while (!ini.IsEof()) {
				Vector<String> kv = Split(ini.GetLine(), '=');
				if (kv.GetCount() == 2 && kv[0] == "hst_dir") {
					dir = kv[1];
					break;
				}
			}
		}
	}
	if (dir.IsEmpty())
		dir = "C:\\Users\\sblo\\AppData\\Roaming\\MetaQuotes\\Terminal\\92DAB93DBAC329BD7B85E6ED8915F64F\\history\\Weltrade-Demo";
	return dir;
}

// -hstinfo [<dir>]: inventory MT4 terminal .hst history files (server-history
// layer phase P1). Pure file IO -- no System init needed, runs and exits.
static void HstInfoRun(const String& dir_arg) {
	String dir = ResolveHstDir(dir_arg);
	if (!DirectoryExists(dir)) {
		Cout() << "HSTINFO: directory not found: " << dir << "\n";
		return;
	}
	HstFile::Inventory(dir, GetOverlookFile("hst-inventory.txt"));
}

// -venues [<subcommand> ...]: headless broker-venue discovery (storage-v2 P1,
// mgr tasks 17/18). Pure file IO like -hstinfo -- runs before any System exists,
// so nothing below needs Deinit/ShutdownThreads teardown. Audit stream lands
// in tmp\venue-scan.txt beside import-report.txt / merge-report.txt precedents.
// Mutations ALSO append to tmp\venue-ops.txt: GUI-subsystem builds have no
// console (Cout vanishes -- known repo fact), so the files are the real
// interface for unattended runs.
static void VenueOpsLog(const String& line) {
	FileAppend fa(GetOverlookFile("venue-ops.txt"));
	if (!fa.IsOpen())
		return;
	// Single Put of a fully built string -- stream operator<< coverage for
	// String values on FileAppend was not verified in this fork, Put(void*,int)
	// is the proven channel (report writers use it everywhere).
	String full = "[" + VenueRegistry::FormatEpoch(VenueRegistry::NowEpoch()) + "] " + line + "\n";
	fa.Put(full.Begin(), full.GetCount());
}

static void VenueRegistryRun(const Vector<String>& tokens) {
	String op   = tokens.IsEmpty() ? String() : tokens[0];
	String arg1 = tokens.GetCount() > 1 ? tokens[1] : String();
	String rest;                       // trailing tokens joined (confirm name may hold spaces)
	for (int i = 2; i < tokens.GetCount(); i++) {
		if (i > 2)
			rest += " ";
		rest += tokens[i];
	}

	if (op.IsEmpty()) {
		// Plain scan: ranked table + registry footer (ScanAndReport embeds it).
		VenueRegistry::ScanAndReport(GetOverlookFile("venue-scan.txt"), true);
		return;
	}

	if (op == "list") {
		Cout() << VenueRegistry::RegistryDump();
		return;
	}

	String why;
	bool ok = false;
	String desc;
	if (op == "confirm") {
		ok = VenueRegistry::Confirm(arg1, String(), rest, why);
		desc = "confirm " + arg1 + (rest.IsEmpty() ? String() : " name=\"" + rest + "\"");
	} else if (op == "unconfirm") {
		ok = VenueRegistry::Unconfirm(arg1, why);
		desc = "unconfirm " + arg1;
	} else if (op == "setdefault") {
		ok = VenueRegistry::SetDefault(arg1, why);
		desc = "setdefault " + arg1;
	} else if (op == "unsetdefault") {
		ok = VenueRegistry::UnsetDefault(why);
		desc = "unsetdefault";
	} else {
		Cout() << "VENUESCAN: unknown subcommand '" << op << "' -- expected one of: list, confirm <HASH> [name], unconfirm <HASH>, setdefault <HASH>, unsetdefault\n";
		return;
	}

	// Named-reason output both ways: ok lines summarize state, refusals quote
	// the exact reason (no silent improvisation anywhere -- doc §10 D12).
	String result = ok ? ("VENUEOP " + desc + " ok") : ("VENUEOP " + desc + " REFUSED: " + why);
	Cout() << result << "\n";
	VenueOpsLog(result);
	if (ok)
		VenueOpsLog(VenueRegistry::RegistryDump());   // post-mutation state snapshot
}

// ============================================================================
// Storage-v2 P2 task #21: Codec A/B benchmark harness + default selection.
// Generates synthetic integer price series covering diverse market regimes
// (trending/ranging/volatile), encodes with both registered codecs, measures
// compression ratios and validates round-trip exactness. Outputs audit trail
// to bin\tmp\codec-ab.txt and prints summary recommending default codec.
// No System/MetaTrader dependency -- pure computational workload runnable
// head-right-away like venues/hstinfo above.
// ============================================================================
static void CodecbenchRun(const Vector<String>& tokens) {
	Cout() << "CODECBENCH: Starting A/B codec benchmark...\n";

	// Register both codecs via factory functions (idempotent; safe to call multiple times).
	ColumnCodec* bitmap_codec = CreateBitmapVarintCodec();
	ColumnCodec* huffman_codec = CreateHuffmanDeltaCodec();

	if (!bitmap_codec || !huffman_codec) {
		Cout() << "CODECBENCH ERROR: Failed to register codecs\n";
		return;
	}

	// TEMP(diag): `-codecbench dbg` runs a fixed micro-case with full byte-level
	// dumps -- pinpoints exactly where encode/decode diverge instead of guessing
	// from aggregate harness results. `-codecbench dbg trending` mirrors the
	// harness's exact TRENDING/block=100 case and reports first divergences.
	if (!tokens.IsEmpty() && tokens[0] == "dbg") {
		bool mirror_trending = tokens.GetCount() > 1 && tokens[1] == "trending";
		if (mirror_trending) {
			const int N = 100;
			Vector<int64> td(N);
			uint64 rs = 123456789ULL;
			int64 carry = 100000;
			for (int i = 0; i < N; i++) {
				rs = rs * 6364136223846793005ULL + 1442695040888963407ULL;
				carry += (rs % 10) - 3;
				td[i] = carry;
			}
			CodecBlob enc;
			bool eok = bitmap_codec->EncodeBlock(td.Begin(), N, enc);
			Cout() << "DBG-T encode ok=" << (eok ? 1 : 0) << " blob=" << enc.Size() << "\n";
			// Byte-indexed dump: reveals header/anchor/bitmap/payload boundaries.
			Cout() << "DBG-T bytes:";
			for (unsigned i = 0; i < enc.Size(); i++)
				Cout() << " [" << i << "]=" << IntStr((int)enc.At(i));
			Cout() << "\n";
			// Expected structure ground truth computed independently:
			int expect_changed = 0;
			for (int i = 1; i < N; i++)
				if (td[i] != td[i - 1]) expect_changed++;
			int expect_bitmap_bytes = (N + 7) / 8;
			Cout() << "DBG-T expect: changed_rows=" << expect_changed
			       << " bitmap_bytes=" << expect_bitmap_bytes
			       << " anchor_zigzag=" << IntStr((int)((uint64)td[0] * 2)) << "(approx)\n";
			Vector<int64> dec(N);
			bool dok = bitmap_codec->DecodeBlock(enc, &dec[0]);
			Cout() << "DBG-T decode ok=" << (dok ? 1 : 0) << "\n";
			int shown = 0;
			for (int i = 0; i < N && shown < 10; i++) {
				if (dec[i] != td[i]) {
					Cout() << "DBG-T row " << i << ": in=" << td[i] << " out=" << dec[i] << "\n";
					shown++;
				}
			}
			if (shown == 0)
				Cout() << "DBG-T: ALL MATCH\n";
			return;
		}
		int64 series[8] = { 10, 12, 12, 7, -5, 0, 100000, -100000 };
		CodecBlob enc;
		bool eok = bitmap_codec->EncodeBlock(series, 8, enc);
		Cout() << "DBG encode ok=" << (eok ? 1 : 0) << " blob_size=" << enc.Size() << "\nDBG blob bytes:";
		for (unsigned i = 0; i < enc.Size(); i++)
			Cout() << " " << IntStr((int)enc.At(i));   // decimal -- Format("%02X") hits the known Value-ambiguity trap
		Cout() << "\n";
		int64 out[8] = { 0 };
		bool dok = bitmap_codec->DecodeBlock(enc, out);
		Cout() << "DBG decode ok=" << (dok ? 1 : 0) << "\n";
		for (int i = 0; i < 8; i++)
			Cout() << "DBG row " << i << ": in=" << series[i] << " out=" << out[i]
			       << (series[i] == out[i] ? " MATCH" : " MISMATCH") << "\n";
		return;
	}
	
	// Open audit output file in tmp directory relative to exe location.
	String audit_path = GetOverlookFile("codec-ab.txt");
	FileOut audit(audit_path);
	if (!audit.IsOpen()) {
		Cout() << "CODECBENCH WARNING: Cannot open audit file " << audit_path << "\n";
	} else {
		// Simple timestamp for audit header (no Time::Now in this fork).
		SYSTEMTIME st;
		GetLocalTime(&st);
		char ts[64];
		wsprintfA(ts, "%04d-%02d-%02d %02d:%02d:%02d", 
		          st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
		audit << "# CODECBENCH storage-v2 P2 task#21 (" << String(ts) << ")\n";
		audit << "# Testing codecs: " << bitmap_codec->Name() << " vs " << huffman_codec->Name() << "\n\n";
	}
	
	// Generate synthetic test data covering multiple market regimes.
	struct BenchResult : Moveable<BenchResult> {  // REQUIRED: This U++ fork needs Moveable<> on all Vector<T> element types
		String codec_name;
		int    block_size;
		int    original_bytes;
		int    compressed_bytes;
		double ratio;
		bool   roundtrip_ok;
		uint64 encode_ticks;
		uint64 decode_ticks;
	};
	
	Vector<BenchResult> results;
	
	const int BLOCK_SIZES[] = { 100, 1000, 10000 };
	const int NUM_BLOCK_SIZES = 3;
	
	uint64 rng_state = 123456789ULL;
	auto next_rand = [&]() -> uint64 {
		rng_state = rng_state * 6364136223846793005ULL + 1442695040888963407ULL;
		return rng_state;
	};
	
	for (int bs_idx = 0; bs_idx < NUM_BLOCK_SIZES; bs_idx++) {
		int block_size = BLOCK_SIZES[bs_idx];
		Cout() << "\n--- Block size: " << block_size << " rows ---\n";
		
		enum RegimeType { TRENDING, RANGING, VOLATILE };
		const char* regime_names[] = { "TRENDING", "RANGING", "VOLATILE" };
		
		for (int regime = 0; regime < 3; regime++) {
			Vector<int64> test_data(block_size);
			int64 base_price = 100000;  // EURUSD-like scale
			
			switch (regime) {
				case TRENDING: {
					int64 carry = base_price;
					for (int i = 0; i < block_size; i++) {
						carry += (next_rand() % 10) - 3;
						test_data[i] = carry;
					}
					break;
				}
				case RANGING: {
					int64 center = base_price;
					int64 amplitude = 50;
					for (int i = 0; i < block_size; i++) {
						test_data[i] = center + ((next_rand() % (amplitude * 2)) - amplitude);
					}
					break;
				}
				case VOLATILE: {
					int64 carry = base_price;
					for (int i = 0; i < block_size; i++) {
						if (next_rand() % 100 < 5) {
							carry += ((next_rand() % 2000) - 1000);
						} else {
							carry += ((next_rand() % 20) - 10);
						}
						test_data[i] = carry;
					}
					break;
				}
			}
			
			struct CodecBench {
				ColumnCodec* codec;
				BenchResult result;
			};
			
			CodecBench benches[] = {
				{ bitmap_codec, BenchResult() },
				{ huffman_codec, BenchResult() }
			};
			
			for (auto& bench : benches) {
				bench.result.codec_name = bench.codec->Name();
				bench.result.block_size = block_size;
				bench.result.original_bytes = block_size * sizeof(int64);
				
				uint64 t0 = GetTickCount();
				CodecBlob encoded;
				bool enc_ok = bench.codec->EncodeBlock(test_data.Begin(), block_size, encoded);
				uint64 t1 = GetTickCount();
				
				if (!enc_ok) {
					Cout() << "  " << bench.result.codec_name << ": ENCODE FAILED\n";
					continue;
				}
				
				bench.result.compressed_bytes = encoded.Size();
				bench.result.ratio = (double)encoded.Size() / bench.result.original_bytes;
				bench.result.encode_ticks = t1 - t0;
				
				Vector<int64> decoded(block_size);
				uint64 t2 = GetTickCount();
				bool dec_ok = bench.codec->DecodeBlock(encoded, &decoded[0]);
				uint64 t3 = GetTickCount();
				
				bench.result.decode_ticks = t3 - t2;
				
				bench.result.roundtrip_ok = dec_ok;
				if (dec_ok) {
					for (int i = 0; i < block_size; i++) {
						if (decoded[i] != test_data[i]) {
							bench.result.roundtrip_ok = false;
							Cout() << "  " << bench.result.codec_name << ": ROUNDTRIP MISMATCH at row " << i << "\n";
							break;
						}
					}
				} else {
					Cout() << "  " << bench.result.codec_name << ": DECODE FAILED\n";
				}
				
				String line = "\t" + bench.result.codec_name + 
				              " block=" + IntStr(block_size) +
				              " orig=" + IntStr(bench.result.original_bytes) +
				              " comp=" + IntStr(bench.result.compressed_bytes) +
				              " ratio=" + Format("%.3f", bench.result.ratio) +
				              " enc+dec_ms=" + IntStr((bench.result.encode_ticks + bench.result.decode_ticks) / 1000) +
				              " rt=" + String(bench.result.roundtrip_ok ? "OK" : "FAIL") + "\n";
				Cout() << line;
				if (audit.IsOpen()) audit << line;
				
				results.Add(bench.result);
			}
			
			Cout() << "Regime: " << regime_names[regime] << "\n";
			if (audit.IsOpen()) {
				audit << "\n## Regime: " << regime_names[regime] << "\n";
			}
		}
	}
	
	// Aggregate and select default based on average ratio (tiebreak by speed).
	double bitmap_avg_ratio = 0, huffman_avg_ratio = 0;
	int bitmap_count = 0, huffman_count = 0;
	uint64 bitmap_total_time = 0, huffman_total_time = 0;
	
	for (const auto& r : results) {
		if (r.codec_name == bitmap_codec->Name()) {
			bitmap_avg_ratio += r.ratio;
			bitmap_total_time += r.encode_ticks + r.decode_ticks;
			bitmap_count++;
		} else if (r.codec_name == huffman_codec->Name()) {
			huffman_avg_ratio += r.ratio;
			huffman_total_time += r.encode_ticks + r.decode_ticks;
			huffman_count++;
		}
	}
	
	if (bitmap_count > 0) bitmap_avg_ratio /= bitmap_count;
	if (huffman_count > 0) huffman_avg_ratio /= huffman_count;
	
	String recommended_codec;
	double avg_time_bitmap = bitmap_count > 0 ? (double)bitmap_total_time / bitmap_count / 1000.0 : 0;
	double avg_time_huffman = huffman_count > 0 ? (double)huffman_total_time / huffman_count / 1000.0 : 0;
	
	if (fabs(bitmap_avg_ratio - huffman_avg_ratio) < 0.05) {
		recommended_codec = (avg_time_bitmap <= avg_time_huffman) 
		                    ? bitmap_codec->Name() : huffman_codec->Name();
	} else {
		recommended_codec = (bitmap_avg_ratio <= huffman_avg_ratio) 
		                    ? bitmap_codec->Name() : huffman_codec->Name();
	}
	
	String summary = "\n# RECOMMENDATION: " + recommended_codec + "\n";
	summary += "#   Average ratio: bitmapvarint=" + Format("%.3f", bitmap_avg_ratio) + "  huffmandelta=" + Format("%.3f", huffman_avg_ratio) + "\n";
	summary += "#   Avg enc+dec time: bitmapvarint=" + Format("%.2f", avg_time_bitmap) + "ms  huffmandelta=" + Format("%.2f", avg_time_huffman) + "ms\n";
	
	Cout() << summary;
	if (audit.IsOpen()) {
		audit << summary;
		audit.Close();
		Cout() << "Audit written to: " << audit_path << "\n";
	}
	
	Cout() << "\nCODECBENCH: Complete. Recommended default codec: " << recommended_codec << "\n";
}

// ============================================================================
// Storage-v2 P4 task #25/-l1bench -- headless L1 converted-window cache verification.
// Pure computational workload (no System/MetaTrader/file-backed storage): builds a
// synthetic quantized corpus, encodes it through the default codec into an
// in-memory L0 stand-in served via the L1BlockFetcher seam, then exercises the
// full tier policy end-to-end:
//   A) iterator-shape forward walk (replay access shape) with exact ground-truth
//      comparison per block,
//   A2) trailing re-read pass -- every block must now be a HIT with no new fetches,
//   B) live-EA last-N pinning: pin the newest blocks, enforce a forced-small budget,
//      pinned entries must survive while unpinned LRU victims are reclaimed,
//   C) unpin + re-enforce: budget ceiling reached with nothing pinned left,
//   plus a named-refusal check (unknown key => Acquire false, nothing stored).
// Audit trail to bin\tmp\l1-bench.txt (import-report style, never chat-only).
static void L1BenchRun(const Vector<String>& tokens) {
	Cout() << "L1BENCH: Starting L1 window-cache verification...\n";

	int nblocks = 8;                       // default corpus size; token[0] may override
	if (!tokens.IsEmpty())
		nblocks = ScanInt(tokens[0]);
	if (nblocks <= 0)
		nblocks = 8;

	ColumnCodec* codec = CreateBitmapVarintCodec();   // factory auto-registers into CodecRegistry
	if (!codec) {
		Cout() << "L1BENCH ERROR: Failed to register bitmapvarint codec\n";
		return;
	}

	const int BLOCK_ROWS = 1024;           // logical block granularity under test
	const int SYM = 1, TF = 1, COL = 0;    // synthetic identity for the corpus

	// Synthetic EURUSD-like quantized series (LCG random walk x100000 domain,
	// same generator family as the -codecbench TRENDING regime).
	Vector<int64> series;
	series.SetCount(nblocks * BLOCK_ROWS);
	uint64 rs = 987654321ULL;
	int64 carry = 100000;
	for (int i = 0; i < series.GetCount(); i++) {
		rs = rs * 6364136223846793005ULL + 1442695040888963407ULL;
		carry += (rs % 10) - 3;
		series[i] = carry;
	}

	// Encode every block through the persisted framing => in-memory "L0".
	struct BlobSlot : Moveable<BlobSlot> { // Moveable<> REQUIRED for Vector elements in this fork
		L1Key key;
		CodecBlob blob;
	};
	Vector<BlobSlot> l0;
	int64 encoded_total = 0;
	bool encode_ok = true;
	for (int b = 0; b < nblocks && encode_ok; b++) {
		Vector<int64> blk;
		blk.SetCount(BLOCK_ROWS);
		for (int r = 0; r < BLOCK_ROWS; r++)
			blk[r] = series[b * BLOCK_ROWS + r];
		CodecBlob blob;
		if (!codec->EncodeBlock(blk.Begin(), BLOCK_ROWS, blob)) {
			Cout() << "L1BENCH ERROR: encode failed at block " << b << "\n";
			encode_ok = false;
			break;
		}
		BlobSlot slot;
		slot.key = L1Key(SYM, TF, COL, b);
		slot.blob = blob;
		l0.Add(slot);
		encoded_total += (int64)blob.Size();
	}
	if (!encode_ok)
		return;

	// Fetcher serving the corpus through the SAME seam the future file-backed
	// ZOCOD reader will use (P3 tasks #23/#24) -- proves store/policy behavior
	// independent of disk-side work that does not exist yet.
	struct CorpusFetcher : L1BlockFetcher {
		const Vector<BlobSlot>* corpus;
		CorpusFetcher(const Vector<BlobSlot>* c) : corpus(c) {}
		bool Fetch(const L1Key& key, CodecBlob& out_blob) override {
			for (int i = 0; i < corpus->GetCount(); i++)
				if ((*corpus)[i].key == key) {
					out_blob = (*corpus)[i].blob;
					return true;
				}
			return false;                   // unknown key: named refusal, never guess-fill
		}
	};
	CorpusFetcher fetcher(&l0);
	L1WindowCache& l1 = L1WindowCache::Get();
	l1.SetFetcher(&fetcher);
	l1.Clear();

	int checks = 0, fails = 0;

	// ---- Phase A: iterator-shape forward walk (monotonic replay march) ----
	for (int b = 0; b < nblocks; b++) {
		L1Key key(SYM, TF, COL, b);
		Vector<int64> rows;
		checks++;
		if (!l1.Acquire(key, rows) || rows.GetCount() != BLOCK_ROWS) {
			Cout() << "L1BENCH FAIL: phase-A acquire block " << b << " refused\n";
			fails++;
			continue;
		}
		int bad = -1;
		for (int r = 0; r < BLOCK_ROWS; r++)
			if (rows[r] != series[b * BLOCK_ROWS + r]) { bad = r; break; }
		if (bad >= 0) {
			Cout() << "L1BENCH FAIL: phase-A block " << b << " row " << bad << " mismatch\n";
			fails++;
		}
	}
	int64 fetches_a = l1.Fetches();

	// ---- Phase A2: trailing re-read (every block must hit, zero new fetches) ----
	for (int b = 0; b < nblocks; b++) {
		L1Key key(SYM, TF, COL, b);
		Vector<int64> rows;
		checks++;
		if (!l1.Acquire(key, rows)) {
			Cout() << "L1BENCH FAIL: phase-A2 miss on resident block " << b << "\n";
			fails++;
		}
	}
	if (l1.Fetches() != fetches_a) {
		Cout() << "L1BENCH FAIL: phase-A2 refetched (" << IntStr64(l1.Fetches() - fetches_a) << " new)\n";
		fails++;
	}

	// ---- Named-refusal check: unknown key must be refused, store untouched ----
	{
		L1Key bogus(SYM, TF, COL, 9999);
		Vector<int64> rows;
		checks++;
		if (l1.Acquire(bogus, rows)) {
			Cout() << "L1BENCH FAIL: bogus key was accepted\n";
			fails++;
		}
	}

	// ---- Phase B: live-EA last-N pinning under forced eviction pressure ----
	int64 total_bytes = l1.ResidentBytes();
	L1Key pin_newest(SYM, TF, COL, nblocks - 1);
	L1Key pin_second(SYM, TF, COL, nblocks - 2);
	l1.Pin(pin_newest);
	l1.Pin(pin_second);
	int64 budget = total_bytes / 2;        // force reclaiming roughly half the corpus
	l1.Enforce(budget);
	int64 after_b = l1.ResidentBytes();
	checks++;
	if (!l1.Find(pin_newest) || !l1.Find(pin_second)) {
		Cout() << "L1BENCH FAIL: pinned entry evicted by sweep\n";
		fails++;
	}
	// With equal-size windows and only 2 pins, the sweep should reach the budget
	// exactly unless pins alone exceed it -- tolerate one window of overshoot.
	if (after_b > budget + BLOCK_ROWS * sizeof(int64)) {
		Cout() << "L1BENCH FAIL: budget not enforced (resident=" << IntStr64(after_b)
		       << " budget=" << IntStr64(budget) << ")\n";
		fails++;
	}
	// Pinned windows stay readable WITHOUT any fetch activity.
	{
		int64 f_before = l1.Fetches();
		Vector<int64> rows;
		checks++;
		if (!l1.Acquire(pin_newest, rows) || l1.Fetches() != f_before) {
			Cout() << "L1BENCH FAIL: pinned acquire caused refetch\n";
			fails++;
		}
	}

	// ---- Phase C: unpin everything; final enforcement reaches the ceiling ----
	l1.Unpin(pin_newest);
	l1.Unpin(pin_second);
	l1.Enforce(budget);
	checks++;
	if (l1.ResidentBytes() > budget) {
		Cout() << "L1BENCH FAIL: post-unpin sweep left resident=" << IntStr64(l1.ResidentBytes())
		       << " > budget=" << IntStr64(budget) << "\n";
		fails++;
	}

	// ---- Audit file + summary verdict ----
	String audit_path = GetOverlookFile("l1-bench.txt");
	FileOut audit(audit_path);
	SYSTEMTIME st;
	GetLocalTime(&st);
	char ts[64];
	wsprintfA(ts, "%04d-%02d-%02d %02d:%02d:%02d",
	          st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
	if (audit.IsOpen()) {
		int64 raw_bytes = (int64)series.GetCount() * sizeof(int64);
		audit << "# L1BENCH storage-v2 P4 (" << String(ts) << ")\n";
		audit << "# corpus blocks=" << IntStr(nblocks) << " rows/block=" << IntStr(BLOCK_ROWS)
		      << " codec=" << codec->Name() << "\n";
		audit << "# raw_int64_bytes=" << IntStr64(raw_bytes)
		      << " encoded_bytes=" << IntStr64(encoded_total) << "\n";
		audit << "# " << l1.DescribeStats() << "\n";
		audit << "# checks=" << IntStr(checks) << " fails=" << IntStr(fails) << "\n";
		audit.Close();
		Cout() << "Audit written to: " << audit_path << "\n";
	}

	Cout() << "L1BENCH: " << l1.DescribeStats() << "\n";
	Cout() << "L1BENCH: checks=" << IntStr(checks) << " fails=" << IntStr(fails)
	       << " -> " << (fails == 0 ? "PASS" : "FAIL") << "\n";
}

// ============================================================================
// Shared engine API (2026-12-24 extraction from src/Overlook/main.cpp).
// ============================================================================

void ScanBatchArgs(const Vector<String>& args, BatchArgs& ba) {
	// The pair-based scanner below only inspects args at even walk positions,
	// so a lone invocation (`Overlook.exe -import`, GetCount()==1) never ran
	// its body and the flag was silently ignored -- the process then booted as
	// full GUI (calendar history crawl + askbid polling) instead of importing.
	// Recognize the bare boolean flag here regardless of position parity.
	for(int i = 0; i < args.GetCount(); i++) {
		if (args[i] == "-import")
			Config::import_data = true;
		if (args[i] == "-hstinfo")
			ba.hstinfo = true;
		if (args[i] == "-merge")
			ba.mergemode = true;
		if (args[i] == "-venues") {
			ba.venuesmode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				ba.venues_tokens.Add(args[j]);
		}
		if (args[i] == "-codecbench") {
			ba.codecbenchemode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				ba.codec_bench_tokens.Add(args[j]);
		}
		if (args[i] == "-l1bench") {
			ba.l1benchemode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				ba.l1_bench_tokens.Add(args[j]);
		}
		if (args[i] == "-v2rt") {
			ba.v2rtmode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				ba.v2rt_tokens.Add(args[j]);
		}
		if (args[i] == "-v2audit") {
			ba.v2auditmode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				ba.v2audit_tokens.Add(args[j]);
		}
		if (args[i] == "-l1wire") {
			ba.l1wiremode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				ba.l1wire_tokens.Add(args[j]);
		}
		if (args[i] == "-subm1bench") {
			ba.subm1benchmode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				ba.subm1bench_tokens.Add(args[j]);
		}
		// -s1rec tokens: mode word + operands ("replay path" / "synth secs"),
		// collected greedily -- this is the one CLI whose tokens are positional.
		if (args[i] == "-s1rec") {
			ba.s1recmode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				ba.s1rec_tokens.Add(args[j]);
		}
		if (args[i] == "-s1derive") {
			ba.s1derivemode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				ba.s1derive_tokens.Add(args[j]);
		}
		if (args[i] == "-seedsubm1") {
			ba.seedsubm1mode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				ba.seedsubm1_tokens.Add(args[j]);
		}
		if (args[i] == "-ondemand") {
			ba.ondemandmode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				ba.ondemand_tokens.Add(args[j]);
		}
		if (args[i] == "-winpolicy") {
			ba.winpolicymode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				ba.winpolicy_tokens.Add(args[j]);
		}
		if (args[i] == "-scratchbench") {
			ba.scratchbenchmode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				ba.scratchbench_tokens.Add(args[j]);
		}
		if (args[i] == "-indcache") {
			ba.indcachemode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				ba.indcache_tokens.Add(args[j]);
		}
		if (args[i] == "-orderroute") {
			ba.orderroutemode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				ba.orderroute_tokens.Add(args[j]);
		}
		if (args[i] == "-viewbound") {
			ba.viewboundmode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				ba.viewbound_tokens.Add(args[j]);
		}
		if (args[i] == "-mergereceipt") {
			ba.mergereceiptmode = true;
			for (int j = i + 1; j < args.GetCount() && args[j][0] != '-'; j++)
				ba.mergereceipt_tokens.Add(args[j]);
		}
	}
	for(int i = 1; i < args.GetCount(); i+=2) {
		const String& s = args[i-1];
		if (s == "-addr") {
			Config::arg_addr = args[i];
		}
		else if (s == "-dlsymbol") {
			ba.dl_symbols = args[i];
		}
		else if (s == "-port") {
			Config::arg_port = ScanInt(args[i]);
		}
		else if (s == "-internetdata") {
			Config::use_internet_m1_data = ScanInt(args[i]);
		}
		else if (s == "-waitmt4") {
			Config::wait_mt4 = ScanInt(args[i]);
		}
		else if (s == "-import") {
			Config::import_data = true;
			i--; // -import doesn't take a value
		}
		else if (s == "-diag") {
			ba.diag_spec = args[i];
		}
		else if (s == "-hstinfo") {
			ba.hst_dir = args[i];
			ba.hstinfo = true;
		}
		else if (s == "-merge") {
			// Optional directory value; a following flag token (or end of
			// command line) leaves resolution to the ini/default chain.
			if (i < args.GetCount() && !args[i].IsEmpty() && args[i][0] != '-') {
				ba.merge_dir = args[i];
				i++;
			}
			ba.mergemode = true;
		}
		else if (s == "-mergesym") {
			ba.merge_sym = ScanInt(args[i]);
			i++;
		}
		else if (s == "-extremumtest") {
			ba.extremumtest = true;
		}
	}
}

bool RunHeadlessModes(const BatchArgs& ba) {
	// Storage-v2 P1: venue discovery is pure file IO -- head-right-away slot,
	// never reaches a System, nothing to tear down.
	if (ba.extremumtest) {
		TestExtremumCache();
		return true;
	}
	if (ba.venuesmode) {
		VenueRegistryRun(ba.venues_tokens);
		return true;
	}
	if (ba.codecbenchemode) {
		CodecbenchRun(ba.codec_bench_tokens);
		return true;
	}
	if (ba.l1benchemode) {
		L1BenchRun(ba.l1_bench_tokens);
		return true;
	}
	if (ba.v2rtmode) {
		V2RoundTripRun(ba.v2rt_tokens);
		return true;
	}
	if (ba.v2auditmode) {
		V2AuditRun(ba.v2audit_tokens);
		return true;
	}
	if (ba.l1wiremode) {
		V2WireRun(ba.l1wire_tokens);
		return true;
	}
	if (ba.subm1benchmode) {
		SubM1BenchRun(ba.subm1bench_tokens);
		return true;
	}
	if (ba.s1recmode) {
		S1RecorderRun(ba.s1rec_tokens);
		return true;
	}
	if (ba.s1derivemode) {
		S1DeriveRun(ba.s1derive_tokens);
		return true;
	}
	if (ba.winpolicymode) {
		WinPolicyRun(ba.winpolicy_tokens);
		return true;
	}
	if (ba.scratchbenchmode) {
		ScratchBenchRun(ba.scratchbench_tokens);
		return true;
	}
	if (ba.indcachemode) {
		IndCacheRun(ba.indcache_tokens);
		return true;
	}
	if (ba.orderroutemode) {
		OrderRouteRun(ba.orderroute_tokens);
		return true;
	}
	if (ba.viewboundmode) {
		ViewBoundRun(ba.viewbound_tokens);
		return true;
	}
	if (ba.mergereceiptmode) {
		MergeReceiptRun(ba.mergereceipt_tokens);
		return true;
	}
	// Phase P1: .hst inventory needs no System/MT4 -- run it head-right-away.
	if (ba.hstinfo) {
		HstInfoRun(ba.hst_dir);
		return true;
	}
	return false;
}

void DisableCachingForBatch(const BatchArgs& ba) {
	// Runtime memory streaming: every batch/CLI mode keeps today's unlimited-
	// residency behavior byte-identical -- the import pipeline already streams
	// by design, and -diag/-merge/download-only runs must not evict underfoot.
	if (Config::import_data || ba.mergemode || !ba.diag_spec.IsEmpty() || Config::use_internet_m1_data
	    || ba.seedsubm1mode || ba.ondemandmode)
		CacheBudget::Get().SetEnabled(false);
}

String BootAndRunPhases(bool run_phases, const BatchArgs& ba) {
	if (Config::wait_mt4) {
		MetaTrader& mt = GetMetaTrader();
		while (true) {
			try {
				if (!mt.Init(Config::arg_addr, Config::arg_port))
					break;
			}
			catch (...) {
				Sleep(1000);
			}
		}
	}

	try {
		GetSystem().Init();
	}
	catch (::Overlook::UserExc e) {
		return String(e);
	}
	catch (Exc e) {
		return String(e);
	}
	catch (...) {
		return "Unknown error";
	}

	if (!run_phases)
		return "";

	try {
		if (Config::import_data) {
			// -internetdata 1 refreshes data/<SYMBOL>/*.zip from histdata.com
			// before the import consumes them (resume-safe: existing zips skip).
			if (Config::use_internet_m1_data) {
				HistDataDownloader dl;
				dl.SetFilter(ba.dl_symbols);
				dl.DownloadAll();
			}
			HistoricalDataImport hdi;
			hdi.Import();
			// Explicit subsystem shutdown, same as the old main-thread batch
			// path: returning without Deinit leaves System's job threads
			// running and the process hangs in at-exit thread joins.
			GetSystem().Deinit();
			Thread::ShutdownThreads();
			// Forced exit instead of `return`: the post-main teardown zone
			// stalls indefinitely at full scale while every byte is already
			// persisted (2026-12-21 exit-hang debugging; root cause stays
			// open). Letting the OS reclaim the process skips teardown this
			// batch run does not need.
#ifdef PLATFORM_WIN32
			ExitProcess(0);
#endif
		}
		if (ba.mergemode) {
			// Phase P3: overlay MT4 terminal .hst M1 history onto the imported
			// caches (histdata > server > staircase precedence, prov restamped,
			// touched aggregate TFs rebuilt with AGG_MIXED reclassification).
			// Completion signal is MERGE FINISH in tmp\merge-report.txt.
			HistoricalDataImport hdi;
			hdi.MergeServerHistory(ResolveHstDir(ba.merge_dir), ba.merge_sym);
			GetSystem().Deinit();
			Thread::ShutdownThreads();
		}
		else if (Config::use_internet_m1_data) {
			// Download-only mode: -internetdata 1 without -import just fetches
			// zips.
			HistDataDownloader dl;
			dl.SetFilter(ba.dl_symbols);
			dl.DownloadAll();
			GetSystem().Deinit();
			Thread::ShutdownThreads();
		}
	}
	catch (::Overlook::UserExc e) {
		return String(e);
	}
	catch (Exc e) {
		return String(e);
	}
	catch (...) {
		return "Unknown error";
	}
	return "";
}

// ----------------------------------------------------------------------------
// Symbol/timeframe resolution shared by the dump verbs (same acceptance rules
// as ChartDiagRun: broker symbol or numeric id; period name like M5/H1 or id).
// ----------------------------------------------------------------------------
bool ResolveSymTf(const String& sym_s, const String& tf_s, int& sym, int& tf) {
	::Overlook::System& sys = GetSystem();
	sym = -1;
	tf = -1;
	if (!DiagIsInt(sym_s, sym) || sym < 0 || sym >= sys.GetSymbolCount()) {
		sym = -1;
		String want = DiagUpper(sym_s);
		for (int i = 0; i < sys.GetSymbolCount(); i++) {
			if (DiagUpper(sys.GetSymbol(i)) == want) {
				sym = i;
				break;
			}
		}
	}
	if (!DiagIsInt(tf_s, tf) || tf < 0 || tf >= sys.GetPeriodCount()) {
		tf = -1;
		String want = DiagUpper(tf_s);
		for (int t = 0; t < sys.GetPeriodCount(); t++) {
			if (DiagUpper(sys.GetPeriodString(t)) == want) {
				tf = t;
				break;
			}
		}
	}
	return sym >= 0 && tf >= 0;
}

// One-time lazy System boot for the self-booting verbs (dump/stats). Mirrors
// StartOverlook's minimal pre-init needs; caller owns SetIniFile beforehand.
static bool BE_sys_up = false;
static String BE_EnsureSystem(String& err) {
	if (BE_sys_up)
		return "";
	try {
		GetSystem().Init();
	}
	catch (::Overlook::UserExc e) { err = String(e); return err; }
	catch (Exc e)                { err = String(e); return err; }
	catch (...)                  { err = "Unknown error"; return err; }
	BE_sys_up = true;
	return "";
}

// Thin-row test identical to GraphCtrl's GraphThinRow: vol-slot<=0 AND low==0
// AND high==0 marks an EMPTY row (never a real candle).
static bool BEDumpThin(::Overlook::Core* top, int j) {
	return top->GetBufferValue(3, j) <= 0.0 && top->GetBufferValue(1, j) == 0.0
	    && top->GetBufferValue(2, j) == 0.0;
}

int DumpRun(const Vector<String>& tokens, int64 from_t, int64 to_t, int last_n, const String& cols) {
	if (tokens.GetCount() < 2) {
		Cout() << "DUMP usage: dump SYM TF [--from EPOCH] [--to EPOCH] [--last N] [--cols t,o,h,l,c,v]\n";
		return 1;
	}
	String err;
	if (!BE_EnsureSystem(err).IsEmpty()) {
		Cout() << "DUMP FAIL: System init: " << err << "\n";
		return 1;
	}
	int sym = -1, tf = -1;
	if (!ResolveSymTf(tokens[0], tokens[1], sym, tf)) {
		Cout() << "DUMP FAIL: unresolved sym='" << tokens[0] << "' tf='" << tokens[1] << "'\n";
		return 1;
	}
	// Same core chain the GUI charts build, but Process(ci,false,false) shape:
	// caches loaded and NEVER re-stored (read-only verb must not touch stores).
	::Overlook::Core* top = GetSystem().CreateSingle(0, sym, tf, false);
	if (!top) {
		Cout() << "DUMP FAIL: CreateSingle returned null\n";
		return 1;
	}

	// Column selection (default all, chart order semantics preserved).
	String colspec = cols.IsEmpty() ? String("t,o,h,l,c,v") : cols;
	bool want_t = false, want_o = false, want_h = false, want_l = false, want_c = false, want_v = false;
	Vector<String> names = Split(colspec, ',');
	for (int i = 0; i < names.GetCount(); i++) {
		String n = DiagUpper(names[i]);
		if      (n == "T") want_t = true;
		else if (n == "O") want_o = true;
		else if (n == "H") want_h = true;
		else if (n == "L") want_l = true;
		else if (n == "C") want_c = true;
		else if (n == "V") want_v = true;
		else { Cout() << "DUMP FAIL: unknown column '" << names[i] << "' (want any of t,o,h,l,c,v)\n"; return 1; }
	}
	if (!want_t && !want_o && !want_h && !want_l && !want_c && !want_v) {
		Cout() << "DUMP FAIL: empty column selection\n";
		return 1;
	}

	int n = top->GetBuffer(4).GetCount();   // time column defines rows
	// Gather matching row indexes first so --last can slice from the tail.
	Vector<int> picked;
	for (int j = 0; j < n; j++) {
		int64 t = (int64)top->GetBufferValue(4, j);
		if (from_t != 0 && t < from_t) continue;
		if (to_t != 0 && t > to_t) continue;
		picked.Add(j);
	}
	if (last_n > 0 && picked.GetCount() > last_n)
		picked.Remove(0, picked.GetCount() - last_n);

	Cout() << "# dump sym=" << tokens[0] << "(" << sym << ") tf=" << tokens[1] << "(" << tf << ")"
	       << " rows=" << picked.GetCount() << " of " << n << "\n";
	Cout() << "# utc                epoch        o h l c v\n";
	for (int k = 0; k < picked.GetCount(); k++) {
		int j = picked[k];
		double v0 = top->GetBufferValue(0, j);
		double v1 = top->GetBufferValue(1, j);
		double v2 = top->GetBufferValue(2, j);
		double v3 = top->GetBufferValue(3, j);
		int64 t = (int64)top->GetBufferValue(4, j);
		// Close = next non-thin row's open (GraphCtrl convention: MT4-style
		// continuous line, bridged across empty seconds), fallback own open.
		double close = v0;
		if (want_c) {
			int cp = j + 1;
			while (cp < n && BEDumpThin(top, cp)) cp++;
			if (cp < n) close = top->GetBufferValue(0, cp);
		}
		if (want_t || want_o || want_h || want_l || want_c || want_v) {
			Cout() << VenueRegistry::FormatEpoch(t) << " " << IntStr64(t);
			if (want_o) Cout() << " " << Format("%.5f", v0);
			if (want_h) Cout() << " " << Format("%.5f", v2);
			if (want_l) Cout() << " " << Format("%.5f", v1);
			if (want_c) Cout() << " " << Format("%.5f", close);
			if (want_v) Cout() << " " << Format("%.0f", v3);
			Cout() << "\n";
		}
	}
	return 0;
}

int CensusRun(const Vector<String>& tokens) {
	if (tokens.GetCount() < 2) {
		Cout() << "STATS usage: stats SYM TF\n";
		return 1;
	}
	String err;
	if (!BE_EnsureSystem(err).IsEmpty()) {
		Cout() << "STATS FAIL: System init: " << err << "\n";
		return 1;
	}
	int sym = -1, tf = -1;
	if (!ResolveSymTf(tokens[0], tokens[1], sym, tf)) {
		Cout() << "STATS FAIL: unresolved sym='" << tokens[0] << "' tf='" << tokens[1] << "'\n";
		return 1;
	}
	::Overlook::Core* top = GetSystem().CreateSingle(0, sym, tf, false);
	if (!top) {
		Cout() << "STATS FAIL: CreateSingle returned null\n";
		return 1;
	}

	// Full-buffer occupancy + candle-shape census (the S1 sparse-render block
	// migrated verbatim from ChartDiagRun): thin proxy identical to
	// GraphThinRow -- vol-slot<=0 AND low==0 AND high==0. Reports occupied/thin
	// counts, empty-run length histogram, and how often occupied candles are
	// flat-topped (high==open) vs wicky, so claims get numbers.
	int nn = top->GetBuffer(4).GetCount();   // time column defines rows
	int occ = 0, thin = 0;
	int max_run = 0, run_at = -1, cur_run = 0;
	int h1=0, h2=0, h3=0, h4=0, h5=0, hbig=0;  // gap-length buckets 1,2,3,5,10,>=60ish
	int flat_top = 0, hi_gt_open = 0, lo_lt_open = 0, wdy_low = 0;
	double sum_dlo = 0, sum_dhi = 0;
	for (int j = 0; j < nn; j++) {
		double v0 = top->GetBufferValue(0, j);
		double v1 = top->GetBufferValue(1, j);
		double v2 = top->GetBufferValue(2, j);
		double v3 = top->GetBufferValue(3, j);
		bool t = (v3 <= 0.0 && v1 == 0.0 && v2 == 0.0);
		if (t) {
			thin++;
			cur_run++;
			if (cur_run > max_run) { max_run = cur_run; run_at = j - cur_run + 1; }
		}
		else {
			occ++;
			if (cur_run == 1) h1++;
			else if (cur_run == 2) h2++;
			else if (cur_run == 3) h3++;
			else if (cur_run < 60 && cur_run >= 4) h4++;
			else if (cur_run < 60) h5++;
			else hbig++;
			cur_run = 0;
			if (v2 == v0) flat_top++;
			if (v2 > v0)  hi_gt_open++;
			if (v1 < v0)  lo_lt_open++;
			double dlo = v0 - v1, dhi = v2 - v0;
			if (dlo > 0 && dhi <= 0) wdy_low++;   // one-sided downward excursion
			sum_dlo += dlo; sum_dhi += dhi;
		}
	}
	Cout() << "# census sym=" << tokens[0] << "(" << sym << ") tf=" << tokens[1] << "(" << tf << ")\n";
	Cout() << "# rows=" << nn << " occupied=" << occ << " thin=" << thin
	       << " occ_pct=" << (nn > 0 ? Format("%.2f", 100.0 * occ / nn) : String("0")) << "\n";
	Cout() << "# empties_between_occupied: run1=" << h1 << " run2=" << h2
	       << " run3=" << h3 << " run4_5=" << h4 << " run6_59=" << h5
	       << " run60plus=" << hbig << " max_run=" << max_run
	       << " max_run_at_row=" << run_at << "\n";
	Cout() << "# shapes(occupied): flat_top(h==o)=" << flat_top
	       << " h>o=" << hi_gt_open << " l<o=" << lo_lt_open
	       << " low_only_excurse=" << wdy_low
	       << " mean_dlo=" << (occ > 0 ? Format("%.5f", sum_dlo / occ) : String("0"))
	       << " mean_dhi=" << (occ > 0 ? Format("%.5f", sum_dhi / occ) : String("0")) << "\n";
	return 0;
}

// Full broker-symbol-table dump: "<id>\t<name>" per row, header commented.
// Lets cache-dir sweeps (numeric ids only) be cross-referenced against name
// inventories such as the Weltrade .hst listing.
int NamesRun(const Vector<String>& tokens) {
	String err;
	if (!BE_EnsureSystem(err).IsEmpty()) {
		Cout() << "NAMES FAIL: System init: " << err << "\n";
		return 1;
	}
	::Overlook::System& sys = GetSystem();
	Cout() << "# names count=" << sys.GetSymbolCount() << "\n";
	for (int i = 0; i < sys.GetSymbolCount(); i++)
		Cout() << i << "\t" << sys.GetSymbol(i) << "\n";
	return 0;
}

int CapRun(const Vector<String>& tokens) {
	// Raw askbid.bin reader: i32 epoch SECONDS | char[6] zero-padded symbol |
	// f64 ask | f64 bid (same layout DataBridgeCommon/SubM1Rec replay parse).
	String path = tokens.GetCount() > 0 ? tokens[0] : GetOverlookFile("askbid.bin");
	FileIn in(path);
	if (!in.IsOpen()) {
		Cout() << "CAP FAIL: cannot open " << path << "\n";
		return 1;
	}
	String filt;
	if (tokens.GetCount() > 1)
		filt = DiagUpper(tokens[1]);
	long long size = in.GetSize();
	in.Seek(0);
	int struct_size = 4 + 6 + 8 + 8;
	long long count = 0;
	Cout() << "# cap " << path << " size=" << IntStr64(size) << "\n";
	Cout() << "# epoch      symbol ask     bid\n";
	while ((long long)struct_size <= size - in.GetPos()) {
		int ts = 0;
		in.Get(&ts, 4);
		char sym[7];
		sym[6] = 0;
		for (int i = 0; i < 6; i++) {
			char c = 0;
			in.Get(&c, 1);
			sym[i] = c;
			if (!c) { in.SeekCur(5 - i); break; }
		}
		double ask = 0.0, bid = 0.0;
		in.Get(&ask, 8);
		in.Get(&bid, 8);
		if (filt.IsEmpty() || DiagUpper(String(sym)) == filt) {
			Cout() << IntStr64(ts) << "  " << String(sym) << " "
			       << Format("%.5f", ask) << " " << Format("%.5f", bid) << "\n";
		}
		count++;
	}
	Cout() << "# records=" << IntStr64(count) << "\n";
	return 0;
}

// Fork Vector<> has no AddAll() -- element-wise filler.
static void BE_AddAll(Vector<String>& dst, const Vector<String>& src) {
	for (int i = 0; i < src.GetCount(); i++)
		dst.Add(src[i]);
}

bool SystemWasBooted() { return BE_sys_up; }

void TeardownBootedSystem() {
	if (!BE_sys_up)
		return;
	BE_sys_up = false;
	GetSystem().Deinit();
	Thread::ShutdownThreads();
}

// ---------------------------------------------------------------------------
// calexport -- producer side of the econ-calendar JSONL bridge (mgr 6/13 F1;
// sink = SuperIntelligence SweAgent EconFeedTool, which reads one JSON object
// per line: ts/kind/title/currency/impact/forecast/previous/actual/source).
//
// Reads Calendar.bin (CalendarCommon's serialized store) WITHOUT booting the
// System: CalendarCommon's ctor is empty and LoadFromFile only fills fields,
// so no network history thread spins up and no MT4/Wine dependency applies.
// Caveat carried into the file header: stored timestamps are wall-clock Time
// values from the FF scrape; they are exported as epoch seconds ASSUMING UTC
// wall clock -- same convention the ff-crawl harvest ledger stamps under.
// Unity-build rule honored: every file-scope name below is CX-prefixed.
static String CalexportEsc(const String& s) {
	static const char hex[] = "0123456789abcdef";
	String out;
	for (int i = 0; i < s.GetCount(); i++) {
		unsigned char c = (unsigned char)s[i];
		switch (c) {
			case '"':  out += "\\\""; break;
			case '\\': out += "\\\\"; break;
			case '\n': out += "\\n";  break;
			case '\r': out += "\\r";  break;
			case '\t': out += "\\t";  break;
			default:
				if (c < 0x20) {
					out += "\\u00";
					out += hex[c >> 4];
					out += hex[c & 15];
				}
				else
					out.Cat((char)c);
		}
	}
	return out;
}

// Fork-safe integer stringify -- Format()'s exact type coverage varies.
static String CalexportI64(int64 v) {
	char buf[24];
	snprintf(buf, sizeof(buf), "%lld", (long long)v);
	return String(buf);
}

static String CalexportTrim(const String& s) {
	int a = 0, b = s.GetCount();
	while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n'))
		a++;
	while (b > a && (s[b-1] == ' ' || s[b-1] == '\t' || s[b-1] == '\r' || s[b-1] == '\n'))
		b--;
	return s.Mid(a, b - a);
}

// calexport [--in DIR] [--out FILE] [--source STR] [--min-impact N]
// Defaults: in = GetOverlookFile dir (cwd/tmp), out = tmp/econ-feed.jsonl,
// source = "overlook-calendar", min_impact = 0. Exit 0 on success.
static int CalexportRun(const Vector<String>& rest) {
	String indir, outpath = GetOverlookFile("econ-feed.jsonl");
	String source = "overlook-calendar";
	int min_impact = 0;
	for (int i = 0; i < rest.GetCount(); i++) {
		const String& t = rest[i];
		auto next = [&]() -> String { return (i + 1 < rest.GetCount()) ? rest[++i] : String(); };
		if      (t == "--in")          indir = next();
		else if (t == "--out")         outpath = next();
		else if (t == "--source")      source = next();
		else if (t == "--min-impact") { int v; if (DiagIsInt(next(), v)) min_impact = v; }
		else if (t[0] != '-' && indir.IsEmpty()) indir = t;
	}
	if (outpath.IsEmpty()) {
		Cerr() << "CALEXPORT FAIL: --out needs a path\n";
		return 1;
	}
	String bin = indir.IsEmpty() ? GetOverlookFile("Calendar.bin")
	                             : AppendFileName(indir, "Calendar.bin");
	if (!FileExists(bin)) {
		Cerr() << "CALEXPORT FAIL: calendar store not found: " << bin << "\n";
		return 1;
	}
	CalendarCommon cal;   // empty ctor + LoadFromFile: no Init(), no threads
	LoadFromFile(cal, bin);

	struct CalexportRow : Moveable<CalexportRow> { int64 ts = 0; String line; };
	Vector<CalexportRow> rows;   // ts-sorted at emit time
	int total = cal.GetCount(), skipped = 0, emitted = 0;
	for (int i = 0; i < total; i++) {
		const CalEvent& e = cal.GetEvent(i);
		// Fork idiom (HistoricalData.cpp): t.Get() - Time(1970,1,1).Get() IS
		// wall-clock unix seconds -- no day-scale factor here. Null timestamps
		// land far below zero, so the single ts>0 guard covers them too
		// (fork: Time==Null comparison is ambiguous).
		int64 ts = (int64)(e.timestamp.Get() - Time(1970,1,1).Get());
		if (ts <= 0 || CalexportTrim(e.title).IsEmpty()) { skipped++; continue; }
		int impact = e.impact;
		if (impact < 0) impact = 0;
		if (impact > 3) impact = 3;
		if (impact < min_impact) { skipped++; continue; }
		String ln = "{";
		ln += "\"ts\":" + CalexportI64(ts);
		ln += ",\"kind\":\"calendar\"";
		ln += ",\"title\":\"" + CalexportEsc(e.title) + "\"";
		ln += ",\"currency\":\"" + CalexportEsc(e.currency) + "\"";
		ln += ",\"impact\":" + CalexportI64(impact);
		ln += ",\"forecast\":\"" + CalexportEsc(e.forecast) + "\"";
		ln += ",\"previous\":\"" + CalexportEsc(e.previous) + "\"";
		ln += ",\"actual\":\"" + CalexportEsc(e.actual) + "\"";
		ln += ",\"source\":\"" + CalexportEsc(source) + "\"}";
		CalexportRow row;
		row.ts = ts;
		row.line = ln;
		rows.Add(row);
		emitted++;
	}
	std::stable_sort(rows.Begin(), rows.End(),
			[](const CalexportRow& a, const CalexportRow& b) { return a.ts < b.ts; });

	String txt;
	txt += "# calexport -- econ-calendar feed for the SweAgent EconFeedTool bridge\n";
	txt += "# store=" + bin + " source=" + source + " min_impact=" + CalexportI64(min_impact) + "\n";
	txt += "# NOTE: times-as-stored wall clock exported as UTC epoch seconds (FF-scrape convention)\n";
	for (int i = 0; i < rows.GetCount(); i++)
		txt += rows[i].line + "\n";
	RealizeDirectory(GetFileFolder(outpath));
	if (!SaveFile(outpath, txt)) {
		Cerr() << "CALEXPORT FAIL: cannot write " << outpath << "\n";
		return 1;
	}
	Cout() << "calexport: " << emitted << "/" << total << " events exported ("
	       << skipped << " skipped), bad-store events pass through sink-side validation\n"
	       << "wrote " << outpath << "\n";
	return 0;
}

int ExecuteVerb(const Vector<String>& tokens, int64 from_t, int64 to_t, int last_n, const String& cols) {
	if (tokens.IsEmpty()) {
		Cout() << "verbs: dump SYM TF | stats SYM TF | names | cap [file] [SYMBOL]"
		       << " | calexport [--in DIR] [--out FILE] [--source STR] [--min-impact N]"
		       << " | venues | hstinfo [dir] | codecbench | l1bench | v2rt | v2audit"
		       << " | l1wire | subm1bench | s1rec | s1derive | winpolicy | scratchbench"
		       << " | indcache | orderroute | viewbound | mergereceipt"
		       << " | merge [dir] [--sym id] [--offset secs]"
		       << " | dl [--sym SYM1,SYM2]\n";
		return 1;
	}
	String v = DiagUpper(tokens[0]);
	if (!v.IsEmpty() && v[0] == '-')
		v = v.Mid(1);   // legacy '-'-prefixed spelling accepted (String copy
		                // is fine -- only Vector<> lost its copy ops here)
	Vector<String> rest;
	for (int i = 1; i < tokens.GetCount(); i++)
		rest.Add(tokens[i]);

	if (v == "DUMP")
		return DumpRun(rest, from_t, to_t, last_n, cols);
	if (v == "STATS" || v == "CENSUS")
		return CensusRun(rest);
	if (v == "NAMES" || v == "SYMBOLS")
		return NamesRun(rest);
	if (v == "CAP")
		return CapRun(rest);
	if (v == "CALEXPORT" || v == "ECONEXPORT")
		return CalexportRun(rest);
	// Server-history overlay onto the imported/skeleton caches -- the same
	// MergeServerHistory call the GUI exe reaches via "-merge [dir]" after
	// System::Init (BootAndRunPhases). Boots lazily here like dump/stats;
	// teardown is the caller's job (TeardownBootedSystem). Optional trailing
	// "--sym <id>" mirrors -mergesym. Completion: MERGE FINISH in the report.
	if (v == "MERGE") {
		String err;
		if (!BE_EnsureSystem(err).IsEmpty()) {
			Cout() << "MERGE FAIL: System init: " << err << "\n";
			return 1;
		}
		String dir;
		int msym = -1;
		int forced_off = 2147483647;   // sentinel: keep the measured behavior
		for (int i = 0; i < rest.GetCount(); i++) {
			if ((rest[i] == "--sym" || rest[i] == "-mergesym") && i + 1 < rest.GetCount()) {
				msym = ScanInt(rest[i+1]);
				i++;
			}
			else if ((rest[i] == "--offset" || rest[i] == "-mergeoff") && i + 1 < rest.GetCount()) {
				forced_off = ScanInt(rest[i+1]);
				i++;
			}
			else if (rest[i][0] != '-' && dir.IsEmpty())
				dir = rest[i];
		}
		HistoricalDataImport hdi;
		hdi.MergeServerHistory(ResolveHstDir(dir), msym, forced_off);
		return 0;
	}

	// histdata.com M1 zip refresh -- the same HistDataDownloader::DownloadAll
	// the GUI/boot path reaches via "-internetdata 1 [-dlsymbol SYMS]". Boots
	// lazily like dump/stats/merge: the no-filter fallback reads the broker
	// universe out of System::GetAllowedSymbols(). Optional trailing
	// "--sym A,B,C" mirrors -dlsymbol. Resume-safe (existing zips skip), so
	// re-runs only hit the network for missing symbol-years. cwd matters:
	// zips land in <cwd>\data\<SYM>\ -- run from Overlook\bin like every
	// other data verb. Completion: per-zip "-> saved N bytes" lines on Cout.
	if (v == "DL" || v == "INTERNETDATA") {
		String err;
		if (!BE_EnsureSystem(err).IsEmpty()) {
			Cout() << "DL FAIL: System init: " << err << "\n";
			return 1;
		}
		HistDataDownloader dl;
		for (int i = 0; i < rest.GetCount(); i++) {
			if ((rest[i] == "--sym" || rest[i] == "-dlsymbol") && i + 1 < rest.GetCount()) {
				dl.SetFilter(rest[i+1]);
				i++;
			}
		}
		dl.DownloadAll();
		return 0;
	}

	// Legacy mode passthrough (same early-dispatch table as RunHeadlessModes).
	// NOTE: this fork deletes Vector<>::operator=(const Vector&) -- fill each
	// token vector with AddAll(), never assign.
	BatchArgs ba;
	bool known = true;
	if      (v == "VENUES")       { ba.venuesmode = true;       BE_AddAll(ba.venues_tokens, rest); }
	else if (v == "HSTINFO")      { ba.hstinfo = true;          if (!rest.IsEmpty()) ba.hst_dir = rest[0]; }
	else if (v == "CODECBENCH")   { ba.codecbenchemode = true;  BE_AddAll(ba.codec_bench_tokens, rest); }
	else if (v == "L1BENCH")      { ba.l1benchemode = true;     BE_AddAll(ba.l1_bench_tokens, rest); }
	else if (v == "V2RT")         { ba.v2rtmode = true;         BE_AddAll(ba.v2rt_tokens, rest); }
	else if (v == "V2AUDIT")      { ba.v2auditmode = true;      BE_AddAll(ba.v2audit_tokens, rest); }
	else if (v == "L1WIRE")       { ba.l1wiremode = true;       BE_AddAll(ba.l1wire_tokens, rest); }
	else if (v == "SUBM1BENCH")   { ba.subm1benchmode = true;   BE_AddAll(ba.subm1bench_tokens, rest); }
	else if (v == "S1REC")        { ba.s1recmode = true;        BE_AddAll(ba.s1rec_tokens, rest); }
	else if (v == "S1DERIVE")     { ba.s1derivemode = true;     BE_AddAll(ba.s1derive_tokens, rest); }
	else if (v == "WINPOLICY")    { ba.winpolicymode = true;    BE_AddAll(ba.winpolicy_tokens, rest); }
	else if (v == "SCRATCHBENCH") { ba.scratchbenchmode = true; BE_AddAll(ba.scratchbench_tokens, rest); }
	else if (v == "INDCACHE")     { ba.indcachemode = true;     BE_AddAll(ba.indcache_tokens, rest); }
	else if (v == "ORDERROUTE")   { ba.orderroutemode = true;   BE_AddAll(ba.orderroute_tokens, rest); }
	else if (v == "VIEWBOUND")    { ba.viewboundmode = true;    BE_AddAll(ba.viewbound_tokens, rest); }
	else if (v == "MERGERECEIPT") { ba.mergereceiptmode = true; BE_AddAll(ba.mergereceipt_tokens, rest); }
	else known = false;

	if (!known) {
		Cout() << "EXECUTEVERB FAIL: unknown verb '" << tokens[0] << "'\n";
		return 1;
	}
	RunHeadlessModes(ba);
	return 0;
}
} // namespace Overlook
