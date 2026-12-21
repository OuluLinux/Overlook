#include "Overlook.h"

namespace Overlook {

Chart::Chart() {
	right_offset = false;
	keep_at_end = true;
	tf = -1;
	
	Add(split.VSizePos().HSizePos());
	
	split.Vert();
	
	div = 8;
	shift = 0;
}

Chart::~Chart() {
	refresh_lock.Enter();
	refresh_lock.Leave();
	// TEMP(budget-trace): destruction is one of only two release sources --
	// pin it to the audit trail while the acquisition gap is under diagnosis.
	ReleaseLog("TRC(chart) dtor sym=" + IntStr(symbol) + " tf=" + IntStr(tf) + " held=" + IntStr(held_cores.GetCount()) + " queue=" + IntStr(work_queue.GetCount()));
	// Runtime memory streaming: hand the chart's core references back so the
	// budget manager can treat the chain as idle (eviction candidate under cap).
	ReleaseHeldCores();
}

void Chart::Init(int symbol, const FactoryDeclaration& decl, int tf) {
	this->decl = decl;
	this->symbol = symbol;
	this->tf = tf;
	
	Title("Loading...");
	PostCallback(THISBACK(Data));
	
	StartRefreshCore();
}

void Chart::StartRefreshCore() {
	Thread::Start(THISBACK(RefreshCore));
}

void Chart::RefreshCore() {
	System& sys = GetSystem();

	// TEMP(budget-trace): full lifecycle visibility while the acquire/release
	// coverage gap is diagnosed (LOG is release-gated; ReleaseLog is not).
	ReleaseLog("TRC(chart) RefreshCore enter sym=" + IntStr(symbol) + " tf=" + IntStr(tf) + " factory=" + IntStr(decl.factory));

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
			ReleaseLog("TRC(chart) acquired sym=" + IntStr(symbol) + " tf=" + IntStr(tf) + " queue=" + IntStr(work_queue.GetCount()) + " held_before=" + IntStr(held_cores.GetCount()));
			ReleaseHeldCores();
			held_cores.SetCount(work_queue.GetCount());
			for(int q = 0; q < work_queue.GetCount(); q++)
				held_cores[q] = work_queue[q]->core ? work_queue[q]->core.Get() : NULL;
		}
		else
			ReleaseLog("TRC(chart) SKIP-acquire (empty queue) sym=" + IntStr(symbol) + " tf=" + IntStr(tf));

		// TEMP(graph-empty): trace what the queue produced for this chart
		if (work_queue.IsEmpty() || !work_queue.Top()->core) {
			LOG("TEMP(chart) RefreshCore: EMPTY work queue -- nothing to draw (sym=" << symbol << " tf=" << tf << " factory=" << decl.factory << ")");
			work_queue.Clear(); refresh_lock.Leave(); return;
		}

		core = work_queue.Top();
		bardata = 0;

		title = sys.GetSymbol(symbol) + ", " + sys.GetPeriodString(tf);
		Title(title);

		// TEMP(graph-empty): data volume of the resolved core chain
		LOG("TEMP(chart) RefreshCore: queue=" << work_queue.GetCount() << " sym=" << symbol << " tf=" << tf << " factory=" << decl.factory);
		LOG("TEMP(chart)   top core: factory=" << core->core->GetFactory() << " bars=" << core->core->GetBars() << " outputs=" << core->core->GetOutputCount() << " buffers=" << core->core->GetBufferCount());
		for(int q = 0; q < work_queue.GetCount(); q++)
			LOG("TEMP(chart)   queue[" << q << "]: factory=" << work_queue[q]->core->GetFactory() << " sym=" << work_queue[q]->core->GetSymbol() << " tf=" << work_queue[q]->core->GetTimeframe() << " bars=" << work_queue[q]->core->GetBars());
		
		PostCallback(THISBACK(SetGraph));
		PostCallback(THISBACK(Data));
	}
	catch (ConfExc e) {
		// TEMP(budget-trace): this catch was a silent black hole -- a chart that
		// fails here never acquires refs yet stays on screen via old callbacks.
		ReleaseLog("TRC(chart) ConfExc swallowed sym=" + IntStr(symbol) + " tf=" + IntStr(tf) + " msg=" + String(e));
	}
	catch (...) {
		ReleaseLog("TRC(chart) unknown exception in RefreshCore sym=" + IntStr(symbol) + " tf=" + IntStr(tf));
		throw;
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
		// TEMP(graph-empty): record the DataBridge resolution before the ASSERT can fire
		LOG("TEMP(chart) SetGraph: indicator core factory=" << c.GetFactory() << " bars=" << c.GetBars() << " -> bardata=" << (void*)bardata << " separate_window=" << c.IsCoreSeparateWindow());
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
