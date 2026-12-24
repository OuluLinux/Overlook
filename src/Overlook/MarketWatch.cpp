#include "Overlook.h"

namespace Overlook {

// ============================================================================
// MT4-style Market Watch row colours (Seppo GUI task, 2026-12-24).
//
// Mechanism: ArrayCtrl::SetLineColor(row, c) -- the fork's per-row Paper
// override (Ctrl/Lib/ArrayCtrl.cpp: SetLineColor -> array[i].paper, consumed
// by GetCellInfo). Whole-row background like the MT4 terminal; ink/font left
// untouched per Seppo ("no font color change necessary"). Pass Null to reset
// a row to the even/odd default.
//
// Group table transcribed from the live Weltrade terminal Market Watch
// (clipboard evidence, 2026-12-24): four colour groups over the _i-symbol
// set plus a second profile set (majors / USDHKD / indices / equities).
// Category fallbacks cover metals & energies for any suffix variant;
// unknown symbols stay on the default paper. Crypto (BCH/BTC/DASH/ETH...)
// carried no group colour in the source terminal -> deliberately uncoloured.
// ============================================================================

static Color MarketWatchGroupColor(const String& sym) {
	// -- exact groups, _i (retail) set --
	// #87ceeb sky blue
	if (sym == "AUDJPY_i" || sym == "AUDNZD_i" || sym == "CADJPY_i" ||
	    sym == "CHFJPY_i" || sym == "EURCAD_i"  || sym == "GBPNZD_i")
		return Color(0x87, 0xce, 0xeb);
	// #add8e6 light blue
	if (sym == "AUDUSD_i" || sym == "EURCHF_i" || sym == "EURGBP_i" ||
	    sym == "EURJPY_i" || sym == "EURUSD_i")
		return Color(0xad, 0xd8, 0xe6);
	// -- category fallbacks (prefix match covers any suffix variant) --
	if (sym.Mid(0, 3) == "XAU" || sym.Mid(0, 3) == "XAG" ||
	    sym.Mid(0, 3) == "XPD" || sym.Mid(0, 3) == "XPT")
		return Color(0xff, 0xde, 0xad);   // #ffdead navajo white -- metals
	if (sym.Mid(0, 3) == "XBR" || sym.Mid(0, 3) == "XTI" ||
	    sym.Mid(0, 3) == "WTI" || sym.Mid(0, 3) == "CRE")
		return Color(0xff, 0xff, 0xe0);   // #ffffe0 light yellow -- energy

	// -- exact groups, second profile (index/equity terminal) --
	// #e0f3fe pale blue -- majors
	if (sym == "EURUSD" || sym == "GBPUSD" || sym == "USDJPY" ||
	    sym == "USDCHF" || sym == "AUDUSD")
		return Color(0xe0, 0xf3, 0xfe);
	// #d3ffd2 pale green
	if (sym == "USDHKD")
		return Color(0xd3, 0xff, 0xd2);
	// #fffafa snow -- indices
	if (sym == "AXJAUD" || sym == "DJIUSD" || sym == "F40EUR" ||
	    sym == "FTSGBP" || sym == "GEREUR" || sym == "HSIHKD" ||
	    sym == "IBXEUR" || sym == "IT4EUR" || sym == "NDXUSD" ||
	    sym == "SPXUSD" || sym == "SSMCHF" || sym == "STXEUR" ||
	    sym == "AEXEUR" || sym == "JPXJPY")
		return Color(0xff, 0xfa, 0xfa);
	// #fffff0 ivory -- equities (as transcribed; the source paste elided
	// the middle of this group with "...", so unlisted tickers stay default)
	if (sym == "Activision" || sym == "Adobe" || sym == "Alibaba" ||
	    sym == "Alphabet" || sym == "Amazon" || sym == "AmericanEx" ||
	    sym == "Apple" || sym == "BCOM" || sym == "BNP" || sym == "BOA" ||
	    sym == "BankAmerica" || sym == "Boeing" || sym == "CCB" ||
	    sym == "Citigroup" || sym == "Coca-Cola" || sym == "Commerzbank" ||
	    sym == "DeltaAirL" || sym == "DeutcheBank" || sym == "DeutscheBnk" ||
	    sym == "Disney" || sym == "ExxonMobil" || sym == "Facebook" ||
	    sym == "Goldmans" || sym == "HSE" || sym == "EA" || sym == "IBM" ||
	    sym == "ICBC" || sym == "Intel")
		return Color(0xff, 0xff, 0xf0);
	return Null;   // no group -> even/odd default paper
}


// ---- Column-visibility persistence (G3) ----
// Same deliberately dumb key=value shape as the G2 chart-theme file: lines of
// "name=int" in tmp\marketwatch.ini next to the other runtime state. Unknown or
// corrupt files fall back to the compiled-in defaults (all three OFF, matching
// the user-stated MT4 default of Symbol/Bid/Ask only).

MarketWatch::MarketWatch(Overlook* olook) : olook(olook) {

	Add(list.VSizePos().HSizePos());

	// Model column order (panel.marketWatch mw.col.*): Symbol | Bid | Ask |
	// Spread | High | Low | Time. The hidden index column stays last (position 7)
	// exactly like before -- Data()/OpenChart map cursor -> symbol id through it.
	list.AddColumn("Symbol");
	list.AddColumn("Bid");
	list.AddColumn("Ask");
	list.AddColumn(col_spread, "Spread");
	list.AddColumn(col_high, "High");
	list.AddColumn(col_low, "Low");
	list.AddColumn(col_time, "Time");
	list.AddIndex(sym_id);
	list.ColumnWidths("3 2 2 1 2 2 2");

	list.WhenLeftDouble = THISBACK(OpenChart);
	list.WhenRightDown = THISBACK(RightDown);

	LoadColumnPrefs();          // restores toggles from tmp\marketwatch.ini
	ApplyColumnVisibility();    // hides the tabs (+ their zero-width cells) as configured

	PostRefreshData();
}

void MarketWatch::LoadColumnPrefs() {
	show_spread = show_high_low = show_time = false;   // safe defaults first
	String s = LoadFile(GetOverlookFile("marketwatch.ini"));
	Vector<String> lines = Split(s, '\n');
	for(int i = 0; i < lines.GetCount(); i++) {
		int eq = lines[i].Find('=');
		if (eq <= 0) continue;
		String k = lines[i].Left(eq), v = lines[i].Mid(eq + 1);
		if (k == "spread")    show_spread    = Atoi(v) != 0;
		else if (k == "highlow") show_high_low = Atoi(v) != 0;
		else if (k == "time") show_time      = Atoi(v) != 0;
	}
}

void MarketWatch::StoreColumnPrefs() {
	FileOut f(GetOverlookFile("marketwatch.ini"));
	if (!f) return;
	f << "spread=" << (show_spread ? 1 : 0) << "\n";
	f << "highlow=" << (show_high_low ? 1 : 0) << "\n";
	f << "time=" << (show_time ? 1 : 0) << "\n";
}

// Hiding a header tab gives it a zero-width rect (HeaderCtrl::ReCompute skips
// invisible tabs), and ArrayCtrl::SyncColumnsPos mirrors that into column_width,
// so the cells collapse with the header -- one call drives both.
void MarketWatch::ApplyColumnVisibility() {
	list.HeaderTab(col_spread).Show(show_spread);
	list.HeaderTab(col_high).Show(show_high_low);
	list.HeaderTab(col_low).Show(show_high_low);
	list.HeaderTab(col_time).Show(show_time);
	Refresh();
}

void MarketWatch::MenuToggleSpread() {
	show_spread = !show_spread;
	StoreColumnPrefs();
	ApplyColumnVisibility();
}

void MarketWatch::MenuToggleHighLow() {
	show_high_low = !show_high_low;
	StoreColumnPrefs();
	ApplyColumnVisibility();
}

void MarketWatch::MenuToggleTime() {
	show_time = !show_time;
	StoreColumnPrefs();
	ApplyColumnVisibility();
}

void MarketWatch::Data() {
	System& sys = GetSystem();
	MetaTrader& mt = GetMetaTrader();
	int count = sys.GetSymbolCount();
	int mtcount = mt.GetSymbolCount();
	for(int i = 0; i < count; i++) {
		const String& sym = sys.GetSymbol(i);
		list.Set(i, 0, sym);
		if (i < mtcount) {
			const Price& p = mt.GetAskBid()[i];
			list.Set(i, 1, p.bid);
			list.Set(i, 2, p.ask);

			// Spread in points: Ask-Bid divided by the symbol's point size. The
			// Symbol struct caches point (libmt _GetSymbols), so this costs no wire
			// traffic; degenerate point falls back to a forex-typical 0.0001.
			double point = mt.GetSymbol(i).point;
			if (point <= 0.0) point = 0.0001;
			list.Set(i, 3, (int)((p.ask - p.bid) / point + 0.5));

			// Daily high/low, accumulated locally from observed quotes (no cached
			// SYMBOL_BIDHIGH/BIDLOW exists in libmt). Reset on calendar-day change
			// of the quote timestamps -- matches MT4's "today's extremes" semantics
			// once a full day has been observed since startup.
			int q = -1;
			if (!IsNull(p.time) && p.bid > 0.0) {
				if (p.time.year != day_year || p.time.month != day_month || p.time.day != day_day) {
					day_year = p.time.year; day_month = p.time.month; day_day = p.time.day;
					ext_key.Clear();
					ext_hi.Clear();
					ext_lo.Clear();
				}
				q = ext_key.Find(sym);
				if (q < 0) {
					q = ext_key.FindAdd(sym);   // new symbol today: seed with first observed bid
					ext_hi.Add(p.bid);
					ext_lo.Add(p.bid);
				}
				else {
					if (p.bid > ext_hi[q]) ext_hi.Set(q, p.bid);
					if (p.bid < ext_lo[q]) ext_lo.Set(q, p.bid);
				}
			}
			if (q >= 0) {
				list.Set(i, 4, ext_hi[q]);
				list.Set(i, 5, ext_lo[q]);
			}

			// Time column: last quote timestamp, HH:MM:SS (model shows server clock time).
			if (!IsNull(p.time))
				list.Set(i, 6, Format("%02d:%02d:%02d", (int)p.time.hour, (int)p.time.minute, (int)p.time.second));
		}
		list.Set(i, 7, i);   // hidden symbol-id column (was position 3 pre-G3)
		list.SetLineColor(i, MarketWatchGroupColor(sym));   // MT4-style group paper; Null resets
	}
	//list.SetSortColumn(0);
}

void MarketWatch::OpenChart() {
	int i = list.GetCursor();
	if (i < 0) return;
	i = list.Get(i, 7);   // hidden symbol-id column; moved 3 -> 7 by the G3 columns
	WhenOpenChart(i);
}

// Model surface menu.marketWatchContext (v0.7, 19 rows incl. separators):
// working entries keep behavior; counterpart-less ones are DISABLED/inert stubs
// per the menubar-stub directive. Accelerators from the capture (F9, Space,
// Alt+B, Delete, Ctrl+U, F10) are intentionally NOT bound yet -- same policy as
// G1 (accels land with the behaviors they trigger).
void MarketWatch::LocalMenu(Bar& bar) {
	bar.Add(true, "New Order", THISBACK(MenuNewOrder));
	bar.Add(true, "Chart Window", [=] {olook->OpenChart(list.GetCursor());});
	bar.Add(false, "Tick Chart", Callback());        // inert stub: tick-chart view (mw.tab.tickChart) not built
	bar.Add(false, "Depth Of Market", Callback());   // inert stub: DOM window not modeled
	bar.Add(true, "Specification", THISBACK(MenuSpecification));
	bar.Separator();
	bar.Add(false, "Hide", Callback());              // inert stub: visibility filtering not implemented
	bar.Add(false, "Hide All", Callback());
	bar.Add(false, "Show All", Callback());
	bar.Add(false, "Symbols", Callback());           // inert stub: symbols dialog not modeled
	bar.Sub(true, "Sets", [](Bar& b) {               // model submenu contents unknown -- placeholder only
		b.Add(false, "(not captured)", Callback());
	});
	bar.Separator();
	bar.Add(true, "Spread", THISBACK(MenuToggleSpread)).Check(show_spread);
	bar.Add(true, "High/Low", THISBACK(MenuToggleHighLow)).Check(show_high_low);
	bar.Add(true, "Time", THISBACK(MenuToggleTime)).Check(show_time);
	bar.Add(false, "Auto Arrange", Callback());      // inert stub: no panel arrangement behavior yet
	bar.Add(false, "Grid", Callback());              // inert stub: grid toggle not implemented
	bar.Separator();
	bar.Add(false, "Popup Prices", Callback());      // inert stub: cursor price overlay not implemented
}

void MarketWatch::MenuNewOrder() {
	int sym = list.GetCursor();
	
	NewOrderWindow win;
	win.Init(sym);
	win.Run();
	
}

void MarketWatch::MenuSpecification() {
	int sym = list.GetCursor();
	
	Specification spec;
	spec.Init(sym);
	spec.Run();
	
}

}
