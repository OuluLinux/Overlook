#ifndef _Overlook_Dialogs_h_
#define _Overlook_Dialogs_h_

#include <CtrlLib/CtrlLib.h>
using namespace Upp;

#include <plugin/libmt/libmt.h>
// Graph-stack types referenced below (ChartTheme slots, ChartObject props
// dialog) live in the middle-layer package since 2026-12-25.
#include <OverlookGraph/ChartTheme.h>
#include <OverlookGraph/ChartObjects.h>


namespace Overlook {


// Required forward declarations
class ChartManager;
class Chart;
class BacktestSettingsDialog;


// Dialog for manual opening of the new order
class NewOrderWindow : public TopWindow {
	
protected:
	
	// Vars
	enum {VIEW_MARKETEXECUTION, VIEW_PENDINGORDER, VIEW_MODIFY, VIEW_ERROR};
	TimeCallback bidask_timer;
	double mod_point;
	double ask, bid;
	int view;
	libmt::Order modify_order;
	
	// Protected main functions to prevent direct (wrong) usage
	void RefreshBidAsk();
	void DoModifying();
	void DoModifyingPending();
	void DoDeleting();
	void HandleReturnValue(bool success);
	
public:
	
	// Ctors
	typedef NewOrderWindow CLASSNAME;
	NewOrderWindow();
	
	// Main functions
	void Init(int id);
	void PlaceOrder();
	void NewOrder(int type);
	void SetView(int i);
	void SetTypeView();
	void Data();
	void Modify(const libmt::Order& o);
	void RefreshModifyPointCopyValues();
	void CopyStopLoss();
	void CopyTakeProfit();
	void PostClose() {PostCallback(THISBACK(Close0));}
	void Close0() {Close();}
	virtual bool Key(dword key, int count);
	
	
	// Ctrls for part of the dialog
	struct Dialog : public WithNewOrderWindow<Ctrl> {Dialog() {CtrlLayout(*this);}};
	struct MarketExecution : public WithMarketExecution<Ctrl> {MarketExecution() {CtrlLayout(*this);}};
	struct PendingOrder : public WithPendingOrder<Ctrl> {PendingOrder() {CtrlLayout(*this);}};
	struct ModifyOrder : public WithModifyOrder<Ctrl> {ModifyOrder() {CtrlLayout(*this);}};
	struct ModifyPendingOrder : public WithModifyPendingOrder<Ctrl> {ModifyPendingOrder() {CtrlLayout(*this);}};
	struct ErrorMessage : public WithErrorMessage<Ctrl> {ErrorMessage() {CtrlLayout(*this);}};
	
	
	// Public vars
	Dialog diag;
	MarketExecution me;
	PendingOrder po;
	ModifyOrder mod;
	ModifyPendingOrder modp;
	ErrorMessage err;
	static Callback WhenOrdersChanged;
	
};


// Class for showing detailed info about selected symbol
class Specification : public WithSpecification<TopWindow> {
	
	// Vars
	int sym;
	
public:
	
	// Ctors
	typedef Specification CLASSNAME;
	Specification();
	
	// Main funcs
	void Init(int id);
	void Data();
	void DoClose() {Close();}
	
};


// About dialog. Info about the program.
class AboutDialog : public WithAbout<TopWindow> {
	
public:
	AboutDialog() {Title("About"); CtrlLayout(*this);}
	virtual bool Key(dword key, int count) {if (key == K_ESCAPE) {Close(); return true;} return false;}
};


// Detailed ctrl for price data
class HistoryCenter : public WithHistoryCenter<TopWindow> {

	// Vars
	ScrollBar sb;

public:

	// Ctors
	typedef HistoryCenter CLASSNAME;
	HistoryCenter();

	// Main funcs
	virtual bool Key(dword key, int count);
	void Init(int id, int tf_id);
	void Data();
	void DoClose() {Close();}

};


// Chart properties dialog ("Properties of <SYMBOL>,<TF>") -- G2 graph-theming
// core. Model surface: dialog-chart-properties (v0.7): Colors tab = scheme
// preset selector + eleven color slots (+ two wick extras kept so current
// two-tone rendering survives theming); Common tab = chart-type switch group
// (Bar / Candlesticks / Line) + display flags. Built programmatically (no .lay
// layout; the fork ships no ComboBox and ButtonOption carries no action event:
// scheme is a DropList + explicit Apply button, chart-type uses exclusive
// OptionBoxes -- visual deviations from the model's combo/radio look noted
// deliberately). Capture-time STATES were unreadable (VERIFICATIONS.md), so
// nothing copies capture selections; defaults come from ChartTheme::Default().
// NOTE: every added ctrl is a MEMBER (Add() stores pointers -- locals would
// dangle after the ctor).
class ChartPropsPage : public Ctrl {
public:
	typedef ChartPropsPage CLASSNAME;
};

class ChartPropertiesWindow : public TopWindow {

