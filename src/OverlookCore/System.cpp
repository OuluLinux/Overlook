#include "Overlook.h"
#include "System.h"

namespace Overlook {







System::System() {
	allowed_symbols.Add("AUDCAD");
	allowed_symbols.Add("AUDJPY");
	allowed_symbols.Add("AUDNZD");
	allowed_symbols.Add("AUDUSD");
	allowed_symbols.Add("CADJPY");
	allowed_symbols.Add("CHFJPY");
	allowed_symbols.Add("EURCAD");
	allowed_symbols.Add("EURCHF");
	allowed_symbols.Add("EURGBP");
	allowed_symbols.Add("EURJPY");
	allowed_symbols.Add("EURUSD");
	allowed_symbols.Add("EURAUD");
	allowed_symbols.Add("GBPCHF");
	allowed_symbols.Add("GBPUSD");
	allowed_symbols.Add("GBPJPY");
	allowed_symbols.Add("NZDUSD");
	allowed_symbols.Add("USDCAD");
	allowed_symbols.Add("USDCHF");
	allowed_symbols.Add("USDJPY");
	allowed_symbols.Add("USDMXN");
	allowed_symbols.Add("USDTRY");
	
	/*allowed_symbols.Add("#CAT");
	allowed_symbols.Add("#BA");
	allowed_symbols.Add("#MMM");
	allowed_symbols.Add("#HD");*/

}

System::~System() {
	StopJobs();
	data.Clear();
	nndata.Clear();
}

namespace {

// Broker-state persistence for offline -import runs. The snapshot carries
// everything the engine needs locally from the terminal -- the symbol
// universe (spelled as the server spells it), the timeframe list and the
// account fields -- serialized through the existing Brokerage format, so
// there is no second cache format to keep in sync.
const char *MT_SNAPSHOT_FILE = "mt_snapshot.bin";

void StoreMtSnapshot(MetaTrader& mt) {
	String path = GetOverlookFile(MT_SNAPSHOT_FILE);
	FileOut out(path);
	if (!out.IsOpen()) {
		LOG("System: cannot save broker snapshot");
		return;
	}
	// Serialize the Brokerage base explicitly: MetaTrader::Serialize hides
	// (not chains) it and would store only addr/port.
	out % static_cast<Brokerage&>(mt);
	LOG("System: broker snapshot saved (" << mt.GetSymbolCount() << " symbols)");
}

bool RestoreMtSnapshot(MetaTrader& mt) {
	String file = GetOverlookFile(MT_SNAPSHOT_FILE);
	if (!FileExists(file))
		return false;
	FileIn in(file);
	if (!in.IsOpen())
		return false;
	in % static_cast<Brokerage&>(mt);
	// A snapshot without symbols cannot serve the import; treat it as absent.
	return mt.GetSymbolCount() > 0;
}

} // anonymous namespace

void System::Init() {

	MetaTrader& mt = GetMetaTrader();
	try {
		// NB: MetaTrader::Init returns !init_success -- NON-ZERO means the
		// connection FAILED, zero means success. Hence the misleading name.
		bool connect_failed = mt.Init(Config::arg_addr, Config::arg_port);
		if (!connect_failed) {
			// Persist the broker state so a later -import run can work with
			// the MT4 terminal down.
			StoreMtSnapshot(mt);
		}
		else if (Config::import_data && RestoreMtSnapshot(mt)) {
			// Offline import fallback: the snapshot supplies the symbol
			// universe, so caches can be built without a live terminal.
			LOG("System: MT4 unreachable -- restored broker snapshot for offline import");
		}
		else
			ASSERTUSER_(false, "Can't connect to MT4. Is MT4Connection script activated in MT4?");
	}
	catch (UserExc e) {
		throw e;
	}
	catch (Exc e) {
		throw e;
	}
	catch (...) {
		ASSERTUSER_(false, "Unknown error with MT4 connection.");
	}
	
	
	if (symbols.IsEmpty())
		FirstStart();
	else {
		if (mt.GetSymbolCount() != symbols.GetCount())
			throw UserExc("MT4 symbols changed. Remove cached data.");
		for(int i = 0; i < mt.GetSymbolCount(); i++) {
			const Symbol& s = mt.GetSymbol(i);
			if (s.name != symbols[i])
				throw UserExc("MT4 symbols changed. Remove cached data.");
		}
	}
	InitRegistry();
	
	
	for(int i = 0; i < CommonFactories().GetCount(); i++) {
		CommonFactories()[i].b()->Init();
	}
	
	
	#ifdef flagGUITASK
	jobs_tc.Set(10, THISBACK(PostProcessJobs));
	#else
	// CLI -import runs must NOT start the background job threads: they process
	// job cores concurrently with ExportToCache's CreateSingle/Process calls on
	// the shared data[sym][tf][factory] structures (whose ConnectCore/CreateCore
	// paths run outside core_queue_lock), which corrupts those vectors -- seen
	// as Vcont.h bounds asserts in debug and raw access violations in release.
	if (!Config::import_data) {
		jobs_running = true;
		jobs_stopped = false;
		Thread::Start(THISBACK(ProcessJobs));
	}
	else {
		// Keep the stop-wait in StopJobs() from blocking forever on a thread
		// that never started; jobs_stopped=true means "already idle".
		jobs_running = false;
		jobs_stopped = true;
	}
	#endif
	
}

void System::FirstStart() {
	MetaTrader& mt = GetMetaTrader();
	if (Config::import_data && mt.GetSymbolCount() == 0) {
		// Seconds-based table (2026-12-23): every period value is SECONDS.
		AddPeriod("M1", 60);
		AddPeriod("M5", 300);
		AddPeriod("M15", 900);
		AddPeriod("M30", 1800);
		AddPeriod("H1", 3600);
		AddPeriod("H4", 14400);
		AddPeriod("D1", 86400);
		AddPeriod("W1", 604800);
		AddPeriod("MN1", 2592000);
		// Mirror of the live table's sub-minute rows (appended last there too).
		// This fallback table already diverges from the live layout (no H12/
		// D1.N rows) -- pre-existing divergence; S placement stays consistent.
		AddPeriod("S1", 1);
		AddPeriod("S5", 5);
		AddPeriod("S15", 15);
		AddPeriod("S30", 30);
		return;
	}
	String pair1[4], pair2[4];
	/*
	Index<String> avoid_currencies;
	avoid_currencies.Add("SEK");
	avoid_currencies.Add("HKD");
	avoid_currencies.Add("SGD");
	avoid_currencies.Add("NOK");
	avoid_currencies.Add("MXN");
	avoid_currencies.Add("RUB");
	*/
	try {
		time_offset = mt.GetTimeOffset();
		
		
		// Add symbols and currencies
		for(int i = 0; i < mt.GetSymbolCount(); i++) {
			const Symbol& s = mt.GetSymbol(i);
			if (s.name.Left(6) == "EURUSD") {
				postfix = s.name.Mid(6);
			}
			AddSymbol(s.name);
			
			if (s.IsForex()) {
				String a = s.name.Left(3);
				String b = s.name.Mid(3,3);
				//if (avoid_currencies.Find(a) == -1 && avoid_currencies.Find(b) == -1)
				{
					sym_currencies[i].Add(currencies.FindAdd(a));
					sym_currencies[i].Add(currencies.FindAdd(b));
					currency_syms.GetAdd(a).Add(i);
					currency_syms.GetAdd(b).Add(i);
					currency_sym_dirs.GetAdd(a).Add(i);
					currency_sym_dirs.GetAdd(b).Add(-i-1);
				}
			}
			//ASSERTUSER_(allowed_symbols.Find(s.name) != -1, "Symbol " + s.name + " does not have long M1 data. Please hide all short data symbols in MT4. Read Readme.txt for usable symbols.");
		}
		normal_symbol_count = symbols.GetCount();
		
		for(int i = 0; i < currency_syms.GetCount(); i++) {
			const Index<int>& syms = currency_syms[i];
			if (syms.GetCount() >= 4) {
				major_currency_syms.Add(currency_syms.GetKey(i)) <<= syms;
				major_currencies.Add(i);
			}
		}
		
		AddNet("USD1").Set("EURUSD" + postfix, -1).Set("GBPUSD" + postfix, -1).Set("USDCHF" + postfix, +1);
		AddNet("USD2").Set("EURUSD" + postfix, -1).Set("GBPUSD" + postfix, -1).Set("USDCHF" + postfix, +1).Set("USDJPY" + postfix, +1).Set("USDCAD" + postfix, +1).Set("AUDUSD" + postfix, -1).Set("NZDUSD" + postfix, -1);
		AddNet("EUR1").Set("EURUSD" + postfix, +1).Set("EURGBP" + postfix, +1).Set("EURCHF" + postfix, +1);
		AddNet("EUR2").Set("EURUSD" + postfix, +1).Set("EURGBP" + postfix, +1).Set("EURCHF" + postfix, +1).Set("EURJPY" + postfix, +1).Set("EURCAD" + postfix, +1).Set("EURAUD" + postfix, +1).Set("EURNZD" + postfix, +1);
		AddNet("GBP1").Set("EURGBP" + postfix, -1).Set("GBPUSD" + postfix, +1).Set("GBPCHF" + postfix, +1);
		AddNet("GBP2").Set("EURGBP" + postfix, -1).Set("GBPUSD" + postfix, +1).Set("GBPCHF" + postfix, +1).Set("GBPJPY" + postfix, +1).Set("GBPCAD" + postfix, +1).Set("GBPAUD" + postfix, +1).Set("GBPNZD" + postfix, +1);
		AddNet("JPY1").Set("EURJPY" + postfix, -1).Set("USDJPY" + postfix, -1).Set("GBPJPY" + postfix, -1);
		AddNet("JPY2").Set("EURJPY" + postfix, -1).Set("USDJPY" + postfix, -1).Set("GBPJPY" + postfix, -1).Set("CHFJPY" + postfix, -1).Set("AUDJPY" + postfix, -1).Set("NZDJPY" + postfix, -1).Set("CADJPY" + postfix, -1);
		AddNet("CAD1").Set("USDCAD" + postfix, -1).Set("EURCAD" + postfix, -1).Set("GBPCAD" + postfix, -1);
		AddNet("CAD2").Set("USDCAD" + postfix, -1).Set("EURCAD" + postfix, -1).Set("GBPCAD" + postfix, -1).Set("CADCHF" + postfix, +1).Set("CADJPY" + postfix, +1).Set("NZDCAD" + postfix, -1).Set("AUDCAD" + postfix, -1);
		AddNet("AUD1").Set("EURAUD" + postfix, -1).Set("AUDUSD" + postfix, +1).Set("GBPAUD" + postfix, -1);
		AddNet("AUD2").Set("EURAUD" + postfix, -1).Set("AUDUSD" + postfix, +1).Set("GBPAUD" + postfix, -1).Set("AUDCHF" + postfix, +1).Set("AUDJPY" + postfix, +1).Set("AUDNZD" + postfix, +1).Set("AUDCAD" + postfix, +1);
		AddNet("NZD1").Set("NZDUSD" + postfix, +1).Set("EURNZD" + postfix, -1).Set("GBPNZD" + postfix, -1);
		AddNet("NZD2").Set("NZDUSD" + postfix, +1).Set("EURNZD" + postfix, -1).Set("GBPNZD" + postfix, -1).Set("NZDJPY" + postfix, +1).Set("NZDCAD" + postfix, +1).Set("AUDNZD" + postfix, -1);
		AddNet("CHF1").Set("USDCHF" + postfix, -1).Set("EURCHF" + postfix, -1).Set("GBPCHF" + postfix, -1);
		AddNet("CHF2").Set("USDCHF" + postfix, -1).Set("EURCHF" + postfix, -1).Set("GBPCHF" + postfix, -1).Set("CHFJPY" + postfix, +1).Set("CADCHF" + postfix, -1).Set("AUDCHF" + postfix, -1);

		for(int i = 0; i < nets.GetCount(); i++) {
			NetSetting& net = nets[i];
			for(int j = 0; j < net.symbols.GetCount(); j++)
				net.symbol_ids.Add(FindSymbol(net.symbols.GetKey(j)), net.symbols[j]);
		}
		
		
		// Find variants
		variants.SetCount(symbols.GetCount());
		for(int i = 0; i < mt.GetSymbolCount(); i++) {
			const Symbol& s = mt.GetSymbol(i);
			if (!s.IsForex()) continue;
			
			VariantList& vl = variants[i];
			
			String a = s.name.Left(3);
			String b = s.name.Mid(3,3);
			for(int j = 0; j < currencies.GetCount(); j++) {
				const String& cur = currencies[j];
				if (cur == a || cur == b) continue;
				
				pair1[0] = a + cur;
				pair1[1] = a + cur;
				pair1[2] = cur + a;
				pair1[3] = cur + a;
				
				pair2[0] = b + cur;
				pair2[1] = cur + b;
				pair2[2] = b + cur;
				pair2[3] = cur + b;
				
				for(int k = 0; k < 4; k++) {
					int p1 = symbols.Find(pair1[k]);
					int p2 = symbols.Find(pair2[k]);
					if (p1 != -1 && p2 != -1) {
						VariantSymbol& vs = vl.symbols.Add();
						vs.math = k;
						vs.pair1 = pair1[k];
						vs.pair2 = pair2[k];
						vs.p1 = p1;
						vs.p2 = p2;
						
						vl.dependencies.FindAdd(p1);
						vl.dependencies.FindAdd(p2);
					}
				}
			}
		}
		
		
		
		// Add periods -- seconds-based table (2026-12-23). The ONE explicit
		// minutes->seconds conversion lives here at the broker boundary:
		// GetTimeframeMinutes() is MT-native (MQL Period() domain), everything
		// downstream is seconds. Names and order unchanged from the minute era
		// so existing cache indices stay valid; sub-minute rows (S1..S30) arrive
		// with the GUI timeframe wiring (mgr #29 phase 2) -- inserting them now
		// would shift every tf index and invalidate all corecaches.
		ASSERT(mt.GetTimeframeMinutes(0) == 1);
		for(int i = 0; i < mt.GetTimeframeCount(); i++)
			AddPeriod(mt.GetTimeframeString(i), mt.GetTimeframeMinutes(i) * 60);
		AddPeriod("H12", 12*60);
		for(int i = 0; i < 5; i++)
			AddPeriod("D1." + IntStr(i+2), 60);
		// Sub-minute rows APPENDED last (mgr #29 phase 2, 2026-12-23): existing
		// cache dirs key off the tf INDEX, so appending keeps every current
		// index -- and every existing corecache -- valid. Values are SECONDS
		// like the rest of the table. Phase guards use System::IsPhaseTf (name
		// based) precisely so these high indices are never read as D1.N phases.
		AddPeriod("S1", 1);
		AddPeriod("S5", 5);
		AddPeriod("S15", 15);
		AddPeriod("S30", 30);
		
		
		
		int sym_count = symbols.GetCount();
		int tf_count = periods.GetCount();
	
		if (sym_count == 0) throw DataExc();
		if (tf_count == 0)  throw DataExc();
	}
	catch (UserExc e) {
		throw e;
	}
	catch (Exc e) {
		throw e;
	}
	catch (...) {
		ASSERTUSER_(false, "Unknown error with MT4 connection.");
	}
	
	spread_points.SetCount(symbols.GetCount(), 0);
		
	for(int i = 0; i < symbols.GetCount(); i++) {
		if (i < mt.GetSymbolCount())
			spread_points[i] = mt.GetSymbol(i).point * 3;
		else
			spread_points[i] = 0.0003;
	}
	
}

void System::Deinit() {
	StopJobs();
	
	for(int i = 0; i < CommonFactories().GetCount(); i++) {
		RLOG("Overlook::RefreshCommon start " << i);
		CommonFactories()[i].b()->Deinit();
	}
}

void System::AddPeriod(String nice_str, int period) {
	// The old rule "first period must be M1 == 1" pinned the table to minute
	// units. Since 2026-12-23 the table is seconds-based (first row is usually
	// M1 == 60); only a sane positive value is required. Nothing reads periods[0].
	if (period <= 0)
		throw DataExc();
	
	period_strings.Add(nice_str);
	periods.Add(period);
}

void System::AddSymbol(String sym) {
	ASSERT(symbols.Find(sym) == -1); // no duplicates
	symbols.Add(sym);
	signals.Add(0);
	sym_currencies.Add();
	
	if (data.GetCount() < symbols.GetCount()) {
		data.SetCount(symbols.GetCount());
		for(int i = 0; i < data.GetCount(); i++) {
			data[i].SetCount(periods.GetCount());
			for(int j = 0; j < periods.GetCount(); j++)
				data[i][j].SetCount(regs.GetCount());
		}
	}
}

void System::AddCustomCore(const String& name, CoreFactoryPtr f, CoreFactoryPtr singlef) {
	CoreFactories().Add(CoreSystem(name, f, singlef));
}

void System::AddCustomScriptCore(const String& name, ScriptCoreFactoryPtr f, ScriptCoreFactoryPtr singlef) {
	ScriptCoreFactories().Add(ScriptCoreSystem(name, f, singlef));
}

}
