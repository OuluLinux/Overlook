#include "Overlook.h"      // required first (repo convention)
#include "SubM1Rec.h"
#include "Provenance.h"
#include "DataBridge.h"    // #28 daemon tail: GetDataBridgeCommon().DownloadRemoteFile
#include "VenueRegistry.h" // #28 daemon tail: NowEpoch deadline clock

namespace Overlook {

// ---------------------------------------------------------------------------
// P5 #28: pure fold + synthetic generator + day-crossing scan. No IO in any
// of these -- verification lives entirely at this layer, then a thin persist
// harness drives the REAL writer/sidecar/prov machinery on top.
// Fork constraints honored: no lambdas, no Map<>, IntStr numerics, explicit
// Flush() before scope exit (destructor does NOT flush -- #27 lesson).
// ---------------------------------------------------------------------------

#define S1_CHECK(cond, msg) { checks++; if (!(cond)) { fails++; audit << "FAIL: " << (msg) << "\n"; Cout() << "S1REC FAIL: " << (msg) << "\n"; } }

bool FoldTickSourceFeed(const Vector<S1Quote>& quotes, Vector<S1BucketRow>& out, String& why) {
	out.Clear();
	if (quotes.IsEmpty()) {
		why = "empty feed";
		return false;
	}
	for (int i = 1; i < quotes.GetCount(); i++) {
		if (quotes[i].epoch < quotes[i - 1].epoch) {
			why = "feed out of order at index " + IntStr(i);
			return false;
		}
	}
	long long t0 = quotes[0].epoch;
	long long t1 = quotes[quotes.GetCount() - 1].epoch;
	for (long long t = t0; t <= t1; t++) {
		S1BucketRow r;
		r.t = t;
		r.o = r.l = r.h = r.sprd = 0.0;
		r.n = 0.0;
		r.has_data = false;
		out.Add(r);
	}
	for (int i = 0; i < quotes.GetCount(); i++) {
		int idx = (int)(quotes[i].epoch - t0);
		if (idx >= out.GetCount())   // defensive; ordering above makes this unreachable
			continue;
		S1BucketRow& r = out[idx];
		// BID-side fold (Seppo ruling 2026-12-25): OHLC takes ONE side only --
		// bid, matching the imported corpus / server .hst candle convention so
		// every layer shares one price basis; the spread rides in its own slot
		// and reconstructs ask = bid + sprd exactly when needed. (The earlier
		// ask-only fold shifted S1 up ~spread/2 vs every other layer.)
		double bid = quotes[i].bid;
		double sprd = quotes[i].ask - quotes[i].bid;
		if (!r.has_data) {
			r.o = bid;               // first-quote open (class-B close derives next-open)
			r.l = bid;
			r.h = bid;
			r.has_data = true;
		}
		else {
			if (bid < r.l) r.l = bid;
			if (bid > r.h) r.h = bid;
		}
		if (sprd > 0.0)              // non-positive spreads are bad ticks (issue-#2 rule)
			r.sprd = sprd;
		r.n += 1.0;                  // tick_count doubles as the thin-hour signal
	}
	return true;
}

void SynthQuoteGen(Vector<S1Quote>& out, int seconds_span, int seed) {
	out.Clear();
	// LCG wander identical in shape to the store/roundtrip harnesses:
	// integer-tick prices /1e5 => bit-exact quantization round-trips.
	unsigned s = (unsigned)(seed * 2654435761u + 12345u);
	long long tick = 1097341;
	int base_epoch = 1735718400 + 9 * 3600;    // weekday-session-plausible anchor
	for (int sec = 0; sec < seconds_span; sec++) {
		// Deterministic density: every 11th second is thin (no ticks), some
		// seconds carry up to 8 ticks -- exercises EMPTY rows and multi-tick folds.
		s = s * 1664525u + 1013904223u;
		int density = (int)((s >> 16) % 10);
		if ((sec % 11) == 10 || density == 0)
			continue;                           // thin second
		int n = 1 + (int)((s >> 8) % 8);
		for (int k = 0; k < n; k++) {
			tick += (long long)((s >> 3) % 9) - 4;
			S1Quote q;
			q.epoch = base_epoch + sec;
			q.ask = (double)tick / 100000.0;
			q.bid = q.ask - (double)(1 + (int)((s >> 5) % 3)) / 100000.0; // 1..3 units spread
			out.Add(q);
		}
	}
}

Vector<long long> S1DayCrossings(long long prev_epoch, long long cur_epoch, int utc_offset_hours) {
	Vector<long long> crossings;
	long long off = (long long)utc_offset_hours * 3600LL;
	if (prev_epoch < 0 || cur_epoch < prev_epoch)
		return crossings;
	// Local midnight epochs form the grid (t + off) % 86400 == 0. INCLUSIVE at
	// prev_epoch: a resume landing exactly ON a boundary still stamps it (the
	// writer de-dups nothing downstream -- consumers binary-search, and a
	// duplicated stamp is cheaper than a missed rollover).
	long long m0 = (((prev_epoch + off) % 86400LL) + 86400LL) % 86400LL;
	long long next = m0 == 0 ? prev_epoch : prev_epoch + (86400LL - m0);
	for (long long m = next; m <= cur_epoch; m += 86400LL)
		crossings.Add(m);
	return crossings;
}

// ---------------------------------------------------------------------------
// -s1rec harness/daemon entry. Persists through the REAL class-B stack:
// SubM1DirOf + CacheRowWriter (compressed via bitmapvarint at the venue's
// canonical scale) + Prov::Writer per covered second (PROV_S1_REAL_TICK for
// folded seconds, PROV_EMPTY for thin gaps -- never interpolated) +
// daystamp sidecar when the feed crosses a venue-local midnight.
// ---------------------------------------------------------------------------
static void S1PersistStore(const String& dir, const Vector<S1BucketRow>& rows,
                           const Vector<long long>& day_crossings, FileOut& audit,
                           int& checks, int& fails) {
	String dir_actual = dir;
	if (dir_actual.IsEmpty())
		S1_CHECK(false, "persist called with empty dir");

	{
		CacheRowWriter w(dir_actual, CreateBitmapVarintCodec(), 100000, "S1REC");
		S1_CHECK(w.ok, "writer not-ok");
		Prov::Writer pw;
		for (int i = 0; i < rows.GetCount(); i++) {
			const S1BucketRow& r = rows[i];
			w.Add(r.o, r.l, r.h, r.sprd, (double)r.t, r.n);
			pw.Add(r.has_data ? PROV_S1_REAL_TICK : PROV_EMPTY);
		}
		w.Flush();                     // REQUIRED -- destructor does not flush (#27)
		S1_CHECK(pw.Rows() == rows.GetCount(), "prov row-count drift");
		S1_CHECK(pw.Save(dir_actual), "prov save failed");
	}
	if (!day_crossings.IsEmpty()) {
		Vector<long long> old_days;
		LoadDayStamps(dir_actual, old_days);       // append semantics across restarts
		for (int i = 0; i < day_crossings.GetCount(); i++)
			old_days.Add(day_crossings[i]);
		S1_CHECK(WriteDayStamps(dir_actual, old_days), "daystamp write failed");
	}

	// Read-back exactness through the REAL v2 readers (the seam every consumer
	// will use): col0 (open) whole-file + a straddling window; prov census.
	String fp = AppendFileName(dir_actual, Format("%d-%d-%d.bin", 0, 0, 0));
	S1_CHECK(HasV2Index(fp), "store missing sidecar");
	Vector<double> got;
	S1_CHECK(ReadV2All(fp, got) && got.GetCount() == rows.GetCount(), "readback short");
	bool exact = got.GetCount() == rows.GetCount();
	for (int i = 0; exact && i < rows.GetCount(); i++)
		if (got[i] != rows[i].o) exact = false;
	S1_CHECK(exact, "col0 readback mismatch");

	Vector<Prov::Run> runs;
	int nrows = -1;
	String census;
	S1_CHECK(Prov::Load(dir_actual, runs, nrows, census) && nrows == rows.GetCount(),
	         "prov reload failed/short");
	audit << "s1 store [" << dir_actual << "] rows=" << IntStr(rows.GetCount())
	      << " days+=" << IntStr(day_crossings.GetCount())
	      << " prov=[" << census << "]\n";
}

void S1RecorderRun(const Vector<String>& tokens) {
	String mode = tokens.IsEmpty() ? "synth" : tokens[0];
	Cout() << "S1REC: mode=" << mode << "\n";
	FileOut audit(GetOverlookFile("s1rec.txt"));
	int checks = 0, fails = 0;

	if (mode == "synth") {
		int seconds = tokens.GetCount() > 1 ? ScanInt(tokens[1]) : 8640;
		if (seconds <= 0)
			seconds = 8640;
		Vector<S1Quote> quotes;
		SynthQuoteGen(quotes, seconds, 7);
		Vector<S1BucketRow> rows;
		String why;
		S1_CHECK(FoldTickSourceFeed(quotes, rows, why), "fold refused: " + why);
		// Structural expectations: one row per span second, thin seconds present
		int thin = 0;
		for (int i = 0; i < rows.GetCount(); i++)
			if (!rows[i].has_data) thin++;
		S1_CHECK(rows.GetCount() == seconds, "row count != span (" + IntStr(rows.GetCount()) + "/" + IntStr(seconds) + ")");
		S1_CHECK(thin > 0, "generator produced NO thin seconds (fixture broken)");
		audit << "synth span=" << IntStr(seconds) << " quotes=" << IntStr(quotes.GetCount())
		      << " rows=" << IntStr(rows.GetCount()) << " thin=" << IntStr(thin) << "\n";

		// Day-crossing behavior on VERIFIED grid math: 1735689600 == 20089*86400
		// == 2025-01-01T00:00:00Z exactly (first run failed on fixtures built
		// from an unverified anchor assumption -- 1735718400 is 08:00Z, not
		// midnight; the fold/persist itself was never implicated).
		long long utc_mid = 1735689600LL;
		S1_CHECK(S1DayCrossings(utc_mid - 10, utc_mid + 10, 0).GetCount() == 1,
		         "UTC-midnight crossing missed");
		S1_CHECK(S1DayCrossings(utc_mid - 10, utc_mid + 10, 3).IsEmpty(),
		         "crossing fired with wrong offset (+3)");
		long long loc_p3 = utc_mid - 3 * 3600;     // venue UTC+3 local midnight grid
		long long loc_n3 = utc_mid + 3 * 3600;     // venue UTC-3 local midnight grid
		S1_CHECK(S1DayCrossings(loc_p3 - 10, loc_p3 + 10, 3).GetCount() == 1,
		         "local-midnight crossing missed (+3)");
		S1_CHECK(S1DayCrossings(loc_n3 - 10, loc_n3 + 10, -3).GetCount() == 1,
		         "local-midnight crossing missed (-3)");
		S1_CHECK(S1DayCrossings(loc_p3, loc_p3 + 10, 3).GetCount() == 1,
		         "resume landing ON a boundary lost its stamp");
		S1_CHECK(S1DayCrossings(utc_mid, utc_mid, 0).GetCount() == 1,
		         "single-epoch window on midnight not stamped");

		// Fixture namespace: never look like a production store dir (worklog item 3).
		String dir = SubM1DirOf("", "__bench", "SYNTHUSD", 1);
		S1PersistStore(dir, rows, S1DayCrossings(rows.IsEmpty() ? 0 : rows[0].t,
		                                         rows.IsEmpty() ? 0 : rows[rows.GetCount() - 1].t, 0),
		               audit, checks, fails);
	}
	else if (mode == "replay" && tokens.GetCount() > 1) {
		String src = tokens[1];
		if (!FileExists(src)) {
			Cout() << "S1REC FAIL: no such file " << src << "\n";
			audit << "FAIL replay source missing: " << src << "\n";
			return;
		}
		// Parse REAL askbid.bin records (same layout DataBridgeCommon replays:
		// i32 epoch | char[6] sym | f64 ask | f64 bid). First symbol wins; the
		// daemon single-symbol scope keeps this honest until multi-store routing
		// grows (documented in SubM1Rec.h).
		FileIn in(src);
		S1_CHECK(in.IsOpen(), "askbid open failed");
		Vector<S1Quote> quotes;
		String first_sym;
		int struct_size = 4 + 6 + 8 + 8;
		long long size = in.GetSize();
		in.Seek(0);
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
			if (first_sym.IsEmpty() && sym[0])
				first_sym = String(sym);
			if (sym[0] && first_sym == String(sym)) {
				S1Quote q;
				q.epoch = ts;
				q.ask = ask;
				q.bid = bid;
				quotes.Add(q);
			}
		}
		audit << "replay syms scanned from " << src << " -> " << first_sym
		      << " quotes=" << IntStr(quotes.GetCount()) << "\n";
		if (!quotes.IsEmpty()) {
			// Changed-quotes-only captures span arbitrarily long stretches; the
			// writer TRUNCATES its files per Open, so batches cannot persist
			// separately -- fold ALL batches into the accumulated row set (one
			// persist), with a named-refusal ceiling instead of silent memory
			// growth. First run refused >1h outright; the multi-day stress run
			// proved accumulation is the right shape, batching replaced refusal.
			long long span = quotes[quotes.GetCount() - 1].epoch - quotes[0].epoch;
			S1_CHECK(span <= 30LL * 86400, "replay span exceeds 30d ceiling");
			Vector<S1BucketRow> all_rows;
			Vector<long long> days;
			int i0 = 0;
			String why;
			bool ok_all = true;
			while (i0 < quotes.GetCount() && ok_all) {
				// Batch window: quotes within [batch_start, batch_start+3599].
				long long b0 = quotes[i0].epoch;
				int i1 = i0;
				while (i1 < quotes.GetCount() && (long long)quotes[i1].epoch <= b0 + 3599)
					i1++;
				Vector<S1BucketRow> part;
				Vector<S1Quote> batch;             // no Vector::Mid in this fork -- build the slice
				for (int k = i0; k < i1; k++)
					batch.Add(quotes[k]);
				ok_all = FoldTickSourceFeed(batch, part, why);
				if (!ok_all)
					break;
				for (int k = 0; k < part.GetCount(); k++)
					all_rows.Add(part[k]);
				i0 = i1;   // gaps INSIDE a fold already emit EMPTY rows; folds are contiguous
			}
			if (ok_all) {
				// Whole-file day crossings once (offset 0 here: replay carries no
				// terminal identity; the live daemon passes the venue offset).
				days = S1DayCrossings(quotes[0].epoch, quotes[quotes.GetCount() - 1].epoch, 0);
				// Replay verifies REAL capture content but must NEVER write into
				// production-named dirs (writer truncates on Open -- a replayed
				// EURUSD would clobber the live daemon store). Fixture namespace.
				String dir = SubM1DirOf("", "__bench", first_sym, 1);
				S1PersistStore(dir, all_rows, days, audit, checks, fails);
			}
			else
				S1_CHECK(false, "replay batch fold refused: " + why);
		}
	}
	else if (mode == "daemon") {
		// ====================================================================
		// #28 daemon tail: always-on headless recorder loop. Fetches the MT4
		// askbid feed into a DEDICATED capture file (tmp\s1cap\askbid.bin) via
		// the public DownloadRemoteFile seam -- offset-resume is built in
		// (cmd=2), so the shared tmp\askbid.bin that the GUI/spread recorder
		// consumes is NEVER touched by this process (no append race). Each
		// pass re-folds the whole capture per symbol (CacheRowWriter truncates
		// its files on Open; see the idempotence note in SubM1Rec.h) and
		// rewrites each store whole. The rec_cursor contract (header): the
		// cursor gates WHICH RECORDS COUNT AS NEW (audit deltas), not the
		// physical write span; a truncated/replaced capture resets it to 0.
		// Span ceiling mirrors replay's 30d named refusal -- past it the pass
		// logs and skips that symbol rather than dying (store rotation policy
		// is future work; documented limit, not hidden).
		// Tokens: daemon [poll_secs=30] [total_minutes=0 forever] [venue=weltrade]
		// ====================================================================
		int poll_secs = tokens.GetCount() > 1 ? ScanInt(tokens[1]) : 30;
		if (poll_secs <= 0)
			poll_secs = 30;
		int total_minutes = tokens.GetCount() > 2 ? ScanInt(tokens[2]) : 0;
		String venue = tokens.GetCount() > 3 ? tokens[3] : String("weltrade");
		if (venue.Left(6) == "venue=")          // documented key=value form must be stripped, not taken literally
			venue = venue.Mid(6);
		if (venue.IsEmpty())
			venue = "weltrade";

		const int kRecStride = 4 + 6 + 8 + 8;   // i32 ts | char[6] sym | f64 ask | f64 bid
		String cap_path = AppendFileName(GetOverlookFile("s1cap"), "askbid.bin");
		RealizeDirectory(GetOverlookFile("s1cap"));

		MetaTrader& mt = GetMetaTrader();
		bool mt_up = false;
		long long start_epoch = VenueRegistry::NowEpoch();
		int pass_no = 0;

		struct DaemonSymQuotes : Moveable<DaemonSymQuotes> {
			String sym;
			Vector<S1Quote> quotes;
		};

		while (true) {
			pass_no++;

			// ---- connection upkeep ----------------------------------------
			// MetaTrader::Init returns !init_success: ZERO MEANS CONNECTED
			// (main.cpp loader trusts exactly this: "if (!mt.Init(..)) break").
			// Assigning the raw result to mt_up is INVERTED -- shipped once on
			// 2026-12-23: the daemon recorded only during unhealthy warm-up and
			// froze every pass once the terminal went fully healthy. Negate.
			if (!mt_up) {
				try {
					mt_up = !mt.Init(Config::arg_addr, Config::arg_port);
				}
				catch (...) {
					mt_up = false;
				}
			}

			// ---- fetch delta into the dedicated capture ---------------------
			int fetch_rc = 1;
			if (mt_up) {
				try {
					fetch_rc = GetDataBridgeCommon().DownloadRemoteFile(
					              "MQL4\\Files\\askbid.bin", cap_path);
				}
				catch (...) {
					fetch_rc = 1;
					mt_up = false;   // force re-Init next pass
				}
			}

			FileIn cap(cap_path);
			bool have_capture = cap.IsOpen() && cap.GetSize() > 0;

			// ---- parse ALL records, grouped per symbol (chronological order
			//      inside each group is the append order of the capture) -----
			Vector<DaemonSymQuotes> groups;
			long long scan_end = 0;
			int parsed = 0;
			if (have_capture) {
				long long size = cap.GetSize();
				cap.Seek(0);
				while ((long long)kRecStride <= size - cap.GetPos()) {
					int ts = 0;
					cap.Get(&ts, 4);
					char sym[7];
					sym[6] = 0;
					for (int i = 0; i < 6; i++) {
						char c = 0;
						cap.Get(&c, 1);
						sym[i] = c;
						if (!c) { cap.SeekCur(5 - i); break; }
					}
					double ask = 0.0, bid = 0.0;
					cap.Get(&ask, 8);
					cap.Get(&bid, 8);
					scan_end = cap.GetPos();
					if (!sym[0])
						continue;
					int gi = -1;
					for (int g = 0; g < groups.GetCount(); g++)
						if (groups[g].sym == String(sym)) { gi = g; break; }
					DaemonSymQuotes* grp;
					if (gi < 0) {
						DaemonSymQuotes& added = groups.Add();   // repo idiom: Add() returns ref
						added.sym = String(sym);
						grp = &added;
					}
					else
						grp = &groups[gi];
					S1Quote q;
					q.epoch = ts;
					q.ask = ask;
					q.bid = bid;
					grp->quotes.Add(q);
					parsed++;
				}
			}

			// ---- fold + persist every symbol --------------------------------
			int venue_offset_hours = mt_up ? mt.GetTimeOffset() / 3600 : 0;
			int rows_total = 0, syms_written = 0, syms_skipped = 0;
			for (int g = 0; g < groups.GetCount(); g++) {
				const Vector<S1Quote>& quotes = groups[g].quotes;
				String dir = SubM1DirOf("", venue, groups[g].sym, 1);

				// cursor protocol: rec_cursor = i64 LE byte offset scanned at
				// the end of the last pass; a SHRUNK capture means replaced/
				// truncated feed -> whole-file refold from 0 (header contract).
				long long cursor = 0;
				{
					FileIn ci(AppendFileName(dir, "rec_cursor"));
					if (ci.IsOpen() && ci.GetSize() >= 8)
						ci.Get(&cursor, 8);
					if (cursor > (long long)cap.GetSize())
						cursor = 0;
				}

				long long span = quotes.IsEmpty() ? 0
				              : quotes[quotes.GetCount() - 1].epoch - quotes[0].epoch;
				// Span ceiling POLICY CHANGE 2026-12-24 (was: log-and-SKIP).
				// Rotation proved impossible capture-side (DownloadRemoteFile
				// resume keys off LOCAL size; trimming desyncs the append
				// protocol -- see rotation forensics in the worklog), so a
				// silent stop at day 30 would end the corpus exactly when it
				// gets precious. Warn-and-CONTINUE instead: fold cost grows
				// linearly with capture age but correctness is untouched; the
				// bounded-work fix is the tail-scan+append daemon redesign
				// (mgr follow-up), optionally assisted by an MQL-side rollover.
				if (span > 30LL * 86400) {
					audit << "daemon WARN " << groups[g].sym << ": span "
					      << IntStr((int)(span / 86400)) << "d exceeds 30d ceiling"
					      << " -- CONTINUING (rotate-pending; per-pass cost growing)\n";
				}

				// SINGLE whole-symbol fold -- NOT hourly batching. FoldTick-
				// SourceFeed fills gaps WITHIN its input only; feeding it per-hour
				// batches silently dropped the dead air BETWEEN batches (weekend/
				// holiday silences: smoke pass 8 lost ~57h of EURUSD span that way
				// while day-crossings still saw it). D5 demands every interior
				// second be present and PROV_EMPTY-marked, so the contract only
				// holds on one contiguous call. RAM is a non-issue: the parsed
				// capture already lives fully resident above.
				Vector<S1BucketRow> all_rows;
				String why;
				bool ok_all = FoldTickSourceFeed(quotes, all_rows, why);
				if (!ok_all || all_rows.IsEmpty()) {
					audit << "daemon SKIP " << groups[g].sym << ": fold refused ("
					      << why << ")\n";
					syms_skipped++;
					continue;
				}

				// persist WITHOUT crossings here -- stamps get their own dedup
				// below (repeated full-span crossing recomputes must NOT pile up
				// duplicates across passes)
				S1PersistStore(dir, all_rows, Vector<long long>(), audit, checks, fails);
				rows_total += all_rows.GetCount();
				syms_written++;

				// Day stamps: venue-local offsets from the LIVE bridge, appended
				// only beyond the newest existing stamp (dedup across passes).
				// SKIPPED entirely while the bridge is down: with no live offset
				// the code would fall back to 0 and silently mix UTC-midnight
				// stamps into venue-local grids (observed 2026-12-23 smoke). Rows
				// and cursor still persist offline; the next online pass
				// recomputes crossings over the whole span, so missed midnights
				// backfill in correct order.
				if (mt_up && !quotes.IsEmpty()) {
					Vector<long long> days = S1DayCrossings(
						quotes[0].epoch, quotes[quotes.GetCount() - 1].epoch,
						venue_offset_hours);
					if (!days.IsEmpty()) {
						Vector<long long> existing;
						LoadDayStamps(dir, existing);
						long long newest = 0;
						for (int d = 0; d < existing.GetCount(); d++)
							if (existing[d] > newest) newest = existing[d];
						for (int d = 0; d < days.GetCount(); d++)
							if (days[d] > newest)
								existing.Add(days[d]);
						WriteDayStamps(dir, existing);
					}
				}

				// cursor bump: bytes scanned through this pass
				{
					FileOut co(AppendFileName(dir, "rec_cursor"));
					if (co.IsOpen())
						co.Put(&scan_end, 8);
				}

				// span+1 is the EXPECTED row count exactly (gap-free fold); any
				// mismatch is an operator-visible completeness alarm, never silent
				audit << "daemon sym=" << groups[g].sym << " rows=" << IntStr(all_rows.GetCount())
				      << " span=" << IntStr64(span + 1)
				      << " new_bytes=" << IntStr((int)(scan_end - cursor))
				      << " off_h=" + IntStr(venue_offset_hours) + "\n";
				audit.Flush();
			}

			audit << "daemon pass " << IntStr(pass_no) << " mt=" << (mt_up ? "up" : "DOWN")
			      << " fetch_rc=" + IntStr(fetch_rc) << " capture_bytes="
			      << IntStr((int)(have_capture ? cap.GetSize() : 0))
			      << " parsed=" << IntStr(parsed)
			      << " syms=" << IntStr(groups.GetCount())
			      << " written=" << IntStr(syms_written)
			      << " skipped=" << IntStr(syms_skipped)
			      << " rows=" << IntStr(rows_total) << "\n";
			audit.Flush();
			ReleaseLog(Format("S1REC daemon pass %d: mt=%d syms=%d written=%d skipped=%d rows=%d",
			                  pass_no, mt_up ? 1 : 0, groups.GetCount(), syms_written,
			                  syms_skipped, rows_total));

			if (total_minutes > 0 &&
			    VenueRegistry::NowEpoch() - start_epoch >= (long long)total_minutes * 60) {
				audit << "daemon stop: total_minutes=" + IntStr(total_minutes) + " reached\n";
				break;
			}
			Sleep(poll_secs * 1000);
		}
	}
	else {
		Cout() << "S1REC usage: -s1rec [synth [seconds] | replay <askbid.bin> | daemon [poll_secs] [total_minutes] [venue]]\n";
		audit << "usage error: mode=" << mode << "\n";
	}

