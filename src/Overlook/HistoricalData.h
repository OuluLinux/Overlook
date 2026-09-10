#ifndef _Overlook_HistoricalData_h_
#define _Overlook_HistoricalData_h_

#include "Common.h"

namespace Overlook {

class HistoricalDataImport {
	struct Tick : Moveable<Tick> {
		Time t;
		double o, h, l, c;
		int v;
	};

	struct SymbolData {
		String name;
		Vector<Tick> ticks;
	};

	Vector<SymbolData> all_data;
	Index<Time> master_timeline;

public:
	void Import();
	void ProcessZip(String path);
	void BuildMasterTimeline();
	void ExportToCache();
};

}

#endif
