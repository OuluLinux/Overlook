#ifndef _Overlook_Overlook_h_
#define _Overlook_Overlook_h_



#include <Core/Core.h>
#include <CtrlLib/CtrlLib.h>
#include <Docking/Docking.h>
#include <plugin/libmt/libmt.h>
#include <SubWindowCtrl/SubWindowCtrl.h>
#include <PushNotification/PushNotification.h>
#include <MailClient/IMAPClient.h>
#include <ConvNet/ConvNet.h>
#include <ConvNetCtrl/ConvNetCtrl.h>
using namespace Upp;


#define LAYOUTFILE <Overlook/Overlook.lay>
#include <CtrlCore/lay.h>

#include "Optimizer.h"
#include <OverlookCore/Common.h>
#include "SimBroker.h"
#include <OverlookCore/System.h>
#include <OverlookCore/Calendar.h>
#include <OverlookCore/Core.h>
#include <OverlookCore/Utils.h>   // ValueChange moved to core pkg 2026-12-24 (factory-table split)
#include <OverlookCore/HistoricalData.h>
#include <OverlookCore/DataBridge.h>
#include <OverlookCore/CoreList.h>
#include <OverlookCore/Indicators.h>
#include "AriaScraper.h"
// Graph stack lives in the middle-layer package since 2026-12-25 (headless
// dump split -- see src/OverlookGraph/OverlookGraph.upp description).
#include <OverlookGraph/GraphCtrl.h>
#include <OverlookGraph/Chart.h>
#include "Dialogs.h"
#include "MarketWatch.h"
#include "Navigator.h"
#include "Speculation.h"
#include "ChartManager.h"
#include "Arbitrage.h"
#include "Server.h"
#include "Advisors.h"
#include "PatternMatch.h"
#include "Scripts.h"
#include "Neural.h"


namespace Overlook {
using namespace libmt;

void WriteKeepalive();

struct AssetGraphDislay : public Display {
	virtual void Paint(Draw& w, const Rect& r, const Value& q, Color ink, Color paper, dword style) const;
};


class OptionWindow : public WithOptions<TopWindow> {
	
	
public:
	OptionWindow();
	
	
};


class NewScriptDialog : public TopWindow {
	Upp::Label scriptlbl;
	DropList script;
	Array<Upp::Label> arglabels;
	Array<EditIntSpin> argctrls;
	Button ok, cancel;
	
public:
	typedef NewScriptDialog CLASSNAME;
	NewScriptDialog();
	
	void RefreshArgs();
	int GetFactory() const {return script.GetIndex();}
	int GetArgCount() const {return arglabels.GetCount();}
	int GetArg(int i) const {return argctrls[i].GetData();}
	
	bool is_ok = false;
};

struct ProfileGroup : Moveable<ProfileGroup> {
	FactoryDeclaration decl;
	Rect rect;
	int shift = 0, symbol = 0, tf = 0, type = 0;
	bool right_offset = 0, keep_at_end = 0, is_maximized = 0;
	
	void Serialize(Stream& s) {s % decl % rect % shift % symbol % tf % type % right_offset % keep_at_end % is_maximized;}
};

struct Profile : Moveable<Profile> {
	Vector<ProfileGroup>	charts;
	
	void Serialize(Stream& s) {s % charts;}
};

// Class for main gui of forex
class Overlook : public DockWindow {
	
	
protected:
	
	// Vars
	Array<CommonCtrl> commons;
	Profile current_profile;
	VectorMap<String, Vector<int> > symbol_menu_items;
	ChartManager cman;
	Navigator nav;
	MarketWatch watch;
	CtrlCallbacks<ArrayCtrl> trade, trade_history, exposure, joblist, debuglist;
	CtrlCallbacks<Splitter> jobs_hsplit;
	//CtrlCallbacks<ArbitrageCtrl> arb;
	ParentCtrl job_ctrl;
	Ctrl* prev_job_ctrl = NULL;
	StatusBar status;
	InfoCtrl account, network;
	ToolBar tool;
	ButtonOption right_offset, keep_at_end;
	Array<ButtonOption> tf_buttons;
	TimeCallback statusbar_cb;
	Button add_symindi;
	Vector<int> symindi_args;
	MenuBar menu;
	TimeStop mt_refresh, runtime;
	Id thrd_id, thrd_job_id;
	Id sym;
	