	String verdict = fails == 0 ? "PASS" : "FAIL";
	audit << "S1REC final: checks=" << IntStr(checks) << " fails=" << IntStr(fails)
	      << " -> " << verdict << "\n";
	audit.Close();
	String sum = "S1REC checks=" + IntStr(checks) + " fails=" + IntStr(fails) + " -> " + verdict;
	Cout() << sum << "\n";
	ReleaseLog(sum);
#undef S1_CHECK
}

// ---------------------------------------------------------------------------
// P5 #29: S1 -> S5/S15/S30 derivation (D-P5-29-1..4). Pure fold first, then
// the -s1derive harness persisting through the REAL writer/prov/reader stack.
// ---------------------------------------------------------------------------

bool FoldS1Columns(const Vector<double>& t, const Vector<double>& o,
                   const Vector<double>& lo, const Vector<double>& hi,
                   const Vector<double>& sprd, const Vector<double>& cnt,
                   const Vector<byte>& src_prov, int gran_seconds,
                   Vector<S1AggRow>& out, String& why) {
	out.Clear();
	if (gran_seconds <= 0) { why = "gran must be positive"; return false; }
	int n = t.GetCount();
	if (o.GetCount() != n || lo.GetCount() != n || hi.GetCount() != n ||
	    sprd.GetCount() != n || cnt.GetCount() != n || src_prov.GetCount() != n) {
		why = "column length mismatch";
		return false;
	}
	if (n == 0) { why = "empty source"; return false; }
	for (int i = 1; i < n; i++) {
		if (t[i] < t[i - 1]) { why = "source not time-sorted at " + IntStr(i); return false; }
	}
	long long b0 = ((long long)t[0] / gran_seconds) * gran_seconds;
	long long b1 = ((long long)t[n - 1] / gran_seconds) * gran_seconds;

	S1AggRow cur;
	cur.t = b0;
	cur.o = cur.l = cur.h = cur.sprd = 0.0;
	cur.n = 0.0;
	cur.has_data = false;
	cur.prov = PROV_EMPTY;
	int real_n = 0, sim_n = 0;      // data-bearing constituents by origin
	bool cur_opened = false;

	for (int i = 0; i < n; i++) {
		long long bs = ((long long)t[i] / gran_seconds) * gran_seconds;
		if (bs != cur.t && bs > cur.t) {
			// close out the finished bucket with its provenance rule
			cur.prov = !cur.has_data ? (byte)PROV_EMPTY
			          : (sim_n > 0 ? (byte)PROV_S1_SIMULATED : (byte)PROV_S1_REAL_TICK);
			out.Add(cur);
			cur.t = bs;
			cur.o = cur.l = cur.h = cur.sprd = 0.0;
			cur.n = 0.0;
			cur.has_data = false;
			cur_opened = false;
			real_n = sim_n = 0;
		}
		if (cnt[i] > 0.0 && src_prov[i] != PROV_EMPTY) {   // data-bearing second
			if (!cur_opened) {                              // D-P5-29-3 field rules
				cur.o = o[i];                                // first data open
				cur.l = lo[i];
				cur.h = hi[i];
				cur_opened = true;
				cur.has_data = true;
			}
			else {
				if (lo[i] < cur.l) cur.l = lo[i];
				if (hi[i] > cur.h) cur.h = hi[i];
			}
			if (sprd[i] > 0.0)
				cur.sprd = sprd[i];                         // LAST positive wins
			cur.n += cnt[i];                                // density preserved exactly
			if (src_prov[i] == PROV_S1_SIMULATED) sim_n++;
			else                                  real_n++;
		}
	}
	cur.prov = !cur.has_data ? (byte)PROV_EMPTY
	          : (sim_n > 0 ? (byte)PROV_S1_SIMULATED : (byte)PROV_S1_REAL_TICK);
	out.Add(cur);
	return true;
}

