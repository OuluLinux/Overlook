#ifndef _Overlook_AriaScraper_h_
#define _Overlook_AriaScraper_h_

#include <Aria/Aria.h>

namespace Overlook {

class AriaCommon : public Common {
	Aria aria;
	One<ForexScraper> scraper;
	Time last_scrape = Null;
	Time last_cal_scrape = Null;
	bool running = false;
	bool stopped = true;
	Mutex lock;

public:
	typedef AriaCommon CLASSNAME;
	AriaCommon();
	~AriaCommon();

	virtual void Init();
	virtual void Start();
	
	void ScrapeThread();
	void Stop();

	const ForexManager& GetForexManager() const { return scraper->GetManager(); }
	
	void LoadThis() { LoadFromFile(*this, GetOverlookFile("AriaScraper.bin")); }
	void StoreThis() { StoreToFile(*this, GetOverlookFile("AriaScraper.bin")); }

	void Serialize(Stream& s) {
		// Scraper's manager has its own store/load, but we can serialize here if needed
		if(scraper) scraper->GetManager().Serialize(s);
		s % last_cal_scrape;
	}
};

inline AriaCommon& GetAriaCommon() { return GetSystem().GetCommon<AriaCommon>(); }

#ifdef flagGUI
class AriaCtrl : public CommonCtrl {
	ArrayCtrl rates;
public:
	typedef AriaCtrl CLASSNAME;
	AriaCtrl();
	virtual void Data();
};
#endif

}

#endif
