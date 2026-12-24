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


MarketWatch::MarketWatch(Overlook* olook) : olook(olook) {
	
	Add(list.VSizePos().HSizePos());
	
	list.AddColumn("Symbol");
	list.AddColumn("Bid");
	list.AddColumn("Ask");
	list.AddIndex(sym_id);
	list.ColumnWidths("3 2 2");
	
	list.WhenLeftDouble = THISBACK(OpenChart);
	list.WhenRightDown = THISBACK(RightDown);
	
	PostRefreshData();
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
		}
		list.Set(i, 3, i);
		list.SetLineColor(i, MarketWatchGroupColor(sym));   // MT4-style group paper; Null resets
	}
	//list.SetSortColumn(0);
}

void MarketWatch::OpenChart() {
	int i = list.GetCursor();
	if (i < 0) return;
	i = list.Get(i, 3);
	WhenOpenChart(i);
}

void MarketWatch::LocalMenu(Bar& bar) {
	bar.Add("New Order", THISBACK(MenuNewOrder));
	bar.Add("Chart Window", [=] {olook->OpenChart(list.GetCursor());});
	bar.Add("Specification", THISBACK(MenuSpecification));
	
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
