#ifndef _Overlook_HistoricalData_h_
#define _Overlook_HistoricalData_h_

#include "Common.h"

namespace Overlook {

class HistoricalDataImport {
public:
	struct Tick : Moveable<Tick> {
		Time t;
		double o, h, l, c;
		int v;
	};

	struct SymbolData {
		String name;
		Vector<Tick> ticks;
	};

private:
	Array<SymbolData> all_data;
	Index<Time> master_timeline;

public:
	void Import();
	void ProcessZip(String path);
	void BuildMasterTimeline();
	void ExportToCache();
};

// Downloads free M1 bar zips from histdata.com into data/<SYMBOL>/ so that
// HistoricalDataImport can consume them. Replaces the deprecated Python/gdown
// (Google Drive mirror) flow. Protocol verified live 2026-12-20:
//   GET  .../download-free-forex-historical-data/?/metatrader/1-minute-bar-quotes/<SYM>/<YEAR>
//        -> page contains <form id="file_down" action="/get.php"> with hidden fields
//          tk (per-page token), date, datemonth, platform=MT, timeframe=M1, fxpair
//   POST https://www.histdata.com/get.php  (form-urlencoded body from those fields)
//        REQUIRES Referer = the year page URL and a browser User-Agent; without
//        Referer the server answers 200 with an empty body. No cookies needed.
//        Response: application/octet-stream zip HISTDATA_COM_MT_<SYM>_M1<YEAR>.zip
// Outcome categories for one DownloadYear call. HIST_DL_UNAVAILABLE means the
// server does not offer that year at all (the year page carries no download
// form) -- a fact about histdata.com, not a download failure; it is counted
// separately so genuine failures stay visible in the sweep summary.
enum HistDlResult { HIST_DL_SAVED, HIST_DL_SKIPPED, HIST_DL_UNAVAILABLE, HIST_DL_FAILED };

class HistDataDownloader {
	String filter_symbols; // comma-separated subset; empty = System::allowed_symbols

public:
	void DownloadAll();
	HistDlResult DownloadYear(const String& sym, int year);
	Vector<int> ListYears(const String& sym);

	void SetFilter(const String& csv) {filter_symbols = csv;}
};

}

#endif