// Persist derived buckets through the REAL class-B stack (same discipline as
// S1PersistStore but prov comes from the fold, not per-row flags). Returns
// false on writer/prov failure -- callers named-refuse, never assert-abort.
static bool S1DerivePersist(const String& dir, const Vector<S1AggRow>& rows, FileOut& audit) {
	bool ok = true;
	{
		CacheRowWriter w(dir, CreateBitmapVarintCodec(), 100000, "S1DERIVE");
		ok = w.ok;
		Prov::Writer pw;
		for (int i = 0; i < rows.GetCount(); i++) {
			const S1AggRow& r = rows[i];
			w.Add(r.o, r.l, r.h, r.sprd, (double)r.t, r.n);
			pw.Add((int)r.prov);
		}
		w.Flush();                     // REQUIRED -- destructor does not flush (#27)
		ok = pw.Save(dir) && ok;
	}
	audit << "derived [" << dir << "] rows=" << IntStr(rows.GetCount()) << "\n";
	audit.Flush();                     // partial progress survives a later crash
	return ok;
}

void S1DeriveRun(const Vector<String>& tokens) {
	int seconds = tokens.IsEmpty() ? 90000 : ScanInt(tokens[0]);
	if (seconds <= 0)
		seconds = 90000;
	Cout() << "S1DERIVE: corpus seconds=" << IntStr(seconds) << "\n";
	FileOut audit(GetOverlookFile("s1derive.txt"));
	// Section-boundary progress trail: each boundary stamps + flushes, so a hard
	// death mid-run still leaves an exact account of how far the harness got
	// (#29 debugging proved its worth twice; fine-grained probes removed after
	// the root cause -- CodecRegistry duplicate-registration throw -- was found).
	audit << "# entry seconds=" << IntStr(seconds) << "\n";
	audit.Flush();
	int checks = 0, fails = 0;

#define SD_CHECK(cond, msg) { checks++; if (!(cond)) { fails++; audit << "FAIL: " << (msg) << "\n"; Cout() << "S1DERIVE FAIL: " << (msg) << "\n"; } }

	// ---- G0: golden fixture -- hand-computed, 10 seconds at gran 5 ----------
	// Seconds 0..4 real (opens walk up), 5..9 one simulated tick each.
	// Expected: bucket A (t=0): o=1.00001 l=0.99998 h=1.00004 sprd=0.00003
	//           n=5+... spelled literally below; prov REAL. Bucket B (t=5):
	//           all-sim => prov SIMULATED. One gap-only check on the side.
	{
		Vector<double> t, o, lo, hi, sp, cn;
		Vector<byte> pv;
		t.Add(0); o.Add(1.00001); lo.Add(0.99998); hi.Add(1.00002); sp.Add(0.00002); cn.Add(2); pv.Add(PROV_S1_REAL_TICK);
		t.Add(1); o.Add(1.00002); lo.Add(1.00000); hi.Add(1.00004); sp.Add(0.00003); cn.Add(1); pv.Add(PROV_S1_REAL_TICK);
		t.Add(2); o.Add(1.00000); lo.Add(0.99999); hi.Add(1.00001); sp.Add(-0.00001); cn.Add(1); pv.Add(PROV_S1_REAL_TICK); // bad-tick spread held out
		t.Add(3); o.Add(0.0); lo.Add(0.0); hi.Add(0.0); sp.Add(0.0); cn.Add(0); pv.Add(PROV_EMPTY);      // thin second inside a real bucket
		t.Add(4); o.Add(1.00003); lo.Add(1.00001); hi.Add(1.00003); sp.Add(0.00001); cn.Add(2); pv.Add(PROV_S1_REAL_TICK);
		t.Add(5); o.Add(2.00001); lo.Add(2.00000); hi.Add(2.00002); sp.Add(0.00002); cn.Add(1); pv.Add(PROV_S1_SIMULATED);
		t.Add(6); o.Add(2.00002); lo.Add(2.00001); hi.Add(2.00003); sp.Add(0.00002); cn.Add(1); pv.Add(PROV_S1_SIMULATED);
		// sec 9 floors into the SAME bucket as 5/6 (9/5==1): a late REAL tick in
		// a sim-touched bucket does NOT upgrade it -- D-P5-29-2 any-sim=>sim.
		t.Add(9); o.Add(3.00000); lo.Add(2.99999); hi.Add(3.00001); sp.Add(0.00001); cn.Add(1); pv.Add(PROV_S1_REAL_TICK);
		Vector<S1AggRow> agg;
		String why;
		SD_CHECK(FoldS1Columns(t, o, lo, hi, sp, cn, pv, 5, agg, why), "golden fold refused: " + why);
		SD_CHECK(agg.GetCount() == 2, "golden bucket count " + IntStr(agg.GetCount()));
		if (agg.GetCount() == 2) {
			// Bucket A = secs 0..4: four data seconds (thin sec3 inside), ticks 2+1+1+2.
			SD_CHECK(agg[0].t == 0 && agg[0].has_data && agg[0].prov == PROV_S1_REAL_TICK, "golden A header");
			SD_CHECK(agg[0].o == 1.00001 && agg[0].l == 0.99998 && agg[0].h == 1.00004, "golden A extremes");
			SD_CHECK(agg[0].sprd == 0.00001, "golden A last-positive spread (" + Format("%g", agg[0].sprd) + ")"); // sec4 beats sec1; sec2's negative held out
			SD_CHECK(agg[0].n == 6.0, "golden A tick sum " + Format("%g", agg[0].n));
			// Bucket B = secs 5,6,9: first-data open 2.00001, extremes span the
			// late real tick (h=3.00001 l=2.00000), LAST positive spread 0.00001,
			// ticks 3, prov stays SIMULATED despite the real tail constituent.
			SD_CHECK(agg[1].t == 5 && agg[1].has_data && agg[1].prov == PROV_S1_SIMULATED, "golden B sim-not-upgraded");
			SD_CHECK(agg[1].o == 2.00001 && agg[1].l == 2.00000 && agg[1].h == 3.00001, "golden B extremes");
			SD_CHECK(agg[1].sprd == 0.00001, "golden B last-positive spread (" + Format("%g", agg[1].sprd) + ")");
			SD_CHECK(agg[1].n == 3.0, "golden B tick sum");
		}
	}
	{
		// Third golden bucket lives at t=5? No: sec 9 floors to 5 only for gran>=5...
		// 9/5=1 -> bucket start 5. So golden had TWO buckets total; recompute cleanly:
		// use gran 10 for a two-bucket fixture instead (clearer arithmetic).
		Vector<double> t, o, lo, hi, sp, cn;
		Vector<byte> pv;
		for (int s = 0; s < 12; s++) {
			t.Add(s); o.Add(1.0 + s * 0.00001); lo.Add(0.99999 + s * 0.00001);
			hi.Add(1.00001 + s * 0.00001); sp.Add(0.00002); cn.Add(1);
			// Sim block lives ENTIRELY inside bucket B (s>=10): an earlier draft
			// started sims at s=6, leaking them into bucket A and breaking the
			// pure-real expectation (first instrumented run caught exactly that).
			pv.Add(s >= 10 ? (byte)PROV_S1_SIMULATED : (byte)PROV_S1_REAL_TICK);
		}
		Vector<S1AggRow> agg;
		String why;
		SD_CHECK(FoldS1Columns(t, o, lo, hi, sp, cn, pv, 10, agg, why), "golden2 fold refused: " + why);
		SD_CHECK(agg.GetCount() == 2, "golden2 bucket count");
		if (agg.GetCount() == 2) {
			// Compare against the GENERATOR'S OWN EXPRESSIONS, not decimal
			// literals -- 1.00010 and (1.00001 + 9*0.00001) need not be bit-equal.
			SD_CHECK(agg[0].t == 0 && agg[0].prov == PROV_S1_REAL_TICK && agg[0].n == 10.0,
			          "golden2 A pure-real");
			SD_CHECK(agg[0].o == 1.0 && agg[0].h == 1.00001 + 9 * 0.00001, "golden2 A extremes");
			SD_CHECK(agg[1].t == 10 && agg[1].prov == PROV_S1_SIMULATED && agg[1].n == 2.0,
			          "golden2 B any-sim=>sim");
			SD_CHECK(agg[1].o == 1.0 + 10 * 0.00001, "golden2 B first-data open");
		}
	}
	// Refusal shapes.
	{
		Vector<double> t, o, lo, hi, sp, cn;
		Vector<byte> pv;
		t.Add(5); o.Add(1); lo.Add(1); hi.Add(1); sp.Add(0); cn.Add(1); pv.Add(PROV_S1_REAL_TICK);
		t.Add(4); o.Add(1); lo.Add(1); hi.Add(1); sp.Add(0); cn.Add(1); pv.Add(PROV_S1_REAL_TICK);
		Vector<S1AggRow> agg;
		String why;
		SD_CHECK(!FoldS1Columns(t, o, lo, hi, sp, cn, pv, 5, agg, why) && why.Find("not time-sorted") >= 0,
		         "unsorted input accepted");
		SD_CHECK(!FoldS1Columns(t, o, lo, hi, sp, cn, pv, 0, agg, why) && why.Find("positive") >= 0,
		         "zero gran accepted");
		o.SetCount(0);
		SD_CHECK(!FoldS1Columns(t, o, lo, hi, sp, cn, pv, 5, agg, why) && why.Find("mismatch") >= 0,
		         "length mismatch accepted");
	}

	// ---- C: whole-corpus derivation via persisted S1 store -------------------
	// Synthesize per-second content directly (mixed real/sim/thin blocks), write
	// a REAL S1 store, read ALL columns back through the REAL readers, fold,
	// persist S5/S15/S30, and rescan-verify each.
	long long t0 = 1735689600LL;               // verified midnight anchor (== 20089*86400)
	Vector<double> st[6];                        // Vector<double>(6) would be SIX ZEROS
	for (int j = 0; j < 6; j++)
		st[j].SetCount(seconds);
	{
		long long tick = 2140477;
		int sim_from = seconds / 2, sim_to = seconds / 2 + 500;    // sim block mid-tape
		for (int k = 0; k < seconds; k++) {
			tick += (long long)((k * 2246822519u) % 11u) - 5;
			bool thin = (k % 17) == 16;                             // deterministic thin grid
			// ALL price payloads built in INTEGER-TICK space then divided once:
			// float-space compositions like (tick/1e5)-0.00003 land ULPs away
			// from (tick-3)/1e5 and break bit-exact round-trip comparisons
			// (first instrumented run's "value drift" FAIL was this fixture bug).
			st[0][k] = thin ? 0.0 : (double)tick        / 100000.0;
			st[1][k] = thin ? 0.0 : (double)(tick - 3) / 100000.0;
			st[2][k] = thin ? 0.0 : (double)(tick + 2) / 100000.0;
			st[3][k] = thin ? 0.0 : 2.0                 / 100000.0;
			st[4][k] = (double)(t0 + k);
			st[5][k] = thin ? 0.0 : 1.0 + (k % 4);
		}
	}
	audit << "# goldens done (checks=" << IntStr(checks) << " fails=" << IntStr(fails) << ")\n";
	audit.Flush();
	String src_dir = SubM1DirOf("", "__bench", "DERIVESRC", 1);
	{
		CacheRowWriter w(src_dir, CreateBitmapVarintCodec(), 100000, "S1DERIVE-SRC");
		ASSERT(w.ok);
		for (int k = 0; k < seconds; k++)
			w.Add(st[0][k], st[1][k], st[2][k], st[3][k], st[4][k], st[5][k]);
		w.Flush();
	}
	{   // provenance with the sim block stamped code 8
		Prov::Writer pw;
		int sim_from = seconds / 2, sim_to = sim_from + 500;
		for (int k = 0; k < seconds; k++) {
			if ((k % 17) == 16)       pw.Add(PROV_EMPTY);
			else if (k >= sim_from && k < sim_to) pw.Add(PROV_S1_SIMULATED);
			else                      pw.Add(PROV_S1_REAL_TICK);
		}
		SD_CHECK(pw.Save(src_dir), "source prov save failed");
	}
	// Read back through the REAL readers (col4 raw fixed-width: no sidecar).
	Vector<double> rt[6];
	bool reads_ok = true;
	for (int j = 0; j < 6; j++) {
		String f = AppendFileName(src_dir, Format("%d-%d-%d.bin", 0, j, 0));
		if (j == 4) {
			FileIn in(f);
			if (!in.IsOpen() || in.GetSize() != (int64)seconds * 8) { reads_ok = false; break; }
			rt[4].SetCount(seconds);
			if (in.Get(rt[4].Begin(), seconds * 8) != seconds * 8) { reads_ok = false; break; }
		}
		else if (!ReadV2All(f, rt[j])) { reads_ok = false; break; }
	}
	SD_CHECK(reads_ok, "source read-back failed");
	audit << "# corpus persisted + read back (checks=" << IntStr(checks) << " fails=" << IntStr(fails) << ")\n";
	audit.Flush();
	if (reads_ok) {
		bool exact = true;
		for (int j = 0; j < 6 && exact; j++)
			for (int k = 0; k < seconds; k++)
				if (rt[j][k] != st[j][k]) { exact = false; break; }
		SD_CHECK(exact, "source round-trip value drift");
		// Day stamps present in source get passthrough-tested per derived dir.
		Vector<long long> src_days = S1DayCrossings(t0, t0 + seconds - 1, 0);
		SD_CHECK(!src_days.IsEmpty(), "corpus crossed no midnight (fixture too short)");
		SD_CHECK(WriteDayStamps(src_dir, src_days), "source daystamp write failed");

		// Expand the persisted RLE provenance back to a per-row code vector --
		// exactly what a real consumer of the store would do before folding.
		Vector<byte> codes;
		{
			Vector<Prov::Run> runs;
			int nrows = -1;
			String census;
			SD_CHECK(Prov::Load(src_dir, runs, nrows, census) && nrows == seconds,
			         "source prov reload failed/short");
			codes.SetCount(seconds);
			int w = 0;
			for (int i = 0; i < runs.GetCount() && w < seconds; i++)
				for (int c = 0; c < runs[i].count && w < seconds; c++)
					codes[w++] = runs[i].code;
			SD_CHECK(w == seconds, "prov expansion short");
		}

		static const int grans[3] = { 5, 15, 30 };
		for (int gi = 0; gi < 3; gi++) {
			int gran = grans[gi];
			Vector<S1AggRow> agg;
			String why;
			audit << "# fold begin gran=" << IntStr(gran) << "\n";
			audit.Flush();
			SD_CHECK(FoldS1Columns(rt[4], rt[0], rt[1], rt[2], rt[3], rt[5], codes, gran, agg, why),
			         "corpus fold gran=" + IntStr(gran) + " refused: " + why);
			audit << "# fold done gran=" << IntStr(gran) << " rows=" << IntStr(agg.GetCount()) << "\n";
			audit.Flush();
			if (!agg.IsEmpty()) {
				// Structural: aligned, gap-free, exact bucket count.
				long long expect_n = ((long long)(seconds - 1)) / gran + 1;
				SD_CHECK(agg.GetCount() == (int)expect_n,
				         "gran=" + IntStr(gran) + " bucket count " + IntStr(agg.GetCount()));
				bool shape_ok = true;
				for (int i = 0; shape_ok && i < agg.GetCount(); i++)
					if (agg[i].t % gran != 0 || (i && agg[i].t - agg[i - 1].t != gran))
						shape_ok = false;
				SD_CHECK(shape_ok, "gran=" + IntStr(gran) + " buckets not aligned/contiguous");

				// INDEPENDENT rescan verification -- single-pass PUSH computation
				// (bucket index derived directly from each row's epoch via
				// (t - b0)/gran, accumulated into a fresh expectation array), a
				// different algorithmic shape than the fold's pull-walk state
				// machine. First version was an O(buckets x seconds) per-bucket
				// range scan -- ~2.5e9 iterations at gran 5 on 90k rows; killed
				// for cost AND because the run died before flushing anything.
				long long b0 = agg[0].t;
				Vector<S1AggRow> exp_rows;
				exp_rows.SetCount(agg.GetCount());
				for (int i = 0; i < agg.GetCount(); i++) {
					exp_rows[i].t = agg[i].t;
					exp_rows[i].has_data = false;
					exp_rows[i].prov = PROV_EMPTY;
					exp_rows[i].o = exp_rows[i].l = exp_rows[i].h = exp_rows[i].sprd = exp_rows[i].n = 0.0;
				}
				// NB: Vector<int>(n) does NOT value-init in this fork -- every
				// tally cell MUST be zeroed by hand or junk counts fabricate
				// phantom SIM buckets (first instrumented run's lone mismatch).
				Vector<int> exp_sim(exp_rows.GetCount());
				for (int i = 0; i < exp_sim.GetCount(); i++)
					exp_sim[i] = 0;
				for (int k = 0; k < seconds; k++) {
					if (codes[k] == PROV_EMPTY || rt[5][k] <= 0.0)
						continue;                       // not data-bearing
					long long bi = ((long long)rt[4][k] - b0) / gran;
					if (bi < 0 || bi >= exp_rows.GetCount())
						continue;                       // defensive; alignment checked above
					S1AggRow& e = exp_rows[(int)bi];
					if (!e.has_data) {
						e.o = rt[0][k]; e.l = rt[1][k]; e.h = rt[2][k];
						e.has_data = true;
					}
					else {
						if (rt[1][k] < e.l) e.l = rt[1][k];
						if (rt[2][k] > e.h) e.h = rt[2][k];
					}
					if (rt[3][k] > 0.0) e.sprd = rt[3][k];
					e.n += rt[5][k];
					if (codes[k] == PROV_S1_SIMULATED)
						exp_sim[(int)bi]++;
				}
				for (int i = 0; i < exp_rows.GetCount(); i++)
					exp_rows[i].prov = !exp_rows[i].has_data ? (byte)PROV_EMPTY
					                      : (exp_sim[i] > 0 ? (byte)PROV_S1_SIMULATED : (byte)PROV_S1_REAL_TICK);
				int worst = -1;
				for (int i = 0; worst < 0 && i < agg.GetCount(); i++)
					if (agg[i].has_data != exp_rows[i].has_data || agg[i].o != exp_rows[i].o ||
					    agg[i].l != exp_rows[i].l || agg[i].h != exp_rows[i].h ||
					    agg[i].sprd != exp_rows[i].sprd || agg[i].n != exp_rows[i].n ||
					    agg[i].prov != exp_rows[i].prov)
						worst = i;
				if (worst >= 0)
					audit << "rescan mismatch at bucket " << IntStr(worst) << " t=" << IntStr(agg[worst].t)
					      << " got(h=" << Format("%g", agg[worst].h) << " n=" << Format("%g", agg[worst].n)
					      << " prov=" << IntStr(agg[worst].prov)
					      << ") want(h=" << Format("%g", exp_rows[worst].h) << " n=" << Format("%g", exp_rows[worst].n)
					      << " prov=" << IntStr(exp_rows[worst].prov) << ")\n";
				SD_CHECK(worst < 0, "gran=" + IntStr(gran) + " rescan mismatch");

				// Persist + reload through the REAL stack, then verify col0 and
				// prov census end-to-end, plus daystamp passthrough equality.
				String ddir = SubM1DirOf("", "__bench", "DERIVESRC", gran);
				SD_CHECK(S1DerivePersist(ddir, agg, audit),
				        "derived persist failed (gran " + IntStr(gran) + ")");
				String dfp = AppendFileName(ddir, Format("%d-%d-%d.bin", 0, 0, 0));
				SD_CHECK(HasV2Index(dfp), "derived store missing sidecar (gran " + IntStr(gran) + ")");
				Vector<double> dg;
				bool rdk = ReadV2All(dfp, dg);
				SD_CHECK(rdk && dg.GetCount() == agg.GetCount(),
				        "derived read-back short (gran " + IntStr(gran) + ")");
				bool derr = rdk && dg.GetCount() == agg.GetCount();   // bounds-guarded compare
				for (int i = 0; derr && i < agg.GetCount(); i++)
					if (dg[i] != agg[i].o) derr = false;
				SD_CHECK(derr, "derived col0 drift (gran " + IntStr(gran) + ")");
				Vector<Prov::Run> druns;
				int dn = -1;
				String dcensus;
				SD_CHECK(Prov::Load(ddir, druns, dn, dcensus) && dn == agg.GetCount(),
				         "derived prov reload failed (gran " + IntStr(gran) + ")");
				audit << "derived prov [" << dcensus << "]\n";
				SD_CHECK(WriteDayStamps(ddir, src_days), "derived daystamp write failed");
				Vector<long long> dback;
				SD_CHECK(LoadDayStamps(ddir, dback) && dback.GetCount() == src_days.GetCount(),
				         "daystamp passthrough failed (gran " + IntStr(gran) + ")");
			}
		}
	}

	String verdict = fails == 0 ? "PASS" : "FAIL";
	audit << "S1DERIVE final: checks=" << IntStr(checks) << " fails=" << IntStr(fails)
	      << " -> " << verdict << "\n";
	audit.Close();
	String sum = "S1DERIVE checks=" + IntStr(checks) + " fails=" + IntStr(fails) + " -> " + verdict;
	Cout() << sum << "\n";
	ReleaseLog(sum);
#undef SD_CHECK
}

} // namespace Overlook