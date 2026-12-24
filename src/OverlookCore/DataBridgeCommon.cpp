#include "Overlook.h"
#include "System.h"
#include "DataBridge.h"

namespace Overlook {

DataBridgeCommon::DataBridgeCommon() {
	inited = false;
	sym_count = -1;
	cursor = 0;
	spread_synced_pos = 0;
	spread_stores = 0;

	LoadThis();
	LoadSpreadCache();
}

void DataBridgeCommon::InspectInit() {
	if (!IsInited()) {
		LOCK(lock) {
			if (!IsInited()) {
				Init();
			}
		}
	}
}

void DataBridgeCommon::GetAskBid(const Time& shift, int sym, double& ask, double& bid) {
	const Vector<AskBid>& data = this->data[sym];
	MetaTrader& mt = GetMetaTrader();
	
	ask = 0;
	bid = 0;
	if (data.IsEmpty()) {
		return;
	}
	
	if (data_seek_cursor.IsEmpty())
		data_seek_cursor.SetCount(GetSystem().GetNormalSymbolCount(), 0);
	
	int& cursor = data_seek_cursor[sym];
	
	if (cursor < 0) cursor = 0;
	else if (cursor >= data.GetCount()) cursor = data.GetCount() - 1;
	
	const AskBid& ab = data[cursor];
	Time ab_time = mt.GetTimeToUtc(ab.a);
	
	if (ab_time < shift) {
		if (cursor < data.GetCount() - 1)
			cursor++;
		while (cursor < data.GetCount()-1) {
			const AskBid& ab = data[cursor];
			Time ab_time = mt.GetTimeToUtc(ab.a);
			if (ab_time >= shift) {
				ask = ab.b;
				bid = ab.c;
				break;
			}
			cursor++;
		}
	} else {
		if (cursor > 0)
			cursor--;
		while (cursor > 0) {
			const AskBid& ab = data[cursor];
			Time ab_time = mt.GetTimeToUtc(ab.a);
			if (ab_time < shift) {
				cursor++;
				const Time& ab_time = ab.a;
				ask = ab.b;
				bid = ab.c;
				break;
			}
			cursor--;
		}
	}
}

void DataBridgeCommon::Init() {
	System& sys = GetSystem();
	
	if (String(Config::arg_addr).IsEmpty() || !Config::arg_port) throw DataExc("No address nor port defined");
	
	MetaTrader& mt = GetMetaTrader();
	
	ASSERTEXC_(mt.GetSymbolCount() > 0, "MetaTrader must be initialized before DataBridge.");
	
	try {
		if (!Config::import_data) {
			// Account RPCs require a live terminal. Offline import works off
			// the restored broker snapshot instead; neither field feeds cache
			// building (account_server only names the remote-history path).
			connected = mt.AccountNumber();
			account_server = mt.AccountServer();
		}
		else
			connected = false;
		sym_count = mt.GetSymbolCount();
		
		tfs.Clear();
		for(int i = 0; i < mt.GetTimeframeCount(); i++)
			tfs.Add(mt.GetTimeframeMinutes(i)); // broker-native MINUTES: DownloadHistory speaks the terminal's MQL domain
		
		// Get maximum of 6 chars strings to match src symbols
		short_ids.Clear();
		data.SetCount(sym_count);
		for(int i = 0; i < sym_count; i++) {
			const String& sym = mt.GetSymbol(i).name;
			short_ids.Add( sym.GetCount() > 6 ? sym.Left(6) : sym );
		}
		
	}
	catch (...) {
		throw DataExc("DataBridge::Init: unknown error");
	}
	
	// Inspect that symbol names match
	for(int i = 0; i < sym_count; i++) {
		ASSERTEXC(sys.GetSymbol(i) == mt.GetSymbol(i).name);
	}
	
	points.SetCount(sym_count, 0.0001);

	EnsureSpreadLayout();

	int tf_count = sys.GetPeriodCount();
	loaded.SetCount(sym_count * tf_count, false);
	
	RefreshTimeBuffers();
	StoreThis();
	
	inited = true;
}

void DataBridgeCommon::Start() {
	GetMetaTrader().Data();
	InspectInit();
	lock.Enter();
	DownloadAskBid();
	lock.Leave();
	RefreshAskBidData(true);
	RefreshTimeBuffers();
}

void DataBridgeCommon::DownloadRemoteData() {
	const Vector<Symbol>& symbols = GetMetaTrader().GetSymbols();
	int actual = 0;
	int total = symbols.GetCount() * tfs.GetCount();
	for(int i = 0; i < symbols.GetCount(); i++) {
		actual = i * tfs.GetCount();
		for(int j = 0; j < tfs.GetCount(); j++) {
			double perc = (double)actual / total * 100;
			if (DownloadHistory(symbols[i], tfs[j])) break;
			actual++;
		}
	}
	
	DownloadAskBid();
}

int DataBridgeCommon::DownloadHistory(int sym, int tf, bool force) {
	// tfs holds BROKER-native TF values only. Overlook-added rows (H12, D1.N
	// phases, S1..S30) have no direct terminal-history request -- the terminal
	// cannot serve sub-minute at all, and H12 is derived locally. Bail out
	// instead of indexing tfs out of bounds.
	if (tf >= tfs.GetCount())
		return 0;
	const Vector<Symbol>& symbols = GetMetaTrader().GetSymbols();
	return DownloadHistory(symbols[sym], tfs[tf], force);
}

int DataBridgeCommon::DownloadHistory(const Symbol& sym, int tf, bool force) {
	String history_dir = GetOverlookFile("history");
	RealizeDirectory(history_dir);
	
	String filename = sym.name + IntStr(tf) + ".hst";
	String remote_filename = filename;
	String local_path = AppendFileName(history_dir, filename);
	String remote_path = "history/" + account_server + "/" + remote_filename;
	
	if (!force && FileExists(local_path)) return 0;
	
	return DownloadRemoteFile(remote_path, local_path);
}

int DataBridgeCommon::DownloadAskBid() {
	ReleaseLog("DownloadAskBid");
	
	String local_path = GetOverlookFile("askbid.bin");
	String remote_path = "MQL4\\Files\\askbid.bin";
	
	return DownloadRemoteFile(remote_path, local_path);
}

int DataBridgeCommon::DownloadVolumes() {
	ReleaseLog("DownloadVolumes");
	
	String local_path = GetOverlookFile("volumes.bin");
	String remote_path = "MQL4\\Files\\volumes.bin";
	
	if (FileExists(local_path)) DeleteFile(local_path);
	
	return DownloadRemoteFile(remote_path, local_path);
}

int DataBridgeCommon::DownloadRemoteFile(String remote_path, String local_path) {
	ReleaseLog("DownloadRemoteFile " << remote_path << " ----> " << local_path);
	
	MetaTrader& mt = GetMetaTrader();
	
	TimeStop ts;
	
	FileAppend out(local_path);
	if (!out.IsOpen()) return 1;
	out.SeekEnd();
	int offset = (int)out.GetPos(); // No >2Gt files expected
	ReleaseLog("Existing size " + IntStr(offset));
	
	// Get the MT4 remote file
	
	#define CHK(x) if (!(x)) {sock.Close(); ReleaseLog("FileRequest fail: " + String(#x)); return 1;}
	
	TcpSocket sock;
	sock.Timeout(3000);
	if (!sock.Connect(mt.GetAddr(), mt.GetPort() + 100)) {
		ReleaseLog("Can't connect file server");
		return 1;
	}
	
	int r;
	int cmd = offset > 0 ? 2 : 1;
	r = StrPut(sock, &cmd, sizeof(int));
	CHK(r == sizeof(int));
	
	if (cmd == 2) {
		r = StrPut(sock, &offset, sizeof(int));
		CHK(r ==  sizeof(int));
	}
	
	int size = remote_path.GetCount();
	StrPut(sock, &size, sizeof(int));
	r = sock.Put(remote_path, size);
	CHK(r == size);
	
	r = StrGet(sock, &size, sizeof(int));
	CHK(r ==   sizeof(int));
	CHK(size > 0);
	int data_size = size;
	
	struct Block {
		byte *b;
		Block(int64 size) {b = (byte*)MemoryAlloc(size); ASSERT(b);}
		~Block() {MemoryFree(b);}
	};
	
	int chunk = 1024*1024;
	Block b(size);
	byte* buf = b.b;
	
	while (size >= chunk) {
		r = StrGet(sock, buf, chunk);
		CHK(r == chunk);
		
		out.Put(buf, chunk);
		
		size -= chunk;
		buf += chunk;
	}
	
	if (size > 0) {
		r = StrGet(sock, buf, size);
		CHK(r == size);
		
		out.Put(buf, size);
	}
	
	out.Flush();
	out.Close();
	
	ReleaseLog("DataBridgeCommon::DownloadRemoteFile: " + IntStr(out.GetSize()) + " bytes for " + remote_path + " took " + ts.ToString());
	return 0;
}

void DataBridgeCommon::RefreshAskBidData(bool forced) {
	InspectInit();
	
	lock.Enter();
	
	// 3 second update interval is enough...
	if (!forced && since_last_askbid_refresh.Elapsed() < 500 && cursor > 0) {
		lock.Leave();
		return;
	}
		
	// Open askbid-file
	String local_askbid_file = GetOverlookFile("askbid.bin");
	if (!FileExists(local_askbid_file) || cursor == 0)
		DownloadAskBid();
	FileIn src(local_askbid_file);
	ASSERTEXC(src.IsOpen() && src.GetSize());
	int data_size = (int)src.GetSize(); // No >2Gt files expected

	// Spread-recording guard (issue #2): if askbid.bin was replaced or
	// truncated since the last run, the saved offset is meaningless -- refold
	// from byte 0 so no sample is skipped or misattributed.
	if (spread_synced_pos > data_size)
		spread_synced_pos = 0;

	MetaTrader& mt = GetMetaTrader();

	src.Seek(cursor);

	int added = 0;
	int struct_size = 4 + 6 + 8 + 8;
	String src_id;
	while ((cursor + struct_size) <= data_size) {
		int rec_pos = cursor; // byte offset this record started at (fold guard)
		int timestamp;
		src.Get(&timestamp, 4);

		src_id = "";
		for(int i = 0; i < 6; i++) {
			char c;
			src.Get(&c, 1);
			if (!c) {
				src.SeekCur(6-1-i);
				break;
			}
			src_id.Cat(c);
		}
		if (!src_id.IsEmpty()) {
			int i = short_ids.Find(src_id);
			if (i != -1) {
				Vector<AskBid>& data = this->data[i];
				AskBid& ab = data.Add();
				ab.a = TimeFromTimestamp(timestamp);
				src.Get(&ab.b, 8); // ask
				src.Get(&ab.c, 8); // bid
				added++;

				// Fold into the weekday x hour spread aggregates (issue #2).
				// The RAM tick cache above is temp-only and gets replayed from
				// byte 0 every run; spread_synced_pos keeps the folding
				// idempotent across restarts. Buckets use UTC time to match
				// SyncData's weekend/phase semantics. Non-positive spreads are
				// bad ticks, not data -- skipped.
				if (rec_pos >= spread_synced_pos) {
					double sprd = ab.b - ab.c;
					if (sprd > 0) {
						Time ut = mt.GetTimeToUtc(ab.a);
						AddSpreadSample(i, ut, sprd);
					}
				}
			}
			else src.SeekCur(8+8);
		}
		else src.SeekCur(8+8);

		cursor += struct_size;
	}

	//ReleaseLog("RefreshAskBidData added " + IntStr(added));

	if (added > 0) {
		spread_synced_pos = cursor;
		// Throttled persistence: the first store of a run goes out immediately
		// (visible audit point), later ones at most once a minute. Lost window
		// on an unclean exit is <= 1 min of samples folded into averages.
		if (spread_stores == 0 || since_last_spread_store.Elapsed() >= 60000) {
			StoreSpreadCache();
			since_last_spread_store.Reset();
			if (++spread_stores == 1)
				ReleaseLog("MEMDBG spreads folded: pos=" + IntStr64(spread_synced_pos) + " syms=" + IntStr(spread_syms.GetCount()));
		}
	}

	since_last_askbid_refresh.Reset();

	lock.Leave();
}

// ---- Spread recording (mgr issue #2) ------------------------------------
// Weekday x hour averages of (ask - bid), recorded separately from price
// data. See the member comments in DataBridge.h for the persistence design.

static const int SPREAD_CELLS = 7 * 24; // wday * 24 + hour

void DataBridgeCommon::LoadSpreadCache() {
	String file = GetOverlookFile("spreadcache.bin");
	FileIn in(file);
	if (!in.IsOpen())
		return; // first run ever -- aggregates start empty, fold begins at pos 0

	int version = 0;
	in % version % spread_synced_pos % spread_syms % spread_sum % spread_count;

	// Any inconsistency (old format, partial write, hand-edited file) discards
	// the cache rather than trusting misaligned rows; folding restarts from 0.
	if (version != 1 ||
	    spread_sum.GetCount() != spread_syms.GetCount() * SPREAD_CELLS ||
	    spread_count.GetCount() != spread_syms.GetCount() * SPREAD_CELLS) {
		spread_syms.Clear();
		spread_sum.Clear();
		spread_count.Clear();
		spread_synced_pos = 0;
	}
}

void DataBridgeCommon::StoreSpreadCache() {
	String file = GetOverlookFile("spreadcache.bin");
	FileOut out(file);
	if (!out.IsOpen())
		return;
	int version = 1;
	out % version % spread_synced_pos % spread_syms % spread_sum % spread_count;
}

void DataBridgeCommon::EnsureSpreadLayout() {
	if (spread_synced_pos == 0 && spread_syms.IsEmpty()) {
		// Nothing recorded yet: fresh grid over the current symbol list.
		spread_syms.Clear();
		spread_sum.SetCount(sym_count * SPREAD_CELLS, 0);
		spread_count.SetCount(sym_count * SPREAD_CELLS, 0);
		MetaTrader& mt = GetMetaTrader();
		for(int i = 0; i < sym_count; i++)
			spread_syms.Add(mt.GetSymbol(i).name);
		return;
	}

	// Remap recorded rows onto the current symbol list by NAME (a broker can
	// add/remove/reorder symbols between runs). Vector copy-assignment is
	// deleted in this U++ fork, so old contents go through element-wise Add()
	// into temporaries -- no assignment operators anywhere.
	Vector<String> old_names;
	Vector<double> old_sum;
	Vector<int64>  old_count;
	old_names.SetCount(spread_syms.GetCount());
	for(int i = 0; i < spread_syms.GetCount(); i++)
		old_names.Add(spread_syms[i]);
	old_sum.SetCount(spread_sum.GetCount());
	for(int i = 0; i < spread_sum.GetCount(); i++)
		old_sum.Add(spread_sum[i]);
	old_count.SetCount(spread_count.GetCount());
	for(int i = 0; i < spread_count.GetCount(); i++)
		old_count.Add(spread_count[i]);

	spread_syms.Clear();
	spread_sum.Clear();
	spread_count.Clear();
	spread_sum.SetCount(sym_count * SPREAD_CELLS, 0);
	spread_count.SetCount(sym_count * SPREAD_CELLS, 0);

	MetaTrader& mt = GetMetaTrader();
	for(int i = 0; i < sym_count; i++) {
		const String& name = mt.GetSymbol(i).name;
		spread_syms.Add(name);
		int old = -1; // Vector::Find does not exist in this U++ fork
		for(int k = 0; k < old_names.GetCount() && old < 0; k++)
			if (old_names[k] == name)
				old = k;
		if (old >= 0) {
			for(int c = 0; c < SPREAD_CELLS; c++) {
				spread_sum[i * SPREAD_CELLS + c]   = old_sum[old * SPREAD_CELLS + c];
				spread_count[i * SPREAD_CELLS + c] = old_count[old * SPREAD_CELLS + c];
			}
		}
	}
	// Note: rows whose symbol vanished stay folded away with their sums; if
	// the broker re-adds the same symbol later its history resumes from zero.
}

void DataBridgeCommon::AddSpreadSample(int sym, const Time& utc, double spread) {
	if (sym < 0 || sym >= sym_count)
		return;
	int wday = DayOfWeek(utc);
	if (wday < 0 || wday > 6)
		return;
	if (utc.hour < 0 || utc.hour > 23)
		return;
	int cell = sym * SPREAD_CELLS + wday * 24 + utc.hour;
	spread_sum[cell] += spread;
	spread_count[cell]++;
}

double DataBridgeCommon::GetSpreadAverage(int sym, int wday, int hour) const {
	if (sym < 0 || sym >= sym_count || wday < 0 || wday > 6 || hour < 0 || hour > 23)
		return 0;
	if (spread_sum.IsEmpty())
		return 0;
	int64 n = spread_count[sym * SPREAD_CELLS + wday * 24 + hour];
	if (n <= 0)
		return 0;
	return spread_sum[sym * SPREAD_CELLS + wday * 24 + hour] / (double)n;
}

int64 DataBridgeCommon::GetSpreadSampleCount(int sym, int wday, int hour) const {
	if (sym < 0 || sym >= sym_count || wday < 0 || wday > 6 || hour < 0 || hour > 23)
		return 0;
	if (spread_count.IsEmpty())
		return 0;
	int64 n = spread_count[sym * SPREAD_CELLS + wday * 24 + hour];
	return n < 0 ? 0 : n;
}

void DataBridgeCommon::RefreshTimeBuffers() {
	System& sys = GetSystem();
	int tf_count = sys.GetPeriodCount();
	
	time_bufs.SetCount(tf_count);
	int64 now = GetUtcTime().Get() - Time(1970,1,1).Get();
	
	idx.SetCount(tf_count);
	
	for(int i = 0; i < tf_count; i++) {
		Buffer& time_buf = time_bufs[i];
		
		int64 time = time_buf.GetCount() ? time_buf.Top() : 0;
		int shift = time_buf.GetCount() - 1;
		int tf_secs = sys.GetPeriod(i);

		// Sub-minute rows are NOT terminal-syncable (MT4 serves none) and their
		// series are owned by the class-B subm1 store/recorder (#28/#29) -- an
		// epoch-to-now 1-second grid march would only burn RAM on empty filler.
		if (tf_secs < 60)
			continue;

		while (time < now) {

			time += tf_secs; // periods table is seconds-based (2026-12-23)
			
			if (time > now)
				break;
			
			if (!SyncData(i, time, shift))
				continue;
			
			if (shift == time_buf.GetCount()) {
				int res = shift + 10000;
				res -= res % 10000;
				res += 10000;
				
				time_buf.Reserve(res);
				time_buf.SetCount(shift+1);
			}
		
			time_buf.Set(shift, time);
			
			while (idx[i].GetCount() < time_buf.GetCount())
				idx[i].Add(Time(1970,1,1) + time_buf.Get(idx[i].GetCount()));
		}
	}
	
}

bool DataBridgeCommon::SyncData(int tf, int64 time, int& shift) {
	System& sys = GetSystem();
	
	Time utc_time = Time(1970,1,1) + time;
	// The minute-only ASSERT(utc_time.second == 0) is gone: the grid must stay
	// valid once sub-minute TF rows arrive (mgr #29 phase 2).
	int wday = DayOfWeek(utc_time);
	if (wday == 6 || (wday == 0 && utc_time.hour < 21) || (wday == 5 && utc_time.hour >= 22))
		return false;
	
	int tf_secs = sys.GetPeriod(tf);
	bool is_phase = sys.IsPhaseTf(tf); // name-based: appended S rows are real TFs, not phases
	int phase = tf - PHASETF;
	
	Buffer& time_buf = time_bufs[tf];
	
	Time t;
	if (shift < 0) {
		shift = -1;
		t = Time(1970,1,1) + Config::start_time - tf_secs;
	} else {
		if (time_buf.IsEmpty())
			return false;
		shift = time_buf.GetCount() - 1;
		t = Time(1970,1,1) + time_buf.Top();
	}
	if (utc_time < t)
		return false;
	
	if (t < utc_time) {
		shift++;
		t += tf_secs;
		while (t < utc_time) {
			int wday = DayOfWeek(t);
			if ((!is_phase && !(wday == 6 || (wday == 0 && t.hour < 22) || (wday == 5 && t.hour >= 21))) || (is_phase && IsPhaseTime(phase, wday, t))) {
				int time = t.Get() - Time(1970,1,1).Get();
				
				int res = shift + 100000;
				res -= res % 100000;
				res += 100000;
				
				time_buf.Reserve(res);
				time_buf.SetCount(shift+1);
				time_buf.Set(shift, time);
				
				shift++;
			}
			t += tf_secs;
		}
	}
	else if (shift == -1) {
		shift++;
	}
	
	if (is_phase && !IsPhaseTime(phase, wday, t)) {
		if (shift == 0) shift = -1;
		return false;
	}
	
	return true;
}

bool DataBridgeCommon::IsPhaseTime(int phase, int wday, const Time& t) {
	if (wday == 6)
		return 0;
	if (t.minute != 0)
		return false;
	int exp_hour = 4 * (1 + phase);
	return t.hour == exp_hour;
}

}
