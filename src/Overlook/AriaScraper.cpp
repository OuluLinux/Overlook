#include "Overlook.h"
#include "AriaScraper.h"

namespace Overlook {

AriaCommon::AriaCommon() {
	scraper = new ForexScraper(aria.GetNavigator(), aria.GetSiteManager());
}

AriaCommon::~AriaCommon() {
	Stop();
}

void AriaCommon::Init() {
	LoadThis();
	scraper->Load();
}

void AriaCommon::Start() {
	if(running) return;
	running = true;
	stopped = false;
	Thread::Start(THISBACK(ScrapeThread));
}

void AriaCommon::Stop() {
	running = false;
	while(!stopped) Sleep(100);
}

void AriaCommon::ScrapeThread() {
	while(running && !Thread::IsShutdownThreads()) {
		Time now = GetUtcTime();
		bool changed = false;
		if(IsNull(last_scrape) || now - last_scrape >= 60) {
			try {
				Cout() << "AriaCommon: Starting minute scrape...\n";
				scraper->ScrapeFFRates();
				// Also update trades occasionally
				static int trades_counter = 0;
				if(trades_counter++ % 5 == 0) scraper->ScrapeFFTrades();
				
				last_scrape = now;
				scraper->Store();
				changed = true;
			} catch(const std::exception& e) {
				Cout() << "AriaCommon: Scrape error: " << e.what() << "\n";
			} catch(...) {
				Cout() << "AriaCommon: Unknown scrape error\n";
			}
		}
		
		if(IsNull(last_cal_scrape) || now - last_cal_scrape >= 6*3600) {
			try {
				Cout() << "AriaCommon: Starting FF calendar scrape...\n";
				for(int i = 0; i <= 7; i++) {
					scraper->ScrapeFFCalendar(i);
				}
				last_cal_scrape = now;
				scraper->Store();
				changed = true;
			} catch(const std::exception& e) {
				Cout() << "AriaCommon: Calendar scrape error: " << e.what() << "\n";
			} catch(...) {
				Cout() << "AriaCommon: Unknown calendar scrape error\n";
			}
		}
		
		if(changed) {
			StoreThis();
		}
		
		Sleep(5000);
	}
	stopped = true;
}

#ifdef flagGUI
AriaCtrl::AriaCtrl() {
	Add(rates.SizePos());
	rates.AddColumn("Symbol");
	rates.AddColumn("Bid");
	rates.AddColumn("Ask");
	rates.AddColumn("Updated");
}

void AriaCtrl::Data() {
	AriaCommon& ac = GetAriaCommon();
	const ForexManager& fm = ac.GetForexManager();
	
	int row = 0;
	for(int i = 0; i < fm.rates.GetCount(); i++) {
		const ForexRate& r = fm.rates[i];
		rates.Set(row, 0, r.symbol);
		rates.Set(row, 1, r.bid);
		rates.Set(row, 2, r.ask);
		rates.Set(row, 3, r.updated);
		row++;
	}
	rates.SetCount(row);
}
#endif

}