	struct SlotRow {
		const char* label;
		Color ChartTheme::* field;
		static const SlotRow* Table(int* n);
	};

	// Vars
	ChartTheme working;
	bool applied = false;
	TabCtrl tabs;
	ChartPropsPage pageColors, pageCommon;
	// Upp:: qualified: OverlookCore/Common.h defines its own Overlook::Label
	// (core data structure) which would otherwise shadow the GUI widget here.
	Upp::Label schemeLabel;
	DropList schemeDrop;
	Button applyBtn;
	Upp::Label slotLabels[13];
	EditString colorFields[13];   // fork has no FieldString; EditString suffices
	Upp::Label typeLabel, displayLabel;
	OptionBox optTypeBar, optTypeCandle, optTypeLine;
	OptionBox optGrid, optOhlc, optAskLine, optPeriodSep, optVolumes,
	          optObjDesc, optOffline, optForegroundChart, optShift,
	          optAutoscroll, optScaleFix;
	Button resetBtn, okBtn, cancelBtn;

	void BuildUI(const String& ctx_label);
	void SyncToControls(const ChartTheme& t);
	void ReadControls(ChartTheme& t) const;
	void DoSchemeApply();
	void DoOK();
	void DoReset();

public:

	// Ctors
	typedef ChartPropertiesWindow CLASSNAME;
	ChartPropertiesWindow(const ChartTheme& src, const String& ctx_label);

	// Results (read after Run())
	bool Applied() const {return applied;}
	const ChartTheme& GetResult() const {return working;}

	virtual bool Key(dword key, int count);
	void DoClose() {Close();}

};


// Global Variables window (Tools > Global Variables, F3) -- G4. Model surface
// dialog.globalVariables (v0.5, PARTIAL capture): ArrayCtrl with Variable /
// Value / Time columns + user-stated Add/Delete/Close button set. The OCR'd
// 'Delete' token on the row band stayed unresolved in the model (VERIFICATIONS
// §I), so Delete lives in the bottom bar only. Store: tmp\global-variables.txt
// (tab-separated name/value/epoch-seconds lines) -- entries survive sessions.
// Storage uses parallel vectors instead of Vector<custom struct>: this fork's
// relocation assert rejects guest-dirty members in containers (G2 lesson).
class GlobalVariablesWindow : public TopWindow {

	// Vars
	ArrayCtrl glist;
	EditString nameField, valueField;   // EditString is WString-based in this fork
	Button addBtn, deleteBtn, closeBtn;

	Index<String> names;    // unique variable names (Index enforces uniqueness)
	Vector<String> values;  // parallel to names
	Vector<int64>  times;   // creation/update time, epoch seconds

	void LoadStore();
	void SaveStore();
	void SyncFromControls();   // list cells -> values (picks up Value-column edits)
	void FillList();
	void DoAdd();
	void DoDelete();

public:

	// Ctors
	typedef GlobalVariablesWindow CLASSNAME;
	GlobalVariablesWindow();

	virtual bool Key(dword key, int count);
	void DoClose() {Close();}

};


// Chart-object properties dialog (right-click an object > Properties) -- G5b.
// Fields: Name (uniqueness-guarded by the facade on rename), Type label
// (read-only), Color / Background as hex fields (empty = theme default, i.e.
// packed -1), Style droplist (Solid/Dot/Dash), Width, Text, Show / Selectable
// checkboxes. Applies through the ChartObjects facade -- each field is one
// Set* call carrying its own save+repaint (N is tiny; noted in impl). OK
// aborts (stays open) on duplicate rename or unparseable hex.
class ChartObjectPropsWindow : public TopWindow {

	// Vars
	int sym, tf;
	String orig_name;          // store lookup key for the first apply round
	bool show_v = true, sel_v = true;   // OptionBox state mirrors (no programmatic read API needed)

	Upp::Label lblName, lblType, lblClr, lblBg, lblStyle, lblWidth, lblText, lblShow, lblSel;
	StaticText typeView;   // read-only type-name display
	EditString nameField, clrField, bgField, txtField, widthField;
	DropList styleDrop;
	OptionBox optShow, optSel;
	Button okBtn, cancelBtn;

	void BuildUI(const ChartObject& o);
	void SyncToControls(const ChartObject& o);
	void DoOK();
	void DoCancel() {Close();}

public:

	// Ctors
	typedef ChartObjectPropsWindow CLASSNAME;
	ChartObjectPropsWindow(int sym, int tf, const ChartObject& src);

	virtual bool Key(dword key, int count);
	void DoClose() {Close();}

};

}


#endif