	// Protected main functions to prevent direct (wrong) usage
	void ToggleRightOffset();
	void ToggleKeepAtEnd();
	void ActiveWindowChanged();
	void PriceUpdated();
	void OpenSymbolMenu();
	void SymbolMenu(Bar& bar);
	int  GetTimeframeIndex();
	void DeepRefresh();
	
public:
	
	// Ctors
	typedef Overlook CLASSNAME;
	Overlook();
	~Overlook();
	void Deinit();
	
	// Main funcs
	void SetMenuBar(MenuBar& bar);
	void MainMenu(Bar& bar);
	void FileMenu(Bar& bar);
    void Exit();
	
	void ViewMenu(Bar& bar);
	void InsertMenu(Bar& bar);
	void ChartMenu(Bar& bar);
	void ToolMenu(Bar& bar);
	void WindowMenu(Bar& bar);
	void HelpMenu(Bar& bar);
	void SubBar(Bar& bar);
	void TradeMenu(Bar& bar);
	
	// Menu items
	
	void FullScreen();
	void ChartProperties();
	void NewOrder();
	void RunScript();
	void HistoryCenter();
	void GlobalVariables();
	void MetaEditor();   // G6 task 042: Tools > MetaQuotes Language Editor -> launch real MetaEditor via core seam
	void InsertChartObject(int type);   // G5a: Insert-menu object creation at cursor
	void RepaintVisibleChart();         // G5a: facade WhenObjectsChanged target
	void MenuChartObjectProps(int sym, int tf, const ChartObject& co);  // seam: middle-layer props request -> GUI dialog
	void Options();
	void TileWindow();
	void TileWindowVert();
	void CloseWindow();
	void HelpTopics();
	void About();
	
	// Core functions
	virtual void DockInit();
	virtual void TradeRightDown(Point, dword) {MenuBar::Execute(THISBACK(TradeMenu));}
	void RefreshData();
	void DeepRefreshData();
	void PostRefreshData() {PostCallback(THISBACK(RefreshData));}
	void Data();
	Chart& OpenChart(int symbol, int indi=0, int tf=-1);
	Chart& OpenChart(int symbol, const FactoryDeclaration& decl, int tf=-1);
	Chart* GetChart(int i);
	void OpenChartFromList() {OpenChart(trade.GetCursor());}
	void OpenSpeculation();
	void SetFactory(int f);
	void SetTimeframe(int tf_id);
	void RefreshCalendar();
	void RefreshTrades();
	void RefreshExposure();
	void RefreshTradesHistory();
	void RefreshJobs();
	void RefreshDebug();
	void MenuNewOrder();
	void MenuCloseOrder();
	void MenuModifyOrder();
	void ToggleFullScreen() {TopWindow::FullScreen(!IsFullScreen());}
	void LoadPreviousProfile();
	void StorePreviousProfile();
	void SaveProfile();
	void LoadAdvisorProfile();
	void LoadMajorPairProfile(int tf);
	void LoadMajorCurrencyProfile(int tf);
	void LoadMajorActiveNetProfile(int tf);
	void LoadOpenOrderCharts();
	void LoadSymbolProfile(int sym, int tf, int factory=-1);
	void LoadProfile(Profile& profile);
	void StoreProfile(Profile& profile);
	void SetProfileFromFile(String path);
	void LoadProfileFromFile(Profile& profile, String path);
	void StoreProfileToFile(Profile& profile, String path);
	void OpenChartBars(int symbol) {OpenChart(symbol);}
	void RefreshCommon();
	
	// Public vars
	Callback WhenExit;
	
};

inline ::Overlook::Overlook& GetOverlook() {return Single<::Overlook::Overlook>();}

}

#endif
	