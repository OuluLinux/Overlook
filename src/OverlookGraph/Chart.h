#ifndef _Overlook_Chart_h_
#define _Overlook_Chart_h_

// Self-contained middle-layer header (package split 2026-12-25): toolkit +
// data includes spelled out because Overlook.h no longer backs this file.
#include <CtrlLib/CtrlLib.h>
#include <SubWindowCtrl/SubWindowCtrl.h>
#include <OverlookCore/Common.h>    // CacheBudget, GetOverlookFile
#include <OverlookCore/Core.h>      // Ptr<CoreItem>, FactoryDeclaration

#include "ChartTheme.h"
#include "ChartObjects.h"   // G5a: shared ObjStore replaces the dormant per-window Array

namespace Overlook {

class ChartManager;
class Core;
class DataBridge;
class GraphCtrl;   // explicit fwd-decl (task 044): clang rejects the friend-only injection MSVC tolerated

class Chart : public SubWindowCtrl {

protected:
	friend class Overlook;
	friend class GraphCtrl;

	// G5a: object storage moved OUT of the window into a process-wide shared
	// store keyed by symbol+tf (Seppo ruling 2026-12-25 -- shared ownership,
	// not per-window layers). Raw pointer on purpose: stores live for the whole
	// process (registry keeps them alive), same reasoning as held_cores.
	ObjStore* obj_store = NULL;
	Vector<Ptr<CoreItem> > work_queue;
	// Runtime memory streaming: raw refs to the cores this chart currently
	// displays. Acquired with CacheBudget while shown (ineligible for eviction),
	// released on chain replacement / window teardown. Raw pointers on purpose
	// (cores live in System::data; no lifetime extension into static teardown).
	Vector<Core*> held_cores;
	Array<GraphCtrl> graphs;
	Splitter split;
	FactoryDeclaration decl;
	String title;
	int div = 0;
	int shift = 0;
	int symbol = 0, tf = 0;
	bool right_offset = 0, keep_at_end = 0;
	// Per-chart visual theme (G2 graph-theming core). Initialized from the
	// persisted store once per process in the ctor; the Properties dialog edits
	// a copy and SetTheme() applies + stores.
	ChartTheme theme;
	bool is_refreshing = false;
	Ptr<CoreItem> core;
	DataBridge* bardata = NULL;
	Mutex refresh_lock;
	
	
	void AddSeparateCore(int id, const Vector<double>& settings);
	void AddValueCore(int id, const Vector<double>& settings);
	void SetTimeValueTool(bool enable);
	void GraphMouseMove(Point pt, GraphCtrl* g);
	void Refresh0() {ParentCtrl::Refresh();}
	
public:
	typedef Chart CLASSNAME;
	Chart();
	~Chart();
	
	void PostRefresh() {PostCallback(THISBACK(Refresh0));}
	void ReleaseHeldCores() {
		// Give back every CacheBudget reference this chart holds; the cores then
		// become idle eviction candidates (oldest-released first under pressure).
		CacheBudget& budget = CacheBudget::Get();
		for(int i = 0; i < held_cores.GetCount(); i++)
			budget.Release(held_cores[i]);
		held_cores.Clear();
	}
	void ClearCores();
	GraphCtrl& AddGraph(Ptr<CoreIO> src);
	void SetGraph();
	void SetShift(int i) {shift = i;}
	void SetRightOffset(bool enable=true);
	void SetKeepAtEnd(bool enable=true);
	void Settings();
	void RefreshCore();
	void StartRefreshCore();
	void StartThread();
	void RefreshCoreData(bool store_cache);
	void OpenContextMenu() {MenuBar::Execute(THISBACK(ContextMenu));}
	void ContextMenu(Bar& bar);
	
	void Init(int symbol, const FactoryDeclaration& decl, int tf);
	virtual void Start();
	virtual void Data();
	virtual String GetTitle();
	
	// G5a: shared per-symbol+tf object store. Lazy attach covers headless
	// -diag charts constructed without Init(). GUI-thread-only callers by
	// design (windows and their paints live on the same thread).
	ObjStore& GetObjects() {
		if (!obj_store) obj_store = &GetObjStore(symbol, tf);
		return *obj_store;
	}
	// TEMP(diag): set identity without spawning refresh threads (headless -diag mode)
	void DiagSetSymbolTf(int s, int t) {symbol = s; tf = t;}
	
	Core& GetCore() {return *bardata;}
	Color GetBackground() const {return theme.background;}
	Color GetGridColor() const {return theme.grid;}
	const ChartTheme& GetTheme() const {return theme;}
	// Apply a edited theme, persist it, and repaint. Called by the Properties
	// dialog OK path (via Overlook::ChartProperties).
	void SetTheme(const ChartTheme& t);
	int GetSymbol() const {return symbol;}
	int GetTf() const {return tf;}
	int GetWidthDivider() const {return div;}
	int GetShift() const {return shift;}
	bool GetRightOffset() const {return right_offset;}
	bool GetKeepAtEnd() const {return keep_at_end;}
	int GetGraphCount() const {return graphs.GetCount();}
	const GraphCtrl& GetGraph(int i) const {return graphs[i];}
	GraphCtrl& GetGraph(int i) {return graphs[i];}
	
	Chart& SetTimeframe(int tf_id);
	Chart& SetFactory(int f);
	
};



}


#endif
