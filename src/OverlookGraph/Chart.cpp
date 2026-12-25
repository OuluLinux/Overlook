// Middle-layer package (OverlookGraph): see GraphCtrl.cpp header note -- no
// app-level includes; widget toolkit + data pkg only.
#include <CtrlLib/CtrlLib.h>
#include <SubWindowCtrl/SubWindowCtrl.h>
#include <OverlookCore/Common.h>
#include <OverlookCore/System.h>
#include <OverlookCore/Core.h>
#include <OverlookCore/DataBridge.h>
#include "ChartTheme.h"
#include "ChartObjects.h"
#include "Chart.h"
#include "GraphCtrl.h"

namespace Overlook {

// ---- ChartTheme persistence (G2 graph-theming core) ----
// Simple key=value lines; colors serialized as "r,g,b". Deliberately dumb and
// human-diffable -- the file lives in tmp\ next to the other runtime state.

static String ColorToText(Color c) {
	return Format("%d,%d,%d", c.GetR(), c.GetG(), c.GetB());
}

static Color TextToColor(const String& s, Color fallback) {
	Vector<String> p = Split(s, ',');
	if (p.GetCount() != 3) return fallback;
	int r = Atoi(TrimBoth(p[0])), g = Atoi(TrimBoth(p[1])), b = Atoi(TrimBoth(p[2]));
	if (r < 0 || r > 255 || g < 0 || g > 255 || b < 0 || b > 255) return fallback;
	return Color(r, g, b);
}

String ChartTheme::ToString() const {
	String s;
	s << "scheme=" << scheme << "\n";
	s << "type=" << chartType << "\n";
	s << "bg=" << ColorToText(background) << "\n";
	s << "fg=" << ColorToText(foreground) << "\n";
	s << "grid=" << ColorToText(grid) << "\n";
	s << "bup=" << ColorToText(barUp) << "\n";
	s << "bdn=" << ColorToText(barDown) << "\n";
	s << "bull=" << ColorToText(bullCandle) << "\n";
	s << "bear=" << ColorToText(bearCandle) << "\n";
	s << "line=" << ColorToText(lineGraph) << "\n";
	s << "vol=" << ColorToText(volumes) << "\n";
	s << "tick=" << ColorToText(tickLine) << "\n";
	s << "stop=" << ColorToText(stopLevels) << "\n";
	s << "wup=" << ColorToText(wickUp) << "\n";
	s << "wdn=" << ColorToText(wickDown) << "\n";
	s << "showGrid=" << (showGrid ? 1 : 0) << "\n";
	s << "showOhlc=" << (showOhlc ? 1 : 0) << "\n";
	s << "showAskLine=" << (showAskLine ? 1 : 0) << "\n";
	s << "showPeriodSeparators=" << (showPeriodSeparators ? 1 : 0) << "\n";
	s << "showVolumes=" << (showVolumes ? 1 : 0) << "\n";
	s << "showObjectDescriptions=" << (showObjectDescriptions ? 1 : 0) << "\n";
	s << "offlineChart=" << (offlineChart ? 1 : 0) << "\n";
	s << "chartOnForeground=" << (chartOnForeground ? 1 : 0) << "\n";
	s << "chartShift=" << (chartShift ? 1 : 0) << "\n";
	s << "chartAutoscroll=" << (chartAutoscroll ? 1 : 0) << "\n";
	s << "scaleFixOneToOne=" << (scaleFixOneToOne ? 1 : 0) << "\n";
	return s;
}

ChartTheme ChartTheme::Parse(const String& text) {
	ChartTheme t = Default();   // unknown/corrupt keys keep safe defaults
	t.scheme = "Default";       // re-set below if a scheme= line parses
	Vector<String> lines = Split(text, '\n');   // fork has no GetLineCount/GetLine
	for(int i = 0; i < lines.GetCount(); i++) {
		const String& line = lines[i];
		int eq = line.Find('=');
		if (eq <= 0) continue;
		String k = line.Left(eq), v = line.Mid(eq + 1);   // member forms -- no free Left/Mid in this fork
		bool iscol = k == "bg" || k == "fg" || k == "grid" || k == "bup" || k == "bdn" ||
		             k == "bull" || k == "bear" || k == "line" || k == "vol" ||
		             k == "tick" || k == "stop" || k == "wup" || k == "wdn";
		if (iscol) {
			Color cur = k == "bg" ? t.background : k == "fg" ? t.foreground :
			            k == "grid" ? t.grid : k == "bup" ? t.barUp : k == "bdn" ? t.barDown :
			            k == "bull" ? t.bullCandle : k == "bear" ? t.bearCandle :
			            k == "line" ? t.lineGraph : k == "vol" ? t.volumes :
			            k == "tick" ? t.tickLine : k == "stop" ? t.stopLevels :
			            k == "wup" ? t.wickUp : t.wickDown;
			Color nv = TextToColor(v, cur);
			if (k == "bg") t.background = nv; else if (k == "fg") t.foreground = nv;
			else if (k == "grid") t.grid = nv; else if (k == "bup") t.barUp = nv;
			else if (k == "bdn") t.barDown = nv; else if (k == "bull") t.bullCandle = nv;
			else if (k == "bear") t.bearCandle = nv; else if (k == "line") t.lineGraph = nv;
			else if (k == "vol") t.volumes = nv; else if (k == "tick") t.tickLine = nv;
			else if (k == "stop") t.stopLevels = nv; else if (k == "wup") t.wickUp = nv;
			else t.wickDown = nv;
			continue;
		}
		int iv = Atoi(v);   // Atoi skips surrounding whitespace; fork's String has no TrimDefault
		bool isboolkey = k == "showGrid" || k == "showOhlc" || k == "showAskLine" ||
		                 k == "showPeriodSeparators" || k == "showVolumes" ||
		                 k == "showObjectDescriptions" || k == "offlineChart" ||
		                 k == "chartOnForeground" || k == "chartShift" ||
		                 k == "chartAutoscroll" || k == "scaleFixOneToOne";
		if (!isboolkey) {
			if (k == "scheme") { if (v.GetCount()) t.scheme = v; }
			else if (k == "type") { if (iv >= CHART_THEME_BAR && iv <= CHART_THEME_LINE) t.chartType = iv; }
			continue;
		}
		bool bv = iv != 0;
		if (k == "showGrid") t.showGrid = bv; else if (k == "showOhlc") t.showOhlc = bv;
		else if (k == "showAskLine") t.showAskLine = bv; else if (k == "showPeriodSeparators") t.showPeriodSeparators = bv;
		else if (k == "showVolumes") t.showVolumes = bv; else if (k == "showObjectDescriptions") t.showObjectDescriptions = bv;
		else if (k == "offlineChart") t.offlineChart = bv; else if (k == "chartOnForeground") t.chartOnForeground = bv;
		else if (k == "chartShift") t.chartShift = bv; else if (k == "chartAutoscroll") t.chartAutoscroll = bv;
		else t.scaleFixOneToOne = bv;
	}
	return t;
}

void StoreChartTheme(const ChartTheme& t, const String& path) {
	FileOut f(path);
	if (!f) return;
	f << t.ToString();
}

ChartTheme LoadChartTheme(const String& path) {
	String s = LoadFile(path);
	if (!s.GetCount()) return ChartTheme::Default();
	return ChartTheme::Parse(s);
}

void Chart::SetTheme(const ChartTheme& t) {
	theme = t;
	StoreChartTheme(t, GetOverlookFile("chart-theme.ini"));
	PostRefresh();
}

Chart::Chart() {
	right_offset = false;
	keep_at_end = true;
	tf = -1;

	// One-time-per-process load of the persisted theme store; every chart starts
	// from the same saved baseline (dialog edits persist through SetTheme).
	// Charts are only constructed on the GUI thread, so no locking needed here.
	static ChartTheme stored;
	static bool loaded = false;
	if (!loaded) {
		stored = LoadChartTheme(GetOverlookFile("chart-theme.ini"));
		loaded = true;
	}
	theme = stored;

	Add(split.VSizePos().HSizePos());

	split.Vert();

	div = 8;
	shift = 0;
}

Chart::~Chart() {
	refresh_lock.Enter();
	refresh_lock.Leave();
	// Runtime memory streaming: hand the chart's core references back so the
	// budget manager can treat the chain as idle (eviction candidate under cap).
	ReleaseHeldCores();
}

void Chart::Init(int symbol, const FactoryDeclaration& decl, int tf) {
	this->decl = decl;
	this->symbol = symbol;
	this->tf = tf;

	// G5a: bind the chart to its shared object store (created+loaded on first
	// use; every window showing this sym+tf renders the same objects).
	obj_store = &GetObjStore(symbol, tf);

	Title("Loading...");
	PostCallback(THISBACK(Data));
	
	StartRefreshCore();
}

void Chart::StartRefreshCore() {
	Thread::Start(THISBACK(RefreshCore));
}

void Chart::RefreshCore() {
	System& sys = GetSystem();

	refresh_lock.Enter();

	try {
		
		
		Index<int> tf_ids, sym_ids;
		Vector<FactoryDeclaration> indi_ids;
		ASSERT(tf >= 0 && tf < sys.GetPeriodCount());
		ASSERT(symbol >= 0 && symbol < sys.GetSymbolCount());
		indi_ids.Add(decl);
		tf_ids.Add(tf);
		sym_ids.Add(symbol);
		
		{
			Vector<Ptr<CoreItem> > work_queue;
			sys.GetCoreQueue(work_queue, sym_ids, tf_ids, indi_ids);
			Swap(work_queue, this->work_queue);
		}

		// Runtime memory streaming: CoreItem.core is created LAZILY by
		// System::Process (CreateCore), so at queue time every item still has a
		// NULL core -- acquiring here would find nothing to register (the exact
		// coverage gap observed live 2026-12-21: sym=46 painted with zero budget
		// refs while its 285 MB chain stayed untracked and never evictable).
		// Untracked cores cannot be evicted anyway (whitelist model), so there
		// is no mid-load eviction risk in processing first and claiming after.
		RefreshCoreData(true);

		// Claim CacheBudget refs on the whole chain now that the cores exist,
		// so concurrent budget sweeps can never evict what this chart displays.
		// Acquire-new happens before release-old so a shared chain (same
		// sym/tf/factory rebuilt for another window) never dips to zero refs in
		// between. Empty queues leave the previous holdings intact -- the chart
		// still displays the old chain.
		if (!work_queue.IsEmpty()) {
			CacheBudget& budget = CacheBudget::Get();
			for(int q = 0; q < work_queue.GetCount(); q++)
				if (work_queue[q]->core)
					budget.Acquire(work_queue[q]->core.Get()); // One<Core>::Get -- raw, non-owning view
			ReleaseHeldCores();
			held_cores.SetCount(work_queue.GetCount());
			for(int q = 0; q < work_queue.GetCount(); q++)
				held_cores[q] = work_queue[q]->core ? work_queue[q]->core.Get() : NULL;
		}

		if (work_queue.IsEmpty() || !work_queue.Top()->core) {
			work_queue.Clear(); refresh_lock.Leave(); return;
		}

		core = work_queue.Top();
		bardata = 0;

		title = sys.GetSymbol(symbol) + ", " + sys.GetPeriodString(tf);
		Title(title);

		PostCallback(THISBACK(SetGraph));
		PostCallback(THISBACK(Data));
	}
	catch (ConfExc e) {
		// A config error here leaves the chart showing its previous chain;
		// log it so the failure is not invisible (LOG is debug-only by design).
		LOG("Chart::RefreshCore: config error (sym=" << symbol << " tf=" << tf << "): " << String(e));
	}

	refresh_lock.Leave();
}

void Chart::RefreshCoreData(bool store_cache) {
	System& sys = GetSystem();
	for (int i = 0; i < work_queue.GetCount(); i++)
		sys.Process(*work_queue[i], store_cache);
}

void Chart::ContextMenu(Bar& bar) {
	bar.Add("Settings", THISBACK(Settings));
}

String Chart::GetTitle() {
	return title;
}

Chart& Chart::SetTimeframe(int tf_id) {
	this->tf = tf_id;
	
	StartRefreshCore();
	
	return *this;
}

Chart& Chart::SetFactory(int f) {
	this->decl.factory = f;
	this->decl.arg_count = 0;
	
	StartRefreshCore();
	
	return *this;
}

void Chart::Start() {
	if (keep_at_end) shift = 0;
	if (!is_refreshing)
		Thread::Start(THISBACK(StartThread));
}

void Chart::StartThread() {
	is_refreshing = true;
	try {
		refresh_lock.Enter();
		RefreshCoreData(false);
		refresh_lock.Leave();
	}
	catch (ConfExc e) {
		
	}
	catch (DataExc e) {
		
	}
	is_refreshing = false;
	
	PostRefresh();
}

GraphCtrl& Chart::AddGraph(Ptr<CoreIO> src) {
	GraphCtrl& g = graphs.Add();
	g.id = graphs.GetCount() - 1;
	g.WhenTimeValueTool = THISBACK(SetTimeValueTool);
	g.WhenMouseMove = THISBACK(GraphMouseMove);
	g.SetRightOffset(right_offset);
	g.chart = this;
	g.AddSource(src);
	split << g;
	return g;
}

void Chart::SetGraph() {
	ASSERT(core);
	Core& c = *core->core;
	tf = c.GetTf();
	ClearCores();
	DataBridge* src_cast = dynamic_cast<DataBridge*>(&c);
	if (src_cast) {
		bardata = src_cast;
		GraphCtrl& main = AddGraph(bardata);
	} else {
		bardata = c.GetDataBridge();
		ASSERT(bardata);
		GraphCtrl& main = AddGraph(bardata);
		bool separate_window = c.IsCoreSeparateWindow();
		if (!separate_window) {
			main.AddSource(&c);
		} else {
			AddGraph(&c);
			split.SetPos(8000);
		}
	}
}

void Chart::ClearCores() {
	split.Clear();
	graphs.Clear();
}

void Chart::Data() {
	if (keep_at_end) shift = 0;
	Refresh();
}

void Chart::SetTimeValueTool(bool enable) {
	for(int i = 0; i < graphs.GetCount(); i++) {
		GraphCtrl& graph = graphs[i];
		graph.ShowTimeValueTool(enable);
	}
	Refresh();
}

void Chart::GraphMouseMove(Point pt, GraphCtrl* g) {
	for(int i = 0; i < graphs.GetCount(); i++) {
		graphs[i].GotMouseMove(pt, g);
	}
	
}

void Chart::SetRightOffset(bool enable) {
	right_offset = enable;
	for(int i = 0; i < graphs.GetCount(); i++) {
		GraphCtrl& graph = graphs[i];
		graph.SetRightOffset(right_offset);
		graph.Refresh();
	}
}

void Chart::SetKeepAtEnd(bool enable) {
	keep_at_end = enable;
}

void Chart::Settings() {
	if (!core) return;
	
	System& sys = GetSystem();
	
	One<TopWindow> tw;
	bool save = false;
	tw.Create();
	
	tw->Title("Configure arguments");
	Button ok;
	ParentCtrl ctrl;
	Array<Upp::Label> labels;
	Array<EditDoubleSpin> edits;
	ok.SetLabel("OK");
	tw->Add(ctrl.HSizePos().VSizePos(0,30));
	tw->Add(ok.BottomPos(3,24).RightPos(3, 100));
	ok.WhenAction << [&] () {
		save = true;
		tw->Close();
	};
	
	ArgChanger reg;
	reg.SetLoading();
	core->core->IO(reg);
	
	Size sz(320, reg.args.GetCount()*30 + 50);
	tw->SetRect(sz);
	int xoff = (int)(sz.cx * 0.5);
	
	for(int i = 0; i < reg.args.GetCount(); i++) {
		Upp::Label& lbl = labels.Add();
		lbl.SetLabel(reg.keys[i]);
		lbl.SetAlign(ALIGN_RIGHT);
		EditDoubleSpin& edit = edits.Add();
		lbl.SetRect(4, i*30, xoff-8, 30);
		edit.SetRect(xoff, i*30, sz.cx-xoff, 30);
		edit.SetData(reg.args[i]);
		edit.WhenEnter = ok.WhenAction;
		ctrl.Add(lbl);
		ctrl.Add(edit);
	}
	
	tw->Run();
	tw.Clear();
	
	if (save) {
		decl.arg_count = 0;
		for(int i = 0; i < reg.args.GetCount(); i++)
			decl.AddArg(edits[i].GetData());
		Init(symbol, decl, tf);
	}
}

}
