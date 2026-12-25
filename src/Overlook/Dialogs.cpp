#include "Overlook.h"

namespace Overlook {

Callback NewOrderWindow::WhenOrdersChanged;

NewOrderWindow::NewOrderWindow() {
	Size dsz = diag.GetSize();
	Size msz = me.GetSize();
	
	SetRect(0,0, dsz.cx, dsz.cy + msz.cy);
	
	Add(diag.LeftPos(0, dsz.cx).TopPos(0, dsz.cy));
	Add(me  .LeftPos(0, msz.cx).TopPos(dsz.cy, msz.cy));
	Add(po  .LeftPos(0, msz.cx).TopPos(dsz.cy, msz.cy));
	Add(mod .LeftPos(0, msz.cx).TopPos(dsz.cy, msz.cy));
	Add(modp.LeftPos(0, msz.cx).TopPos(dsz.cy, msz.cy));
	Add(err .LeftPos(0, msz.cx).TopPos(dsz.cy, msz.cy));
	
	diag.symlist.WhenAction = THISBACK(Data);
	diag.type.WhenAction = THISBACK(SetTypeView);
	
	SetView(VIEW_MARKETEXECUTION);
	Title("Order");
}

void NewOrderWindow::Init(int id) {
	MetaTrader& mt = GetMetaTrader();
	
	for(int i = 0; i < mt.GetSymbolCount(); i++) {
		diag.symlist.Add(mt.GetSymbol(i).name + ", " + mt.GetSymbol(i).description);
	}
	if (id < 0 || id >= diag.symlist.GetCount()) return;
	
	diag.symlist.SetIndex(id);
	
	diag.volume.SetData(0.01);
	
	diag.stoploss.SetData(0);
	diag.takeprofit.SetData(0);
	
	diag.type.Add("Market Execution");
	diag.type.Add("Pending Order");
	
	diag.type.SetIndex(0);
	
	
	me.buy.WhenAction  = THISBACK1(NewOrder, 0);
	me.sell.WhenAction = THISBACK1(NewOrder, 1);
	
	po.limit.Add("Buy Limit");
	po.limit.Add("Sell Limit");
	po.limit.Add("Buy Stop");
	po.limit.Add("Sell Stop");
	po.limit.SetIndex(0);
	
	po.limitprice.SetData(0);
	
	po.place.WhenAction = THISBACK(PlaceOrder);
	
	
	err.ok.WhenAction = THISBACK(SetTypeView);
	
	RefreshBidAsk();
}

void NewOrderWindow::Data() {
	MetaTrader& mt = GetMetaTrader();
	int id = diag.symlist.GetIndex();
	
	const Price& p = mt.GetAskBid()[id];
	bid = p.bid;
	ask = p.ask;
	String pricestr;
	pricestr << bid << " / " << ask;
	me.price.SetLabel(pricestr);
	
	RefreshModifyPointCopyValues();
	Refresh();
}

void NewOrderWindow::RefreshModifyPointCopyValues() {
	if (modify_order.type != -1) {
		double tp_point = mod.tp_points.GetValue();
		double sl_point = mod.sl_points.GetValue();
		if ((modify_order.type % 2) == 0) {
			mod.copy_tp.SetLabel(DblStr(ask + mod_point * tp_point));
			mod.copy_sl.SetLabel(DblStr(bid - mod_point * sl_point));
		} else {
			mod.copy_sl.SetLabel(DblStr(ask + mod_point * sl_point));
			mod.copy_tp.SetLabel(DblStr(bid - mod_point * tp_point));
		}
	}
}

void NewOrderWindow::RefreshBidAsk() {
	Data();
	bidask_timer.Set(500, THISBACK(RefreshBidAsk));
}

void NewOrderWindow::Modify(const libmt::Order& o) {
	MetaTrader& mt = GetMetaTrader();
	
	modify_order = o;
	
	SetView(VIEW_MODIFY);
	
	mod_point = mt.GetSymbol(o.symbol).point;
	
	diag.type.Add("Modify Order");
	diag.type.SetIndex(2);
	
	
	// Opened orders
	mod.tp_points.Clear();
	mod.tp_points.Add(15);
	mod.tp_points.Add(20);
	mod.tp_points.Add(100);
	mod.tp_points.SetIndex(2);
	mod.tp_points.WhenAction = THISBACK(RefreshModifyPointCopyValues);
	
	mod.sl_points.Clear();
	mod.sl_points.Add(15);
	mod.sl_points.Add(20);
	mod.sl_points.Add(100);
	mod.sl_points.SetIndex(2);
	mod.sl_points.WhenAction = THISBACK(RefreshModifyPointCopyValues);
	
	mod.tp.SetData(o.takeprofit);
	mod.sl.SetData(o.stoploss);
	
	mod.copy_sl.WhenAction = THISBACK(CopyStopLoss);
	mod.copy_tp.WhenAction = THISBACK(CopyTakeProfit);
	
	String modstr;
	modstr	<< "Modify " << o.ticket << " " << o.GetTypeString() << " "
			<< " " << o.volume << " " << o.symbol << " sl: " << o.stoploss << " tp: " << o.takeprofit;
	mod.modify.SetLabel(modstr);
	mod.modify.WhenAction = THISBACK(DoModifying);
	
	// Pending orders
	modp.price.SetData(o.open);
	modp.sl.SetData(o.stoploss);
	modp.tp.SetData(o.takeprofit);
	modp.expiry.SetData(o.expiration);
	
	modp.modify.WhenAction = THISBACK(DoModifyingPending);
	modp.del.WhenAction = THISBACK(DoDeleting);
	
	// TODO: check minimum point difference
}

void NewOrderWindow::CopyStopLoss() {
	mod.sl.SetData(StrDbl(mod.copy_sl.GetLabel()));
	// TODO: check minimum point difference
}

void NewOrderWindow::CopyTakeProfit() {
	mod.tp.SetData(StrDbl(mod.copy_tp.GetLabel()));
	// TODO: check minimum point difference
}

void NewOrderWindow::DoModifying() {
	MetaTrader& mt = GetMetaTrader();
	
	double sl = mod.sl.GetData();
	double tp = mod.tp.GetData();
	
	bool r = mt.OrderModify(
		modify_order.ticket,
		modify_order.open,
		sl,
		tp,
		0);
	
	HandleReturnValue(r);
}

void NewOrderWindow::DoModifyingPending() {
	MetaTrader& mt = GetMetaTrader();
	
	double price = modp.price.GetData();
	double sl = modp.sl.GetData();
	double tp = modp.tp.GetData();
	int expiration = 0; //Timestamp(modp.expiry.GetData());
	
	bool r = mt.OrderModify(
		modify_order.ticket,
		price,
		sl,
		tp,
		expiration);
	
	HandleReturnValue(r);
}

void NewOrderWindow::DoDeleting() {
	Panic("TODO");
	//bool r = DeletePendingOrder(modify_order.ticket);
	//HandleReturnValue(r);
}

bool NewOrderWindow::Key(dword key, int count) {
	if (key == K_ESCAPE) {
		PostClose(); return true;
	}
	return false;
}

void NewOrderWindow::PlaceOrder() {
	int type = 2 + po.limit.GetIndex();
	NewOrder(type);
}

void NewOrderWindow::NewOrder(int type) {
	MetaTrader& mt = GetMetaTrader();

	int sym = diag.symlist.GetIndex();
	if (sym == -1) return;
	String symstr = mt.GetSymbol(sym).name;
	
	double volume = diag.volume.GetData();
	double price = 0;
	double stoploss = diag.stoploss.GetData();
	double takeprofit = diag.takeprofit.GetData();
	
	if (type == 0) {
		price = mt.RealtimeAsk(sym);
		if (stoploss == 0) stoploss = price * 0.95;
		if (takeprofit == 0) takeprofit = price * 1.05;
	}
	else if (type == 1) {
		price = mt.RealtimeBid(sym);
		if (stoploss == 0) stoploss = price * 1.05;
		if (takeprofit == 0) takeprofit = price * 0.95;
	}
	else if (type >= 2 && type < 6) {
		price = po.limitprice;
		if (type == 2 || type == 4) {
			if (stoploss == 0) stoploss = price * 0.95;
			if (takeprofit == 0) takeprofit = price * 1.05;
		} else {
			if (stoploss == 0) stoploss = price * 1.05;
			if (takeprofit == 0) takeprofit = price * 0.95;
		}
	}
	else return;
	
	int expiry = 0;
	
	if (type >= 2) {
		Time t = po.expiry.GetData();
		expiry = 0;//Timestamp(t);
	}
	
	int r = -1;
	
	r = mt.OrderSend(symstr, type, volume, price, 2000, stoploss, takeprofit, String(), 0, expiry);
	
	HandleReturnValue(r >= 0);
}

void NewOrderWindow::HandleReturnValue(bool success) {
	MetaTrader& mt = GetMetaTrader();
	
	if (success) {
		mt.Data();
		WhenOrdersChanged();
		Close();
	}
	else {
		SetView(VIEW_ERROR);
		err.msg.SetLabel(mt._GetLastError());
	}
}


void NewOrderWindow::SetTypeView() {
	SetView(diag.type.GetIndex());
}

void NewOrderWindow::SetView(int i) {
	me.Hide();
	po.Hide();
	mod.Hide();
	modp.Hide();
	err.Hide();
	
	diag.symlist.Enable();
	diag.stoploss.Enable();
	diag.takeprofit.Enable();
	diag.volume.Enable();
	diag.comment.Enable();
	
	switch (i) {
		case VIEW_MARKETEXECUTION: me.Show(); break;
		case VIEW_PENDINGORDER:    po.Show(); break;
		case VIEW_MODIFY:
			diag.symlist.Disable();
			diag.stoploss.Disable();
			diag.takeprofit.Disable();
			diag.volume.Disable();
			diag.comment.Disable();

			diag.symlist.SetIndex(modify_order.symbol);
			diag.stoploss.SetData(modify_order.stoploss);
			diag.takeprofit.SetData(modify_order.takeprofit);
			diag.volume.SetData(modify_order.volume);
			diag.comment.SetData("");//modify_order.comment);

			if (modify_order.type < 2) {
				mod.Show(); 
			} else {
				modp.Show(); 
			}
			break;
			
		case VIEW_ERROR:           err.Show(); break;
	}
	Layout();
	Refresh();
}





















Specification::Specification() {
	CtrlLayout(*this);
	close.WhenAction = THISBACK(DoClose);
}

void Specification::Init(int id) {
	sym = id;
	
	list.AddColumn("Key");
	list.AddColumn("Value");
	list.Header(false);
	
	list.Add("Spread", "");
	list.Add("Digits", "");
	list.Add("Stops level", "");
	list.Add("Contract size", "");
	list.Add("Margin currency", "");
	list.Add("Profit calculation mode", "");
	list.Add("Margin calculation mode", "");
	list.Add("Margin hedge", "");
	list.Add("Margin percentage", "");
	list.Add("Trade", "");
	list.Add("Execution", "");
	list.Add("Minimal volume", "");
	list.Add("Maximal volume", "");
	list.Add("Volume step", "");
	list.Add("Swap type", "");
	list.Add("Swap long", "");
	list.Add("Swap short", "");
	list.Add("3-days swap", "");
	
	list.Add("", "");
	
	list.Add("Sessions", "Quotes, Trades");
	list.Add("Sunday", "");
	list.Add("Monday", "");
	list.Add("Tuesday", "");
	list.Add("Wednesday", "");
	list.Add("Thursday", "");
	list.Add("Friday", "");
	list.Add("Saturday", "");
	
	list.Add("", "");
	
	list.Add("Proxy-symbol", "");
	
	Data();
}

void Specification::Data() {
	MetaTrader& mt = GetMetaTrader();
	const Symbol& bs = mt.GetSymbol(sym);

	double margin_perc = -1;
	
	list.Set(0, 1, bs.spread);
	list.Set(1, 1, bs.digits);
	list.Set(2, 1, bs.stops_level);
	list.Set(3, 1, bs.contract_size);
	list.Set(4, 1, bs.currency_margin);
	list.Set(5, 1, bs.GetCalculationMode(bs.profit_calc_mode));
	list.Set(6, 1, bs.GetCalculationMode(bs.margin_calc_mode));
	list.Set(7, 1, bs.margin_hedged);
	list.Set(8, 1, DblStr(bs.margin_factor*100) + "\%");
	list.Set(9, 1, bs.GetTradeMode(bs.trade_mode));
	list.Set(10, 1, bs.GetExecutionMode( bs.execution_mode ));
	
	list.Set(11, 1, bs.volume_min);
	list.Set(12, 1, bs.volume_max);
	list.Set(13, 1, bs.volume_step);
	list.Set(14, 1, bs.GetSwapMode( bs.swap_mode ));
	list.Set(15, 1, bs.swap_long);
	list.Set(16, 1, bs.swap_short);
	list.Set(17, 1, bs.GetDayOfWeek( bs.swap_rollover3days ));
	
	list.Set(20, 1, bs.GetQuotesRange(0) + ", " + bs.GetTradesRange(0));
	list.Set(21, 1, bs.GetQuotesRange(1) + ", " + bs.GetTradesRange(1));
	list.Set(22, 1, bs.GetQuotesRange(2) + ", " + bs.GetTradesRange(2));
	list.Set(23, 1, bs.GetQuotesRange(3) + ", " + bs.GetTradesRange(3));
	list.Set(24, 1, bs.GetQuotesRange(4) + ", " + bs.GetTradesRange(4));
	list.Set(25, 1, bs.GetQuotesRange(5) + ", " + bs.GetTradesRange(5));
	list.Set(26, 1, bs.GetQuotesRange(6) + ", " + bs.GetTradesRange(6));
	
	
	list.Set(28, 1, bs.proxy_name);
	
}



HistoryCenter::HistoryCenter() {
	Title("History Center");
	CtrlLayout(*this);
	
	symbol_list.AddColumn("Id");
	symbol_list.NoHeader();
	
	tf_list.AddColumn("Id");
	tf_list.NoHeader();
	
	data_list.AddColumn("Time");
	data_list.AddColumn("Open");
	data_list.AddColumn("High");
	data_list.AddColumn("Low");
	data_list.AddColumn("Volume");
	data_list.AddColumn("");
	
	data_list.ColumnWidths("4 2 2 2 2 1");
	data_list.HideSb();
	
	data_list.AddFrame(sb);
	
	
	sb.WhenScroll = THISBACK(Data);
	
	close.WhenAction = THISBACK(DoClose);
}

bool HistoryCenter::Key(dword key, int count) {
	if (key == K_ESCAPE) {Close(); return true;}
	return false;
}
	
void HistoryCenter::Init(int id, int tf_id) {
	MetaTrader& mt = GetMetaTrader();
	Data();
	
	int sym_count = mt.GetSymbolCount();
	for(int i = 0; i < sym_count; i++) {
		symbol_list.Add(mt.GetSymbol(i).name);
	}
	symbol_list.SetCursor(id);
	symbol_list.WhenAction = THISBACK(Data);
	
	int tf_count = mt.GetTimeframeCount();
	for(int i = 0; i < tf_count; i++) {
		tf_list.Add(mt.GetTimeframeString(i));
	}
	tf_list.SetCursor(tf_id);
	tf_list.WhenAction = THISBACK(Data);
}

void HistoryCenter::Data() {
	int sym = symbol_list.GetCursor();
	if (sym < 0) return;
	
	int tf_id = tf_list.GetCursor();
	if (tf_id < 0) return;
	
	System& sys = GetSystem();
	Core* core = sys.CreateSingle(0, sym, tf_id);
	if (!core) return;
	
	Output& out = core->GetOutput(0);
	const Buffer& open  = out.buffers[0];
	const Buffer& low   = out.buffers[1];
	const Buffer& high  = out.buffers[2];
	const Buffer& vol   = out.buffers[3];
	const Buffer& tbuf  = out.buffers[4];
	
	int count = open.GetCount();
	data_list.Clear();
	
	int screen_count = data_list.GetSize().cy / data_list.GetLineCy(0) - 1;
	int shift = sb.Get();
	for(int i = 0; i < screen_count; i++) {
		int pos = shift + i;
		if (pos < 0 || pos >= count) continue;
		Time time = Time(1970,1,1) + tbuf.Get(pos);
		
		data_list.Set(i, 0, time);
		data_list.Set(i, 1, open.Get(pos));
		data_list.Set(i, 2, high.Get(pos));
		data_list.Set(i, 3, low.Get(pos));
		data_list.Set(i, 4, vol.Get(pos));
	}
	
	sb.SetTotal(count);
	sb.SetPage(screen_count);
}

// ============================================================================
// ChartPropertiesWindow -- G2 graph-theming core (see Dialogs.h for the model
// provenance and the deliberate UI deviations). All controls are members; the
// slot table maps rows onto ChartTheme member pointers so persistence and the
// paint path stay in sync automatically.
// ============================================================================

const ChartPropertiesWindow::SlotRow* ChartPropertiesWindow::SlotRow::Table(int* n) {
	static const SlotRow rows[13] = {
		{ "Background:",  &ChartTheme::background },
		{ "Foreground:",  &ChartTheme::foreground },
		{ "Grid:",        &ChartTheme::grid },
		{ "Bar Up:",      &ChartTheme::barUp },
		{ "Bar Down:",    &ChartTheme::barDown },
		{ "Bull candle:", &ChartTheme::bullCandle },
		{ "Bear candle:", &ChartTheme::bearCandle },
		{ "Line graph:",  &ChartTheme::lineGraph },
		{ "Volumes:",     &ChartTheme::volumes },
		// Model label anomaly kept verbatim ("sk line" -- leading chars lost in
		// capture; candidate "Tick line"). Maps to the tickLine slot.
		{ "sk line:",     &ChartTheme::tickLine },
		{ "Stop levels:", &ChartTheme::stopLevels },
		// Two extras beyond the model's eleven droplists: wick/border colors,
		// kept so the current two-tone candle rendering survives theming.
		{ "Wick up:",     &ChartTheme::wickUp },
		{ "Wick down:",   &ChartTheme::wickDown },
	};
	*n = 13;
	return rows;
}

static Color ParseColorField(const String& s, Color fallback) {
	Vector<String> p = Split(s, ',');
	if (p.GetCount() != 3) return fallback;
	int r = Atoi(TrimBoth(p[0])), g = Atoi(TrimBoth(p[1])), b = Atoi(TrimBoth(p[2]));
	if (r < 0 || r > 255 || g < 0 || g > 255 || b < 0 || b > 255) return fallback;
	return Color(r, g, b);
}

ChartPropertiesWindow::ChartPropertiesWindow(const ChartTheme& src, const String& ctx_label) {
	working = src;
	BuildUI(ctx_label);
	SyncToControls(working);
}

void ChartPropertiesWindow::BuildUI(const String& ctx_label) {
	SetRect(0, 0, 580, 560);
	Title(ctx_label.GetCount() ? "Properties of " + ctx_label : String("Chart Properties"));

	tabs.Add(pageColors, "Colors");
	tabs.Add(pageCommon, "Common");
	tabs.LeftPos(6, 566).TopPos(6).BottomPos(48);
	Add(tabs);

	// ---- Colors page ----
	schemeLabel.SetLabel("Color scheme:");
	pageColors.Add(schemeLabel.LeftPos(10, 120).TopPos(20, 20));
	Vector<String> names = ChartTheme::PresetNames();
	for(int i = 0; i < names.GetCount(); i++)
		schemeDrop.Add(Value(names[i]));
	pageColors.Add(schemeDrop.LeftPos(140, 210).TopPos(16));
	applyBtn.SetLabel("Apply");
	applyBtn.WhenPush = THISBACK(DoSchemeApply);
	pageColors.Add(applyBtn.LeftPos(360, 80).TopPos(15, 26));

	int n = 0;
	const SlotRow* rows = SlotRow::Table(&n);
	for(int i = 0; i < n; i++) {
		slotLabels[i].SetLabel(rows[i].label);
		pageColors.Add(slotLabels[i].LeftPos(10, 120).TopPos(54 + i * 28, 20));
		pageColors.Add(colorFields[i].LeftPos(140, 110).TopPos(52 + i * 28));
	}

	// ---- Common page ----
	typeLabel.SetLabel("Chart type:");
	pageCommon.Add(typeLabel.LeftPos(10, 140).TopPos(12, 20));
	optTypeBar.SetLabel("Bar chart");
	optTypeCandle.SetLabel("Candlesticks");
	optTypeLine.SetLabel("Line chart");
	// Exclusive group: fork has no radio-with-action control here, so each box
	// clears its siblings on push (model shows a radio group; exclusivity was
	// itself domain inference there -- UNPROVEN state at capture time).
	optTypeBar.WhenPush  = [this]{ optTypeBar.Set(1);  optTypeCandle.Set(0); optTypeLine.Set(0); };
	optTypeCandle.WhenPush = [this]{ optTypeBar.Set(0); optTypeCandle.Set(1); optTypeLine.Set(0); };
	optTypeLine.WhenPush = [this]{ optTypeBar.Set(0); optTypeCandle.Set(0); optTypeLine.Set(1); };
	pageCommon.Add(optTypeBar.LeftPos(10, 200).TopPos(36));
	pageCommon.Add(optTypeCandle.LeftPos(10, 200).TopPos(62));
	pageCommon.Add(optTypeLine.LeftPos(10, 200).TopPos(88));

	displayLabel.SetLabel("Display flags ([reserved] = persisted with the theme,\npaint wiring lands per-flag later):");
	pageCommon.Add(displayLabel.LeftPos(10, 420).TopPos(124, 34));
	struct FlagRow { OptionBox* box; const char* label; };
	FlagRow flagRows[11] = {
		{ &optGrid,          "Show grid" },              // CONSUMED by the paint path
		{ &optOhlc,          "Show OHLC [reserved]" },
		{ &optAskLine,       "Show Ask line [reserved]" },
		{ &optPeriodSep,     "Show period separators [reserved]" },
		{ &optVolumes,       "Show volumes [reserved]" },
		{ &optObjDesc,       "Show object descriptions [reserved]" },
		{ &optOffline,       "Offline chart [reserved]" },
		{ &optForegroundChart, "Chart on foreground [reserved]" },
		{ &optShift,         "Chart shift [reserved]" },
		{ &optAutoscroll,    "Chart autoscroll [reserved]" },
		{ &optScaleFix,      "Scale fix One to One [reserved]" },
	};
	for(int i = 0; i < 11; i++) {
		flagRows[i].box->SetLabel(flagRows[i].label);
		pageCommon.Add(flagRows[i].box->LeftPos(10, 420).TopPos(164 + i * 26));
	}
	// Skipped model rows (documented): scaleFixSecond (label unreadable in
	// capture) and fixedMaximum (type anomalous) -- add once verified live.

	// ---- Button strip ----
	resetBtn.SetLabel("Reset");
	resetBtn.WhenPush = THISBACK(DoReset);
	Add(resetBtn.LeftPos(6, 90).TopPos(522, 28));
	okBtn.SetLabel("OK");
	okBtn.WhenPush = THISBACK(DoOK);
	Add(okBtn.LeftPos(368, 90).TopPos(522, 28));
	cancelBtn.SetLabel("Cancel");
	cancelBtn.WhenPush = THISBACK(DoClose);
	Add(cancelBtn.LeftPos(468, 90).TopPos(522, 28));
}

void ChartPropertiesWindow::SyncToControls(const ChartTheme& t) {
	Vector<String> names = ChartTheme::PresetNames();
	int idx = -1;
	for(int i = 0; i < names.GetCount(); i++)
		if (names[i] == t.scheme) { idx = i; break; }
	if (idx >= 0) schemeDrop.SetIndex(idx);
	int n = 0;
	const SlotRow* rows = SlotRow::Table(&n);
	for(int i = 0; i < n; i++) {
		Color c = t.*(rows[i].field);
		colorFields[i].SetText(Format("%d,%d,%d", c.GetR(), c.GetG(), c.GetB()));
	}
	optTypeBar.Set(t.chartType == CHART_THEME_BAR ? 1 : 0);
	optTypeCandle.Set(t.chartType == CHART_THEME_CANDLESTICKS ? 1 : 0);
	optTypeLine.Set(t.chartType == CHART_THEME_LINE ? 1 : 0);
	optGrid.Set(t.showGrid ? 1 : 0);
	optOhlc.Set(t.showOhlc ? 1 : 0);
	optAskLine.Set(t.showAskLine ? 1 : 0);
	optPeriodSep.Set(t.showPeriodSeparators ? 1 : 0);
	optVolumes.Set(t.showVolumes ? 1 : 0);
	optObjDesc.Set(t.showObjectDescriptions ? 1 : 0);
	optOffline.Set(t.offlineChart ? 1 : 0);
	optForegroundChart.Set(t.chartOnForeground ? 1 : 0);
	optShift.Set(t.chartShift ? 1 : 0);
	optAutoscroll.Set(t.chartAutoscroll ? 1 : 0);
	optScaleFix.Set(t.scaleFixOneToOne ? 1 : 0);
}

void ChartPropertiesWindow::ReadControls(ChartTheme& t) const {
	int n = 0;
	const SlotRow* rows = SlotRow::Table(&n);
	for(int i = 0; i < n; i++) {
		// Unparseable field -> keep the current value for that slot (silent,
		// the swatch/RGB text stays valid on reopen because nothing was stored).
		// EditString is WString-based in this fork (EditValue<WString, ...>);
		// ToString() gives the UTF-8 String that ParseColorField expects.
		t.*(rows[i].field) = ParseColorField(colorFields[i].GetText().ToString(), t.*(rows[i].field));
	}
	t.chartType = optTypeBar.Get() ? CHART_THEME_BAR :
	              optTypeCandle.Get() ? CHART_THEME_CANDLESTICKS : CHART_THEME_LINE;
	t.showGrid = optGrid.Get() != 0;
	t.showOhlc = optOhlc.Get() != 0;
	t.showAskLine = optAskLine.Get() != 0;
	t.showPeriodSeparators = optPeriodSep.Get() != 0;
	t.showVolumes = optVolumes.Get() != 0;
	t.showObjectDescriptions = optObjDesc.Get() != 0;
	t.offlineChart = optOffline.Get() != 0;
	t.chartOnForeground = optForegroundChart.Get() != 0;
	t.chartShift = optShift.Get() != 0;
	t.chartAutoscroll = optAutoscroll.Get() != 0;
	t.scaleFixOneToOne = optScaleFix.Get() != 0;
}

void ChartPropertiesWindow::DoSchemeApply() {
	int i = schemeDrop.GetIndex();
	Vector<String> names = ChartTheme::PresetNames();
	if (i < 0 || i >= names.GetCount()) return;
	working = ChartTheme::PresetByName(names[i]);
	SyncToControls(working);
}

void ChartPropertiesWindow::DoOK() {
	ReadControls(working);
	applied = true;
	Close();
}

void ChartPropertiesWindow::DoReset() {
	working = ChartTheme::Default();
	SyncToControls(working);
}

bool ChartPropertiesWindow::Key(dword key, int count) {
	if (key == K_ESCAPE) {
		DoClose();
		return true;
	}
	return false;
}

// ============================================================================
// G4 Global Variables (Tools > Global Variables / F3)
//
// Model surface dialog.globalVariables v0.5 (PARTIAL capture): ArrayCtrl with
// Variable/Value/Time columns; user-stated Add/Delete/Close button bar. The
// stray 'Delete' OCR token on the row band is unresolved in the model
// (VERIFICATIONS §I) -> treated as the bottom-bar Delete, nothing inline.
//
// Persistence: tmp\global-variables.txt -- tab-separated lines of
//   name <TAB> value <TAB> epoch_seconds
// Deliberately dumb and human-diffable, same shape as the other runtime state
// files (chart-theme.ini, marketwatch.ini). Epoch seconds parse via StrInt
// (int-wide; good until 2038 -- noted, acceptable for a diagnostics store).
// Names/values are sanitized of TAB/newline at entry time so the line format
// cannot be corrupted by input.
// ============================================================================

static String GvSanitize(String s) {
	s.Replace("\t", " ");   // fork's String::Replace takes strings, not chars
	s.Replace("\n", " ");
	s.Replace("\r", " ");
	return s;
}

// Display form matches the model's sample ("2026.12.23 18:29:14"). Format()
// literals stay non-alphabetic throughout -- this fork's Format mis-parses
// conversions adjacent to letters (see Aria T7 finding).
static String GvTimeText(int64 tsec) {
	if (!tsec) return "";
	Time t;
	t.Set(tsec);
	String s = Format("%04d.%02d.%02d", (int)t.year, (int)t.month, (int)t.day);
	s.Cat(' ');
	s += Format("%02d:%02d:%02d", (int)t.hour, (int)t.minute, (int)t.second);
	return s;
}

GlobalVariablesWindow::GlobalVariablesWindow() {
	Title("Global Variables");
	SetRect(Size(627, 367));   // model capture size (dialog.globalVariables)
	Zoomable(false);           // fixed layout; bottom-band anchors assume this size

	glist.AddColumn("Variable").NoEdit();   // names are immutable after creation (MT4 rule)
	glist.AddColumn("Value");
	glist.AddColumn("Time").NoEdit();
	glist.ColumnWidths("3 2 2");
	Add(glist.HSizePos(8, 8).VSizePos(8, 92));

	// Bottom band: two input rows + button row. Upp:: qualified -- OverlookCore
	// defines its own Overlook::Label which would shadow the widget (G2 lesson).
	Upp::Label lblName, lblVal;
	lblName.SetLabel("Variable");
	lblVal.SetLabel("Value");
	addBtn.SetLabel("Add");
	deleteBtn.SetLabel("Delete");
	closeBtn.SetLabel("Close");
	addBtn.WhenAction = THISBACK(DoAdd);
	deleteBtn.WhenAction = THISBACK(DoDelete);
	closeBtn.WhenAction = [=] { Close(); };
	Add(lblName.BottomPos(58, 24).LeftPos(8, 68));
	Add(nameField.BottomPos(58, 24).LeftPos(80, 300));
	Add(lblVal.BottomPos(32, 24).LeftPos(8, 68));
	Add(valueField.BottomPos(32, 24).LeftPos(80, 300));
	Add(addBtn.RightPos(196, 90).BottomPos(6, 24));
	Add(deleteBtn.RightPos(102, 90).BottomPos(6, 24));
	Add(closeBtn.RightPos(8, 90).BottomPos(6, 24));

	LoadStore();
	FillList();
}

void GlobalVariablesWindow::LoadStore() {
	names.Clear();
	values.Clear();
	times.Clear();
	String s = LoadFile(GetOverlookFile("global-variables.txt"));
	Vector<String> lines = Split(s, '\n');
	for(int i = 0; i < lines.GetCount(); i++) {
		if (!lines[i].GetCount()) continue;
		Vector<String> f = Split(lines[i], '\t');
		if (f.GetCount() < 3) continue;
		int q = names.Find(f[0]);
		if (q >= 0) continue;             // duplicate name in file: first wins
		q = names.FindAdd(f[0]);
		values.Add(f[1]);
		times.Add(StrInt(f[2]));          // int-wide epoch parse; see header note
	}
}

void GlobalVariablesWindow::SaveStore() {
	FileOut f(GetOverlookFile("global-variables.txt"));
	if (!f) return;
	for(int i = 0; i < names.GetCount(); i++)
		f << names[i] << "\t" << values[i] << "\t" << AsString((int64)times[i]) << "\n";
}

// Value-column edits live in the cells until committed back here; Delete and
// Close both sync first so no edit is lost.
void GlobalVariablesWindow::SyncFromControls() {
	for(int i = 0; i < glist.GetCount() && i < values.GetCount(); i++)
		values[i] = (String)glist.Get(i, 1);   // Value has operator String() in this fork
}

void GlobalVariablesWindow::FillList() {
	glist.Clear();
	glist.SetCount(names.GetCount());
	for(int i = 0; i < names.GetCount(); i++) {
		glist.Set(i, 0, names[i]);
		glist.Set(i, 1, values[i]);
		glist.Set(i, 2, GvTimeText(times[i]));
	}
}

void GlobalVariablesWindow::DoAdd() {
	String nm = GvSanitize(nameField.GetText().ToString());   // EditString holds WString
	String vl = GvSanitize(valueField.GetText().ToString());
	if (!nm.GetCount()) {
		LOG("GlobalVariables: empty name rejected");
		return;
	}
	if (names.Find(nm) >= 0) {
		LOG("GlobalVariables: duplicate name rejected: " + nm);
		return;
	}
	names.FindAdd(nm);
	values.Add(vl);
	times.Add(GetSysTime().Get());
	SaveStore();
	FillList();
	nameField.SetText("");
	valueField.SetText("");
}

void GlobalVariablesWindow::DoDelete() {
	SyncFromControls();
	int i = glist.GetCursor();
	if (i < 0 || i >= names.GetCount()) return;
	// Rebuild minus row i across all three containers. N is tiny; rebuild beats
	// positional-removal surgery on Index + two Vectors kept in lockstep.
	Index<String> nn;
	Vector<String> vv;
	Vector<int64> tt;
	for(int k = 0; k < names.GetCount(); k++) {
		if (k == i) continue;
		nn.Add(names[k]);
		vv.Add(values[k]);
		tt.Add(times[k]);
	}
	// Move-assign via pick(): copy assignment is deleted on Index/Vector here
	// (user-defined move ctor), and Index's member Swap is private.
	names = pick(nn);
	values = pick(vv);
	times = pick(tt);
	SaveStore();
	FillList();
}

bool GlobalVariablesWindow::Key(dword key, int count) {
	if (key == K_ESCAPE) {
		SyncFromControls();
		SaveStore();
		DoClose();
		return true;
	}
	return false;
}

// ============================================================================
// G5b chart-object properties dialog (right-click an object > Properties).
//
// Every field applies through the ChartObjects facade -- one Set* call per
// field, each carrying its own Save + WhenObjectsChanged repaint. That is up
// to ~7 small file writes per OK click; stores are tiny and this is a
// human-paced dialog, so the simplicity of the canonical path wins over batch
// mutation here (unlike drag gestures, which batch by design -- see
// GraphCtrl::UpdateObjectDrag). Rename goes FIRST because subsequent Set*
// calls key off the new name; a duplicate rename aborts with the dialog open.
// ============================================================================

// Hex color parse: "" -> -1 (theme default); "#RRGGBB"/"RRGGBB" -> packed int;
// anything else -> false (caller aborts OK). Manual scan avoids depending on
// StrHex-style helpers whose exact names vary across fork revisions.
static bool ParseHexColor(String s, int& out) {
	out = -1;
	s.Replace(" ", "");
	if (!s.GetCount()) return true;              // empty = theme default
	if (s[0] == '#') s = s.Mid(1);   // fork String has no .Get member; subscript is const
	if (s.GetCount() != 6) return false;
	int v = 0;
	for(int i = 0; i < 6; i++) {
		char ch = s[i];
		int d;
		if (ch >= '0' && ch <= '9')      d = ch - '0';
		else if (ch >= 'a' && ch <= 'f') d = ch - 'a' + 10;
		else if (ch >= 'A' && ch <= 'F') d = ch - 'A' + 10;
		else return false;
		v = v * 16 + d;
	}
	out = v;
	return true;
}

ChartObjectPropsWindow::ChartObjectPropsWindow(int sym, int tf, const ChartObject& src)
: sym(sym), tf(tf), orig_name(src.name) {
	BuildUI(src);
	SyncToControls(src);
}

void ChartObjectPropsWindow::BuildUI(const ChartObject& o) {
	Title("Properties of object");
	SetRect(Size(430, 372));   // fixed layout; bottom buttons anchored right
	Zoomable(false);

	lblName.SetLabel("Name");
	lblType.SetLabel("Type");
	lblClr.SetLabel("Color");
	lblBg.SetLabel("Background");
	lblStyle.SetLabel("Style");
	lblWidth.SetLabel("Width");
	lblText.SetLabel("Text");
	lblShow.SetLabel("Show");
	lblSel.SetLabel("Selectable");
	typeView.SetText(ChartObjects::ObjectTypeName(o.type));   // read-only display row

	styleDrop.Add("Solid");
	styleDrop.Add("Dot");
	styleDrop.Add("Dash");

	okBtn.SetLabel("OK");
	cancelBtn.SetLabel("Cancel");
	okBtn.WhenAction = THISBACK(DoOK);
	cancelBtn.WhenAction = THISBACK(DoCancel);
	// OptionBox state tracking: member bools mirror the visual toggle, seeded
	// from the object in SyncToControls (no programmatic read API assumed).
	optShow.WhenPush << [this] { show_v = !show_v; };
	optSel.WhenPush  << [this] { sel_v  = !sel_v;  };

	const int ROWH = 30;
	int y = 10;
	auto addRow = [&](Upp::Label& l, Ctrl& c) {
		l.SetRect(8, y, 92, 24);   Add(l);
		c.SetRect(104, y, 312, 24); Add(c);
		y += ROWH;
	};
	addRow(lblName, nameField);
	addRow(lblType, typeView);
	addRow(lblClr, clrField);
	addRow(lblBg, bgField);
	addRow(lblStyle, styleDrop);
	addRow(lblWidth, widthField);
	addRow(lblText, txtField);
	lblShow.SetRect(104, y, 92, 24);  Add(lblShow);
	optShow.SetRect(200, y, 60, 24);  Add(optShow);
	y += ROWH;
	lblSel.SetRect(104, y, 92, 24);  Add(lblSel);
	optSel.SetRect(200, y, 60, 24);  Add(optSel);

	Add(okBtn.RightPos(104, 90).BottomPos(8, 26));
	Add(cancelBtn.RightPos(8, 90).BottomPos(8, 26));
}

void ChartObjectPropsWindow::SyncToControls(const ChartObject& o) {
	nameField.SetText(~o.name);
	clrField.SetText(o.clr >= 0 ? Format("%06X", o.clr) : String());
	bgField.SetText(o.bg  >= 0 ? Format("%06X", o.bg)  : String());
	txtField.SetText(~o.text);
	widthField.SetText(Format("%d", o.width));
	styleDrop.SetIndex(Upp::clamp(o.style, 0, 2));
	show_v = o.show;
	sel_v  = o.selectable;
}

void ChartObjectPropsWindow::DoOK() {
	String nm = nameField.GetText().ToString();   // EditString holds WString (G2 lesson)
	if (!nm.GetCount()) {
		LOG("ObjectProps: empty name rejected");
		return;
	}
	if (nm != orig_name &&
	    !ChartObjects::SetString(sym, tf, orig_name, ChartObjects::PROP_NAME, nm)) {
		LOG("ObjectProps: rename rejected (duplicate name?)");
		return;   // stay open; nothing applied yet
	}
	int clr, bg;
	if (!ParseHexColor(clrField.GetText().ToString(), clr)) {
		LOG("ObjectProps: invalid color hex");
		return;
	}
	if (!ParseHexColor(bgField.GetText().ToString(), bg)) {
		LOG("ObjectProps: invalid background hex");
		return;
	}
	ChartObjects::SetInteger(sym, tf, nm, ChartObjects::PROP_COLOR, clr);
	ChartObjects::SetInteger(sym, tf, nm, ChartObjects::PROP_COLOR_BG, bg);
	ChartObjects::SetInteger(sym, tf, nm, ChartObjects::PROP_STYLE, styleDrop.GetIndex());
	int wdt = Atoi(widthField.GetText().ToString());
	ChartObjects::SetInteger(sym, tf, nm, ChartObjects::PROP_WIDTH, Upp::clamp(wdt, 1, 16));
	ChartObjects::SetString(sym, tf, nm, ChartObjects::PROP_TEXT, txtField.GetText().ToString());
	ChartObjects::SetInteger(sym, tf, nm, ChartObjects::PROP_SHOW, show_v ? 1 : 0);
	ChartObjects::SetInteger(sym, tf, nm, ChartObjects::PROP_SELECTABLE, sel_v ? 1 : 0);
	Close();
}

bool ChartObjectPropsWindow::Key(dword key, int count) {
	if (key == K_ESCAPE) {
		DoCancel();
		return true;
	}
	return false;
}

}
