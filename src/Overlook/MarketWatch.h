#ifndef _Overlook_MarketWatch_h_
#define _Overlook_MarketWatch_h_

#include <CtrlLib/CtrlLib.h>
using namespace Upp;


namespace Overlook {

class Overlook;

// Ctrl for current prices and events of market
//
// G3 (2026-12-24) extends the panel to the MT4 model v0.7 column set
// (panel.marketWatch: Symbol | Bid | Ask | Spread | High | Low | Time) and the
// context-menu column toggles (menu.marketWatchContext mwc.spread / mwc.highLow
// / mwc.time). Counterpart-less context entries (Tick Chart, Depth Of Market,
// Hide/Hide All/Show All, Symbols, Sets, Auto Arrange, Grid, Popup Prices) are
// present as DISABLED/inert stubs per the menubar-stub directive -- captured
// evidence wins, behavior deferred.
class MarketWatch : public ParentCtrl {

	// Vars
	CtrlCallbacks<ArrayCtrl> list;
	Overlook* olook;
	Id sym_id;

	// Column Ids for the toggleable trio (model: Spread is one toggle; High and
	// Low share the single "High/Low" toggle, matching MT4).
	Id col_spread, col_high, col_low, col_time;

	// Toggle states. Defaults OFF mirror the user-stated terminal default
	// ("by default Market Watch shows only Symbol/Bid/Ask" -- panel-market-watch.xml);
	// persisted overrides live in tmp\marketwatch.ini.
	bool show_spread = false, show_high_low = false, show_time = false;

	// Session (daily) high/low accumulated locally from incoming quotes.
	// libmt caches no SYMBOL_BIDHIGH/BIDLOW (Brokerage.cpp returns 0 for both),
	// so extremes grow as ticks arrive and reset at the calendar-day change of
	// the quote timestamps; before the first quote of a day the cells stay empty.
	// NOTE: this fork ships NO Map<> template (see OverlookCore/CodecSPI.cpp:346),
	// hence the Index-for-keys + parallel-value-vectors arrangement.
	Index<String>  ext_key;      // symbol names covered by ext_hi / ext_lo
	Vector<double> ext_hi, ext_lo;
	int  day_year = 0, day_month = 0, day_day = 0;   // day of the current sample set

	void LoadColumnPrefs();
	void StoreColumnPrefs();

public:


	// Ctors
	typedef MarketWatch CLASSNAME;
	MarketWatch(Overlook* olook);


	// Main funcs
	void Data();
	void PostRefreshData() {PostCallback(THISBACK(Data));}
	void OpenChart();
	virtual void RightDown(Point, dword) {MenuBar::Execute(THISBACK(LocalMenu));}
	void LocalMenu(Bar& bar);
	void MenuNewOrder();
	void MenuSpecification();
	void MenuToggleSpread();
	void MenuToggleHighLow();
	void MenuToggleTime();
	void ApplyColumnVisibility();
	
	
	// Get funcs
	int GetSelectedSymbol() {return list.GetCursor();}
	
	// Public vars
	Callback1<int> WhenOpenChart;
	
};

}

#endif
