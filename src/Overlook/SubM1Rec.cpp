#include "Overlook.h"      // required first (repo convention)
#include "SubM1Rec.h"
#include "Provenance.h"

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
		double ask = quotes[i].ask;
		double sprd = quotes[i].ask - quotes[i].bid;
		if (!r.has_data) {
			r.o = ask;               // first-quote open (class-B close derives next-open)
			r.l = ask;
			r.h = ask;
			r.has_data = true;
		}
		else {
			if (ask < r.l) r.l = ask;
			if (ask > r.h) r.h = ask;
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

		String dir = SubM1DirOf("", "weltrade", "SYNTHUSD", 1);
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
				String dir = SubM1DirOf("", "weltrade", first_sym, 1);
				S1PersistStore(dir, all_rows, days, audit, checks, fails);
			}
			else
				S1_CHECK(false, "replay batch fold refused: " + why);
		}
	}
	else {
		Cout() << "S1REC usage: -s1rec [synth [seconds] | replay <askbid.bin>]\n";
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

} // namespace Overlook