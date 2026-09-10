#include "Overlook.h"
#include <plugin/zip/zip.h>

namespace Overlook {

void HistoricalDataImport::Import() {
	String data_dir = AppendFileName(GetCurrentDirectory(), "data");
	FindFile ff(AppendFileName(data_dir, "*"));
	while (ff) {
		if (ff.IsFolder()) {
			String sym_name = ff.GetName();
			String sym_dir = ff.GetPath();
			
			FindFile fzip(AppendFileName(sym_dir, "*.zip"));
			while (fzip) {
				ProcessZip(fzip.GetPath());
				fzip.Next();
			}
		}
		ff.Next();
	}
	
	BuildMasterTimeline();
	ExportToCache();
}

void HistoricalDataImport::ProcessZip(String path) {
	FileUnZip unzip(path);
	while (unzip) {
		String filename = unzip.ReadFile();
		if (GetFileExt(filename) == ".csv") {
			String content = unzip.GetContent();
			String sym_name = GetFileTitle(filename);
			// sym_name is like DAT_ASCII_AUDCAD_M1_2007
			// Extract AUDCAD
			int first_underscore = sym_name.Find('_', 0);
			int second_underscore = sym_name.Find('_', first_underscore + 1);
			int third_underscore = sym_name.Find('_', second_underscore + 1);
			String sym = sym_name.Mid(second_underscore + 1, third_underscore - second_underscore - 1);
			
			SymbolData* sd = nullptr;
			for (int i = 0; i < all_data.GetCount(); i++) {
				if (all_data[i].name == sym) {
					sd = &all_data[i];
					break;
				}
			}
			if (!sd) {
				sd = &all_data.Add();
				sd->name = sym;
			}
			
			StringStream ss(content);
			while (!ss.IsEof()) {
				String line = ss.GetLine();
				if (line.IsEmpty()) continue;
				
				// 20070930 170000;0.883200;0.883200;0.883200;0.883200;0
				Vector<String> parts = Split(line, ';');
				if (parts.GetCount() < 5) continue;
				
				Tick& t = sd->ticks.Add();
				String ts = parts[0];
				t.t = Time(ScanInt(ts.Left(4)), ScanInt(ts.Mid(4, 2)), ScanInt(ts.Mid(6, 2)),
						   ScanInt(ts.Mid(9, 2)), ScanInt(ts.Mid(11, 2)), ScanInt(ts.Mid(13, 2)));
				t.o = ScanDouble(parts[1]);
				t.h = ScanDouble(parts[2]);
				t.l = ScanDouble(parts[3]);
				t.c = ScanDouble(parts[4]);
				t.v = parts.GetCount() > 5 ? ScanInt(parts[5]) : 0;
			}
		}
		unzip.Next();
	}
}

void HistoricalDataImport::BuildMasterTimeline() {
	Index<Time> timeline;
	for (const auto& sd : all_data) {
		for (const auto& tick : sd.ticks) {
			timeline.FindAdd(tick.t);
		}
	}
	
	Vector<Time> sorted_timeline = timeline.PickKeys();
	Sort(sorted_timeline);
	
	master_timeline.Clear();
	for (const auto& t : sorted_timeline) {
		master_timeline.Add(t);
	}
}

void HistoricalDataImport::ExportToCache() {
	System& sys = GetSystem();
	
	for (int i = 0; i < all_data.GetCount(); i++) {
		const SymbolData& sd = all_data[i];
		int sym_id = sys.FindSymbol(sd.name);
		if (sym_id == -1) {
			// Try adding it if it's an allowed symbol
			sys.AddSymbol(sd.name);
			sym_id = sys.FindSymbol(sd.name);
		}
		
		// Create a DataBridge core for this symbol at M1 (tf=0)
		Core* db = sys.CreateSingle(0, sym_id, 0);
		if (!db) continue;
		
		Output& out = db->GetOutput(0);
		Buffer& open_buf = out.buffers[0];
		Buffer& low_buf  = out.buffers[1];
		Buffer& high_buf = out.buffers[2];
		Buffer& vol_buf  = out.buffers[3];
		Buffer& time_buf = out.buffers[4];
		Buffer& new_buf  = out.buffers[5];
		
		open_buf.SetCount(master_timeline.GetCount());
		low_buf.SetCount(master_timeline.GetCount());
		high_buf.SetCount(master_timeline.GetCount());
		vol_buf.SetCount(master_timeline.GetCount());
		time_buf.SetCount(master_timeline.GetCount());
		new_buf.SetCount(master_timeline.GetCount());
		
		int tick_idx = 0;
		double last_o = 0, last_l = 0, last_h = 0, last_v = 0;
		bool first = true;
		
		for (int j = 0; j < master_timeline.GetCount(); j++) {
			Time t = master_timeline[j];
			bool is_new = false;
			
			if (tick_idx < sd.ticks.GetCount() && sd.ticks[tick_idx].t == t) {
				const Tick& tick = sd.ticks[tick_idx];
				last_o = tick.o;
				last_l = tick.l;
				last_h = tick.h;
				last_v = tick.v;
				tick_idx++;
				is_new = true;
				first = false;
			}
			
			if (first) {
				// Search forward for the first available data
				if (tick_idx < sd.ticks.GetCount()) {
					const Tick& tick = sd.ticks[tick_idx];
					last_o = tick.o;
					last_l = tick.l;
					last_h = tick.h;
					last_v = 0; // volume is 0 until actual data
				}
			}
			
			open_buf.Set(j, last_o);
			low_buf.Set(j, last_l);
			high_buf.Set(j, last_h);
			vol_buf.Set(j, last_v);
			time_buf.Set(j, t.Get() - Time(1970, 1, 1).Get());
			new_buf.Set(j, is_new ? 1.0 : 0.0);
		}
		
		db->StoreCache();
	}
}

}
