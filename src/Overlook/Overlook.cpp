#include "Overlook.h"
#include <OverlookCore/ExternalEditor.h>   // G6 task 042: Tools row -> real-MetaEditor handoff seam

namespace Overlook {

void WriteKeepalive() {
	FileOut fout(GetOverlookFile("keepalive.bin"));
	Time t = GetSysTime(); fout % t;
}

#define TOPICFILE <Overlook/app.tpp/all.i>
#include <Core/topic_group.h>


Overlook::Overlook() : watch(this) {
	MaximizeBox().MinimizeBox().Sizeable();
	Icon(OverlookImg::icon());
	Title("Overlook");
	
	Add(cman.SizePos());
	
	AddFrame(menu);
	AddFrame(tool);
	AddFrame(status);
	
	menu.Set(THISBACK(MainMenu));
	tool.Set(THISBACK(SubBar));
	
	right_offset.SetImage(OverlookImg::right_offset());
	keep_at_end.SetImage(OverlookImg::keep_at_end());
	
	right_offset.WhenAction = THISBACK(ToggleRightOffset);
	keep_at_end.WhenAction = THISBACK(ToggleKeepAtEnd);
	
	status.AddFrame(account.Left(200));
	status.AddFrame(network.Right(200));
	
	cman.WhenActiveWindowChanges = THISBACK(ActiveWindowChanged);

	// G5a: every chart-object mutation through the facade (Insert menu now,
	// future MQL intrinsics later) repaints the visible chart. THISBACK form --
	// raw lambdas do not implicitly convert to this fork's CallbackN.
	ChartObjects::WhenObjectsChanged = THISBACK(RepaintVisibleChart);

	// Package-split seam (2026-12-25): GraphCtrl (middle layer) cannot see the
	// GUI Dialogs -- the right-click Properties action routes through this
	// callback so headless graph contexts stay dialog-free.
	ChartObjects::WhenRequestObjectProps = THISBACK(MenuChartObjectProps);

	watch.WhenOpenChart = THISBACK(OpenChartBars);
	
	NewOrderWindow::WhenOrdersChanged = THISBACK(Data);
	
	
	trade.AddColumn ( "Order" );
	trade.AddColumn ( "Time" );
	trade.AddColumn ( "Type" );
	trade.AddColumn ( "Size" );
	trade.AddColumn ( "Symbol" );
	trade.AddColumn ( "Price" );
	trade.AddColumn ( "S / L" );
	trade.AddColumn ( "T / P" );
	trade.AddColumn ( "Price" );
	trade.AddColumn ( "Commission" );
	trade.AddColumn ( "Swap" );
	trade.AddColumn ( "Profit" );
	trade.AddColumn ( "Profit / 0.01 lot" );
	trade.AddIndex(sym);
	trade.ColumnWidths ( "5 5 3 3 3 3 3 3 3 3 3 5 3" );
	trade.WhenLeftDouble << THISBACK(OpenChartFromList);
	trade.WhenRightDown = THISBACK(TradeRightDown);
	
	exposure.AddColumn("Asset");
	exposure.AddColumn("Volume");
	exposure.AddColumn("Rate");
	exposure.AddColumn("USD");
	exposure.AddColumn("Graph");
	exposure.ColumnWidths("1 1 1 1 1");
	
	trade_history.AddColumn("Order");
	trade_history.AddColumn("Time");
	trade_history.AddColumn("Type");
	trade_history.AddColumn("Size");
	trade_history.AddColumn("Symbol");
	trade_history.AddColumn("Price");
	trade_history.AddColumn("S / L");
	trade_history.AddColumn("T / P");
	trade_history.AddColumn("Time");
	trade_history.AddColumn("Price");
	trade_history.AddColumn("Swap");
	trade_history.AddColumn("Profit");
	
	add_symindi.SetLabel("+");
	add_symindi.WhenAction = THISBACK(OpenSymbolMenu);
	
	add_symindi.Tip("Create a new chart");
	right_offset.Tip("Shift end of the chart from right border");
	keep_at_end.Tip("Scroll the chart to the end on tick incoming");
	
	cman.Init();
	
	nav.Init();
	nav.WhenFactory		= THISBACK(SetFactory);
	
	jobs_hsplit.Horz();
	jobs_hsplit << joblist << job_ctrl;
	jobs_hsplit.SetPos(2500);
	joblist.AddIndex(thrd_id);
	joblist.AddIndex(thrd_job_id);
	joblist.AddColumn("Symbol");
	joblist.AddColumn("Tf");
	joblist.AddColumn("Title");
	joblist.AddColumn("Phase");
	joblist.AddColumn("Progress");
	joblist.ColumnWidths("3 1 5 3 4");
	joblist << THISBACK(Data);
	
	debuglist.AddColumn("File");
	debuglist.AddColumn("Line");
	debuglist.AddColumn("Symbol");
	debuglist.AddColumn("Timeframe");
	debuglist.AddColumn("Source line");
	debuglist.ColumnWidths("6 1 2 2 24");
	
	LoadPreviousProfile();
	PostRefreshData();
	
	cman.WhenWindowClose << THISBACK(StorePreviousProfile);
	
	Maximize();
}

Overlook::~Overlook() {
	
}

void Overlook::Deinit() {
	StorePreviousProfile();
}

void Overlook::DockInit() {
#ifndef PLATFORM_WIN32
	// Linux/GTK port seam (task 16/45 review session, three live coredumps
	// 2026-12-30): DockWindow::State(Ctrl::OPEN) fires synchronously from
	// GtkCreate right after gtk_widget_show_all -- the WM configure event that
	// allocates real geometry may arrive arbitrarily late (or never, on a
	// disconnected X session). The zero-size dock math that used to SIGFPE
	// here is now guarded inside BazaarCore's Splitter::ClientToPos (see
	// patches/CtrlLib.patch), so the body below runs safely at any geometry;
	// all that is left to do app-side is re-assert the maximize the
	// constructor requested: TopWindow::SetMode is a no-op before the
	// GtkWidget exists (ctor runs pre-Open), and unlike the Win32 backend
	// (TopWin32.cpp re-calls Maximize post-open) GTK never replays the pending
	// mode. At DOCK_INIT the window IS realized (GtkCreate showed it before
	// StateH(OPEN)), so gtk_window_maximize now reaches the WM.
	Maximize();
#endif
	System& sys = GetSystem();
	DockLeft(Dockable(watch, "Market Watch").SizeHint(Size(300, 200)));
	DockLeft(Dockable(nav, "Navigator").SizeHint(Size(300, 200)));
	
	DockableCtrl& last = Dockable(debuglist, "Debug").SizeHint(Size(300, 200));
	DockBottom(last);
	for(int i = sys.CommonFactories().GetCount()-1; i >= 0; i--) {
		Ctrl& c = *sys.CommonFactories()[i].c();
		Tabify(last, Dockable(c, sys.CommonFactories()[i].a).SizeHint(Size(300, 200)));
	}
	Tabify(last, Dockable(jobs_hsplit, "Jobs").SizeHint(Size(300, 200)));
	Tabify(last, Dockable(trade_history, "History").SizeHint(Size(300, 200)));
	Tabify(last, Dockable(exposure, "Exposure").SizeHint(Size(300, 200)));
	Tabify(last, Dockable(trade, "Terminal").SizeHint(Size(300, 200)));
	
	
	debuglist		.WhenVisible << THISBACK(Data);
	jobs_hsplit		.WhenVisible << THISBACK(Data);
	trade_history	.WhenVisible << THISBACK(Data);
	exposure		.WhenVisible << THISBACK(Data);
	trade			.WhenVisible << THISBACK(Data);
}

int Overlook::GetTimeframeIndex() {
	for(int i = 0; i < tf_buttons.GetCount(); i++)
		if (tf_buttons[i].Get())
			return i;
	return 0;
}

void Overlook::SetMenuBar(MenuBar& bar) {
	bar.Set(THISBACK(MainMenu));
}



void Overlook::Exit() {
	WhenExit();
}

void Overlook::MainMenu(Bar& bar) {
	bar.Add("File", THISBACK(FileMenu));
	bar.Add("View", THISBACK(ViewMenu));
	bar.Add("Insert", THISBACK(InsertMenu));
	bar.Add("Charts", THISBACK(ChartMenu));
	bar.Add("Tools", THISBACK(ToolMenu));
	bar.Add("Window", THISBACK(WindowMenu));
	bar.Add("Help", THISBACK(HelpMenu));
}

// ============================================================================
// G1 menubar-stub pass (2026-12-24, per Seppo: "The whole menubar should be
// made already as stub. Implementation later."). Source of truth: MT4 GUI
// model v0.7 screens/menu-*.xml (item order + separators reproduced exactly).
// Convention:
//   - Items WITHOUT a working Overlook counterpart are added DISABLED
//     (grey, inert) -- they mark the planned surface; the implementation
//     phase wires them one by one.
//   - Items WITH working Overlook behavior keep their handlers/keys/labels
//     untouched (keep-existing rule), placed at their model positions.
//   - Group titles the captures did not show are INFERRED from MT4 domain
//     knowledge and flagged inline (verification checklist pending).
//   - Accel texts follow the model where they do not collide with an existing
//     working Overlook binding; collisions are noted inline and left unset.
// ============================================================================

void Overlook::FileMenu(Bar& bar) {
	bar.Add(false, "New Chart", Callback());
	bar.Add(false, "Open Offline", Callback());
	// Model shows a submenu marker here but no modeled target surface -> inert command stub.
	bar.Add(false, "Open Deleted", Callback());
	bar.Sub("Profiles", [=](Bar& bar) {
		bar.Add("Save As", THISBACK(SaveProfile));
		bar.Separator();
		bar.Add("Load default advisor profile", THISBACK(LoadAdvisorProfile));
		bar.Add("Load open order charts", THISBACK(LoadOpenOrderCharts));
		bar.Separator();

		String profile_dir = GetOverlookFile("Profiles");
		RealizeDirectory(profile_dir);
		FindFile ff;
		ff.Search(AppendFileName(profile_dir, "*"));
		do {
			String path = ff.GetPath();
			String fname = GetFileTitle(path);
			if (FileExists(path))
				bar.Add(fname, THISBACK1(SetProfileFromFile, path));
		} while (ff.Next());
	});
	// Model accel Ctrl+F4 duplicates the working Window-menu "Close Window" binding;
	// shown here for parity, inert while the item is disabled.
	bar.Add(false, "Close", Callback()).Key(K_CTRL | K_F4);
	bar.Add(false, "Save As", Callback()).Key(K_CTRL | K_S);
	bar.Add(false, "Save As Picture...", Callback());
	bar.Separator();
	bar.Add(false, "Open Data Folder", Callback());
	bar.Separator();
	bar.Add(false, "Open an Account", Callback());
	bar.Add(false, "Login to Trade Account", Callback());
	bar.Add(false, "Login to Web Trader", Callback());
	bar.Add(false, "Login to MQL5.community", Callback());
	bar.Separator();
	bar.Add(false, "Print Setup...", Callback());
	bar.Add(false, "Print Preview", Callback());
	bar.Add(false, "Print...", Callback()).Key(K_CTRL | K_P);
	bar.Separator();
	bar.Add("Exit", THISBACK(Exit));
}

void Overlook::ViewMenu(Bar& bar) {
	// Model order first (G1 stub pass); checkmark STATES deferred to the
	// implementation phase (disabled stubs cannot carry meaningful checks yet).
	// Model shows Languages as a submenu with no modeled target -> inert command stub.
	bar.Add(false, "Languages", Callback());
	bar.Separator();
	bar.Sub("Toolbars", [](Bar& b) {
		b.Add(false, "Customize", Callback());
	});
	bar.Add(false, "Status Bar", Callback());
	bar.Add(false, "Charts Bar", Callback());
	bar.Separator();
	// Accels per model; several may duplicate working Overlook panel toggles
	// bound elsewhere -- harmless while these items stay disabled, revisit when wired.
	bar.Add(false, "Symbols", Callback()).Key(K_CTRL | K_U);
	bar.Add(false, "Market Watch", Callback()).Key(K_CTRL | K_M);
	bar.Add(false, "Data Window", Callback()).Key(K_CTRL | K_D);
	bar.Add(false, "Navigator", Callback()).Key(K_CTRL | K_N);
	bar.Add(false, "Terminal", Callback()).Key(K_CTRL | K_T);
	bar.Add(false, "Strategy Tester", Callback()).Key(K_CTRL | K_R);
	bar.Add(false, "Chats", Callback()).Key(K_ALT | K_M);
	bar.Separator();
	bar.Add("Full Screen", THISBACK(ToggleFullScreen)).Key(K_F11);

	// --- Overlook-specific working entries (keep-existing rule) ---
	bar.Separator();
	bar.Add("Speculation view", THISBACK(OpenSpeculation)).Key(K_F2);
	bar.Separator();
	bar.Add("Load major pairs M1", THISBACK1(LoadMajorPairProfile, 0)).Key(K_SHIFT_1);
	bar.Add("Load major pairs M15", THISBACK1(LoadMajorPairProfile, 2)).Key(K_SHIFT_2);
	bar.Add("Load major pairs H1", THISBACK1(LoadMajorPairProfile, 4)).Key(K_SHIFT_3);
	bar.Add("Load major pairs H4", THISBACK1(LoadMajorPairProfile, 5)).Key(K_SHIFT_4);
	bar.Add("Load major pairs D1", THISBACK1(LoadMajorPairProfile, 6)).Key(K_SHIFT_5);
	bar.Add("Load major currencies M1", THISBACK1(LoadMajorCurrencyProfile, 0)).Key(K_CTRL_1);
	bar.Add("Load major currencies M15", THISBACK1(LoadMajorCurrencyProfile, 2)).Key(K_CTRL_2);
	bar.Add("Load major currencies H1", THISBACK1(LoadMajorCurrencyProfile, 4)).Key(K_CTRL_3);
	bar.Add("Load major currencies H4", THISBACK1(LoadMajorCurrencyProfile, 5)).Key(K_CTRL_4);
	bar.Add("Load major currencies D1", THISBACK1(LoadMajorCurrencyProfile, 6)).Key(K_CTRL_5);
	bar.Add("Load active network M1", THISBACK1(LoadMajorActiveNetProfile, 0)).Key(K_SHIFT_CTRL_1);
	bar.Add("Load active network M15", THISBACK1(LoadMajorActiveNetProfile, 2)).Key(K_SHIFT_CTRL_2);
	bar.Add("Load active network H1", THISBACK1(LoadMajorActiveNetProfile, 4)).Key(K_SHIFT_CTRL_3);
	bar.Add("Load active network H4", THISBACK1(LoadMajorActiveNetProfile, 5)).Key(K_SHIFT_CTRL_4);
	bar.Add("Load active network D1", THISBACK1(LoadMajorActiveNetProfile, 6)).Key(K_SHIFT_CTRL_5);
	
}

void Overlook::InsertMenu(Bar& bar) {
	// G1 stub pass: full Insert subtree from model v0.7. Root group titles were
	// NOT captured (VERIFICATIONS open question); Lines/Channels/Gann/Fibonacci/
	// Shapes/Marks are INFERRED from MT4 domain knowledge -- pending confirmation.
	// The indicator root's extra leading rows in the capture are a flagged
	// "phantom row" anomaly and are deliberately not modeled. Indicator leaves
	// stay inert; object-tool leaves went live per-tier in G5a (see below).
	bar.Sub("Indicators", [](Bar& b) {
		b.Sub("Trend", [](Bar& sb) {
			sb.Add(false, "Average Directional Movement Index", Callback());
			sb.Add(false, "Bollinger Bands", Callback());
			sb.Add(false, "Envelopes", Callback());
			sb.Add(false, "Ichimoku Kinko Hyo", Callback());
			sb.Add(false, "Moving Average", Callback());
			sb.Add(false, "Parabolic SAR", Callback());
			sb.Add(false, "Standard Deviation", Callback());
		});
		b.Sub("Oscillators", [](Bar& sb) {
			sb.Add(false, "Average True Range", Callback());
			sb.Add(false, "Bears Power", Callback());
			sb.Add(false, "Bulls Power", Callback());
			sb.Add(false, "Commodity Channel Index", Callback());
			sb.Add(false, "DeMarker", Callback());
			sb.Add(false, "Force Index", Callback());
			sb.Add(false, "MACD", Callback());
			sb.Add(false, "Momentum", Callback());
			sb.Add(false, "Moving Average of Oscillator", Callback());
			sb.Add(false, "Relative Strength Index", Callback());
			sb.Add(false, "Relative Vigor Index", Callback());
			sb.Add(false, "Stochastic Oscillator", Callback());
			sb.Add(false, "Williams' Percent Range", Callback());
		});
		b.Sub("Volumes", [](Bar& sb) {
			sb.Add(false, "Accumulation/Distribution", Callback());
			sb.Add(false, "Money Flow Index", Callback());
			sb.Add(false, "On Balance Volume", Callback());
			sb.Add(false, "Volumes", Callback());
		});
		b.Sub("Bill Williams", [](Bar& sb) {
			sb.Add(false, "Accelerator Oscillator", Callback());
			sb.Add(false, "Alligator", Callback());
			sb.Add(false, "Awesome Oscillator", Callback());
			sb.Add(false, "Fractals", Callback());
			sb.Add(false, "Gator Oscillator", Callback());
			sb.Add(false, "Market Facilitation Index", Callback());
		});
		// Custom group = install-specific indicator list captured on this terminal
		// (model status: partial); rows kept as labels only.
		b.Sub("Custom", [](Bar& sb) {
			sb.Add(false, "Accelerator", Callback());
			sb.Add(false, "Accumulation", Callback());
			sb.Add(false, "Alligator", Callback());
			sb.Add(false, "ATR", Callback());
			sb.Add(false, "Awesome", Callback());
			sb.Add(false, "Bands", Callback());
			sb.Add(false, "Bears", Callback());
			sb.Add(false, "Bulls", Callback());
			sb.Add(false, "CCI", Callback());
			sb.Add(false, "Custom Moving Averages", Callback());
			sb.Add(false, "SimplePanel", Callback());
			sb.Add(false, "Heiken Ashi", Callback());
			sb.Add(false, "Ichimoku", Callback());
			sb.Add(false, "iExposure", Callback());
			sb.Add(false, "MACD", Callback());
			sb.Add(false, "Momentum", Callback());
			sb.Add(false, "OsMA", Callback());
			sb.Add(false, "Parabolic", Callback());
			sb.Add(false, "RSI", Callback());
			sb.Add(false, "Stochastic", Callback());
			sb.Add(false, "Zigzag", Callback());
		});
	});
	// --- object-tool groups ---------------------------------------------------
	// G5a: tier-1 geometry leaves are LIVE -- each creates its object at the
	// last cursor position via Overlook::InsertChartObject -> facade -> shared
	// per-symbol+tf store (persistence + repaint ride the facade path). Group
	// titles remain INFERRED (never captured; VERIFICATIONS open question).
	// "Trendline by Single" maps to OBJ_RAY [I] -- single-anchor directional
	// line is the closest MT4-domain reading of the OCR-verbatim capture text.
	bar.Sub("Lines", [=](Bar& b) {
		b.Add(true, "Vertical Line", [=] { InsertChartObject(OBJ_VLINE); });
		b.Add(true, "Horizontal Line", [=] { InsertChartObject(OBJ_HLINE); });
		b.Add(true, "Trendline", [=] { InsertChartObject(OBJ_TREND); });
		// Capture reads "Trendline by Sngle" (OCR-verbatim); corrected spelling here.
		b.Add(true, "Trendline by Single", [=] { InsertChartObject(OBJ_RAY); });
	});
	// Tier-2 derived families stay DISABLED/inert until G5c (design tmp/27 S6):
	// their geometry is computed from base anchors and needs its own paint work.
	bar.Sub("Channels", [=](Bar& b) {   // G5c: channels group live (one OBJ per leaf)
		b.Add(true, "Fibonacci", [=] { InsertChartObject(OBJ_FIBO_CHANNEL); });
		b.Add(true, "Linear Regression", [=] { InsertChartObject(OBJ_REGRESSION_CHANNEL); });
		b.Add(true, "Equidistant", [=] { InsertChartObject(OBJ_EQUIDISTANT_CHANNEL); });
		b.Add(true, "Standard Deviation", [=] { InsertChartObject(OBJ_STDDEV_CHANNEL); });
	});
	bar.Sub("Gann", [=](Bar& b) {   // G5c: gann group live (single-pivot family)
		b.Add(true, "Gann Line", [=] { InsertChartObject(OBJ_GANN_LINE); });
		b.Add(true, "Gann Fan", [=] { InsertChartObject(OBJ_GANN_FAN); });
		b.Add(true, "Gann Grid", [=] { InsertChartObject(OBJ_GANN_GRID); });
	});
	bar.Sub("Fibonacci", [=](Bar& b) {   // G5c: entire family live now
		b.Add(true, "Retracement", [=] { InsertChartObject(OBJ_FIBO_RETRACE); });
		b.Add(true, "Time Zones", [=] { InsertChartObject(OBJ_TIME_ZONES); });
		b.Add(true, "Fan", [=] { InsertChartObject(OBJ_FIBO_FAN); });
		b.Add(true, "Arcs", [=] { InsertChartObject(OBJ_FIBO_ARC); });
		b.Add(true, "Expansion", [=] { InsertChartObject(OBJ_FIBO_EXPANSION); });
	});
	bar.Sub("Shapes", [=](Bar& b) {   // G5a: live tier-1 geometry
		b.Add(true, "Rectangle", [=] { InsertChartObject(OBJ_RECTANGLE); });
		b.Add(true, "Triangle", [=] { InsertChartObject(OBJ_TRIANGLE); });
		b.Add(true, "Ellipse", [=] { InsertChartObject(OBJ_ELLIPSE); });
	});
	bar.Sub("Marks", [=](Bar& b) {    // G5a: live; glyphs are simple stand-ins pending visual spec
		b.Add(true, "Thumbs Up", [=] { InsertChartObject(OBJ_MARK_THUMBS_UP); });
		b.Add(true, "Thumbs Down", [=] { InsertChartObject(OBJ_MARK_THUMBS_DOWN); });
		b.Add(true, "Arrow Up", [=] { InsertChartObject(OBJ_ARROW_UP); });
		b.Add(true, "Arrow Down", [=] { InsertChartObject(OBJ_ARROW_DOWN); });
		b.Add(true, "Stop Sign", [=] { InsertChartObject(OBJ_MARK_STOP); });
		b.Add(true, "Check Sign", [=] { InsertChartObject(OBJ_MARK_CHECK); });
		b.Add(true, "Left Price Label", [=] { InsertChartObject(OBJ_PRICE_LABEL_LEFT); });
		b.Add(true, "Right Price Label", [=] { InsertChartObject(OBJ_PRICE_LABEL_RIGHT); });
	});
}

void Overlook::ChartMenu(Bar& bar) {
	// G1 stub pass, model order. Model accel for Properties... is F5, which
	// collides with the working Tools>Run Script binding -> left unset (keep-existing).
	bar.Add(false, "Indicators List", Callback()).Key(K_CTRL | K_I);
	// Model shows Objects as a submenu; no modeled target surface -> inert command stub.
	bar.Add(false, "Objects", Callback());
	bar.Separator();
	bar.Add(false, "Bar Chart", Callback()).Key(K_ALT | K_1);
	bar.Add(false, "Candlesticks", Callback()).Key(K_ALT | K_2);
	bar.Add(false, "Line Chart", Callback()).Key(K_ALT | K_3);
	bar.Add(false, "Foreground Chart", Callback());
	bar.Separator();
	bar.Sub("Timeframes", [](Bar& b) {
		b.Add(false, "5 Minutes", Callback());
		b.Add(false, "15 Minutes", Callback());
		b.Add(false, "30 Minutes", Callback());
		b.Add(false, "1 Hour", Callback());
		b.Add(false, "4 Hours", Callback());
		b.Add(false, "Daily", Callback());
		b.Add(false, "Weekly", Callback());
		b.Add(false, "Monthly", Callback());
	});
	// Template cascade: capture also listed install-specific saved-template names
	// (runtime content, not model truth) -- only the three commands are stubbed.
	bar.Sub("Template", [](Bar& b) {
		b.Add(false, "Save Template...", Callback());
		b.Add(false, "Load Template...", Callback());
		b.Add(false, "Remove Template", Callback());
	});
	bar.Add(false, "Refresh", Callback());
	bar.Separator();
	bar.Add(false, "Grid", Callback()).Key(K_CTRL | K_G);
	bar.Add(false, "Volumes", Callback()).Key(K_CTRL | K_L);
	bar.Add(false, "Auto Scroll", Callback());
	bar.Add(false, "Chart Shift", Callback());
	bar.Separator();
	bar.Add(false, "Zoom In", Callback()).Key('+');
	bar.Add(false, "Zoom Out", Callback()).Key('-');
	bar.Add(false, "Step by Step", Callback()).Key(K_F12);
	bar.Separator();
	bar.Add("Properties", THISBACK(ChartProperties));
}

void Overlook::ToolMenu(Bar& bar) {
	// G1 stub pass. Model accel for History Center is F2 -- collides with the
	// working View>Speculation view binding -> left unset (keep-existing).
	bar.Add("New Order", THISBACK(NewOrder)).Key(K_F9);
	bar.Add("Run Script", THISBACK(RunScript)).Key(K_F5);   // Overlook-specific, not in model
	bar.Separator();
	bar.Add("History Center", THISBACK(HistoryCenter));
	bar.Add(true, "Global Variables", THISBACK(GlobalVariables)).Key(K_F3);   // G4: was inert stub; now opens the dialog
	// G6 task 042: model row tools.mqlEditor (F4) -- was an inert G1 stub. Now
	// live via the core handoff seam: launches the REAL MetaEditor when it can
	// be located (config override -> terminal folders -> PATH), refuses with a
	// named log reason otherwise. Never dialogs (automation discipline).
	bar.Add(true, "MetaQuotes Language Editor", THISBACK(MetaEditor)).Key(K_F4);
	bar.Separator();
	bar.Add("Options", THISBACK(Options)).Key(K_CTRL|K_O);
}

void Overlook::WindowMenu(Bar& bar) {
	// G1 stub pass, model order; existing Tile/Close entries keep handlers+keys
	// (note: both tile entries sharing Alt+R is a pre-existing quirk, untouched).
	bar.Add(false, "New Window", Callback());
	bar.Separator();
	bar.Add("Tile Windows", THISBACK(TileWindow)).Key(K_ALT|K_R);
	bar.Add(false, "Cascade", Callback());
	bar.Add(false, "Tile Horizontally", Callback());
	bar.Add("Tile Windows vertically", THISBACK(TileWindowVert)).Key(K_ALT|K_R);
	bar.Add(false, "Arrange Icons", Callback());
	bar.Separator();
	bar.Add("Close Window", THISBACK(CloseWindow)).Key(K_CTRL|K_F4);
}

void Overlook::HelpMenu(Bar& bar) {
	// G1 stub pass, model order. Submenu markers without modeled targets
	// (Video Guides, the four mobile apps) -> inert command stubs.
	bar.Add("Help Topics", THISBACK(HelpTopics)).Key(K_F1);
	bar.Add(false, "What's New", Callback());
	bar.Add(false, "Video Guides", Callback());
	bar.Separator();
	bar.Add(false, "MQL5 Website", Callback());
	bar.Add(false, "MQL5 Web Trader", Callback());
	bar.Add(false, "MQL5 Documentation", Callback());
	bar.Add(false, "MQL5 Articles", Callback());
	bar.Add(false, "MQL5 Code Base", Callback());
	bar.Add(false, "MQL5 Jobs", Callback());
	bar.Add(false, "MQL5 Market", Callback());
	bar.Add(false, "MQL5 Signals", Callback());
	bar.Add(false, "MQL5 Forum", Callback());
	bar.Add(false, "MQL5 Virtual Hosting", Callback());
	bar.Separator();
	bar.Add(false, "MetaTrader 4 Mobile", Callback());
	bar.Add(false, "MetaTrader 5 Mobile", Callback());
	bar.Add(false, "Economic Calendar Mobile", Callback());
	bar.Add(false, "MQL5 Messenger Mobile", Callback());
	bar.Separator();
	bar.Add(false, "Check MetaTrader 5 Updates", Callback());
	bar.Add("About", THISBACK(About));

}

void Overlook::SubBar(Bar& bar) {
	bar.Add(add_symindi, Size(40, 30));
	bar.Separator();
	
	bar.Add(right_offset, Size(30, 30));
	bar.Add(keep_at_end, Size(30, 30));
	bar.Separator();
	
	System& sys = GetSystem();
	if (tf_buttons.IsEmpty()) {
		for(int i = 0; i < sys.GetPeriodCount(); i++) {
			ButtonOption& bo = tf_buttons.Add();
			bo.SetLabel(sys.GetPeriodString(i));
			bo <<= THISBACK1(SetTimeframe, i);
		}
		tf_buttons[0].Set(true);
	}
	for(int i = 0; i < tf_buttons.GetCount(); i++) {
		bar.Add(tf_buttons[i], Size(30, 30));
	}
	
}

void Overlook::TradeMenu(Bar& bar) {
	bar.Add("New Order", THISBACK(MenuNewOrder));
	if (trade.GetCount()) {
		bar.Add("Close Order", THISBACK(MenuCloseOrder));
		bar.Add("Modify Order", THISBACK(MenuModifyOrder));
	}
}

void Overlook::MenuNewOrder() {
	int sym = 0;
	int cursor = trade.GetCursor();
	if (cursor != -1)
		sym = trade.Get(cursor, 12);
	
	NewOrderWindow win;
	win.Init(sym);
	win.OpenMain();
}

void Overlook::MenuCloseOrder() {
	MetaTrader& mt = GetMetaTrader();
	const Vector<Order>& orders = mt.GetOpenOrders();
	
	int cursor = trade.GetCursor();
	if (cursor < 0 || cursor >= orders.GetCount()) return;
	
	const libmt::Order& o = orders[cursor];
	if (o.type == -1) return;
	
	
	if (o.type < 2) {
		double close = o.type == OP_BUY ?
			mt.RealtimeBid(o.symbol) :
			mt.RealtimeAsk(o.symbol);
		int r = mt.OrderClose(o.ticket, o.volume, close, 100);
		if (r) {
			mt.Data();
			NewOrderWindow::WhenOrdersChanged();
		}
	}
}

void Overlook::MenuModifyOrder() {
	MetaTrader& mt = GetMetaTrader();
	const Vector<Order>& orders = mt.GetOpenOrders();
	
	int cursor = trade.GetCursor();
	if (cursor == -1) return;
	
	const libmt::Order& o = orders[cursor];
	if (o.type == -1) return;
	
	NewOrderWindow win;
	win.Init(o.symbol);
	win.Modify(o);
	win.Run();
}

void Overlook::ChartProperties() {
	// G2 graph-theming core: opens the modelled "Properties of <SYMBOL>,<TF>"
	// dialog against the currently visible chart window; OK applies + persists
	// (tmp\chart-theme.ini) through Chart::SetTheme (which repaints).
	Chart* c = cman.GetVisibleChart();
	if (!c) {
		LOG("ChartProperties: no visible chart window");
		return;
	}
	String ctx = c->GetTitle();
	ChartPropertiesWindow dlg(c->GetTheme(), ctx);
	dlg.Run();
	if (dlg.Applied())
		c->SetTheme(dlg.GetResult());
}

void Overlook::GlobalVariables() {
	// G4: modelled Tools > Global Variables window (F3). CRUD store persists to
	// tmp\global-variables.txt across sessions (see Dialogs.cpp for the format).
	GlobalVariablesWindow dlg;
	dlg.Run();
}

void Overlook::RepaintVisibleChart() {
	// G5a facade callback target: repaint whatever chart window is visible.
	Chart* c = cman.GetVisibleChart();
	if (c) c->PostRefresh();
}

void Overlook::MenuChartObjectProps(int sym, int tf, const ChartObject& co) {
	// Seam target for the middle-layer object right-click menu: opens the GUI
	// properties dialog, then repaints (the dialog's facade edits already
	// fired WhenObjectsChanged; this covers the rename-refresh edge).
	ChartObjectPropsWindow dlg(sym, tf, co);
	dlg.Run();
	RepaintVisibleChart();
}

void Overlook::InsertChartObject(int type) {
	// G5a: create a tier-1 chart object anchored at the last mouse position over
	// the visible chart's main pane (pane centre when the mouse never entered),
	// registered through the facade so persistence + repaint + future-MQL parity
	// all ride the same path. Default secondary anchors are PLACEHOLDERS (10/20
	// bars out, +/-0.1% price) -- drag-editing lands in G5b.
	Chart* c = cman.GetVisibleChart();
	if (!c) {
		LOG("InsertChartObject: no visible chart window");
		return;
	}
	if (!c->GetGraphCount()) {
		LOG("InsertChartObject: chart has no graphs yet");
		return;
	}
	GraphCtrl& g = c->GetGraph(0);
	Point mp = g.latest_mouse_move_pt;      // protected member; Overlook is a friend
	if (mp.x < 0 || mp.y < 0) {             // pre-hover fallback: pane centre (no Rect::Center here)
		Rect gr = g.GetRect();
		mp = Point((gr.left + gr.right) / 2, (gr.top + gr.bottom) / 2);
	}
	int64 t = 0;
	double p = 0;
	if (!g.ScreenToAnchor(mp, t, p)) {
		LOG("InsertChartObject: pane geometry not ready (never painted?)");
		return;
	}
	int period = g.obj_period_sec > 0 ? g.obj_period_sec : 60;
	int64 t2 = t + 10 * period;             // placeholder secondary anchor...
	double p2 = p != 0.0 ? p * 1.001 : 1.0;
	int64 t3 = t + 20 * period;
	double p3 = p != 0.0 ? p * 0.999 : -1.0;

	// Unique name within the store ("obj_N" with numeric suffix on collision).
	ObjStore& st = c->GetObjects();
	String name;
	for(int k = 0; ; k++) {
		name = Format("obj_%d", st.GetCount() + 1 + k);
		if (st.Find(name) < 0) break;
		if (k > 100) { LOG("InsertChartObject: name space exhausted"); return; }
	}

	int sym = c->GetSymbol(), tf = c->GetTf();
	bool two = type == OBJ_TREND || type == OBJ_RAY || type == OBJ_SEGMENT ||
	             type == OBJ_RECTANGLE || type == OBJ_FIBO_RETRACE ||
	             type == OBJ_FIBO_CHANNEL || type == OBJ_REGRESSION_CHANNEL ||
	             type == OBJ_STDDEV_CHANNEL || type == OBJ_FIBO_FAN ||
	             type == OBJ_FIBO_ARC || type == OBJ_TIME_ZONES;
	bool three = type == OBJ_TRIANGLE || type == OBJ_ELLIPSE ||
	             type == OBJ_EQUIDISTANT_CHANNEL ||   // a2 sets the channel half-width
	             type == OBJ_FIBO_EXPANSION;          // a2 is the projection origin
	if (two || three)
		ChartObjects::Create(sym, tf, name, type, t, p, t2, p2);
	else
		ChartObjects::Create(sym, tf, name, type, t, p);
	if (three) {
		// SetDouble route keeps the full int64 epoch (no 2038 truncation).
		ChartObjects::SetDouble(sym, tf, name, ChartObjects::PROP_TIME3, (double)t3);
		ChartObjects::SetDouble(sym, tf, name, ChartObjects::PROP_PRICE3, p3);
	}
	if (type == OBJ_TEXT)
		ChartObjects::SetString(sym, tf, name, ChartObjects::PROP_TEXT, "text");
	LOG("InsertChartObject: created " + name + " type=" + AsString(type));
}

void Overlook::NewOrder() {
	int sym = 0;
	int cursor = watch.GetSelectedSymbol();
	if (cursor != -1)
		sym = cursor;
	
	NewOrderWindow win;
	win.Init(sym);
	win.Run();
}

void Overlook::RunScript() {
	NewScriptDialog dlg;
	dlg.Run();
	
	if (dlg.is_ok) {
		ScriptList sl;
		FactoryDeclaration& decl = sl.AddFactory(dlg.GetFactory());
		for(int i = 0; i < dlg.GetArgCount(); i++) {
			decl.AddArg(dlg.GetArg(i));
		}
		sl.Init();
		
	}
}

void Overlook::HistoryCenter() {
	int sym = 0;
	int cursor = watch.GetSelectedSymbol();
	if (cursor != -1)
		sym = cursor;
	
	Chart* chart = cman.GetVisibleChart();
	int tf = 0;
	if (chart) tf = chart->GetTf();
	
	class HistoryCenter hc;
	hc.Init(sym, tf);
	hc.Run();
}

void Overlook::Options() {
	OptionWindow opt;
	opt.Run();
}

void Overlook::TileWindow() {
	cman.OrderTileWindows();
}

void Overlook::TileWindowVert() {
	cman.OrderTileWindowsVert();
}

void Overlook::CloseWindow() {
	cman.CloseWindow(cman.GetActiveWindowId());
}

void Overlook::HelpTopics() {
	HelpWindow help;
	help.GoTo("topic://Overlook/app/main$en-us");
	help.Execute();
}

// G6 task 042: the model's tools.mqlEditor row. All intelligence (locate +
// launch + named-refusal logging) lives in the core seam so headless probes
// and the future Navigator-context row share it; this method is only the
// menu-facing label carrier.
void Overlook::MetaEditor() {
	OpenInMetaEditor("Tools > MetaQuotes Language Editor");
}

void Overlook::About() {
	AboutDialog().Run();
}

void Overlook::OpenSymbolMenu() {
	MenuBar::Execute(THISBACK(SymbolMenu));
}

void Overlook::SymbolMenu(Bar& bar) {
	symbol_menu_items.Clear();
	
	MetaTrader& mt = GetMetaTrader();
	
	for(int i = 0; i < mt.GetSymbolCount(); i++) {
		const Symbol& sym = mt.GetSymbol(i);
		
		if (sym.IsForex()) {
			symbol_menu_items.GetAdd(sym.currency_margin).Add(i);
		} else {
			symbol_menu_items.GetAdd("Others").Add(i);
		}
	}
	
	SortByKey(symbol_menu_items, StdLess<String>());
	
	for(int i = 0; i < symbol_menu_items.GetCount(); i++) {
		bar.Sub(symbol_menu_items.GetKey(i), [=](Bar& bar) {
			MetaTrader& mt = GetMetaTrader();
			const Vector<int>& list = symbol_menu_items[i];
			for(int j = 0; j < list.GetCount(); j++) {
				int id = list[j];
				bar.Add(mt.GetSymbol(id).name, THISBACK1(OpenChartBars, id));
			}
		});
	}
}

Chart& Overlook::OpenChart(int symbol, int indi, int tf) {
	FactoryDeclaration decl;
	decl.factory = indi;
	decl.arg_count = 0;
	return OpenChart(symbol, decl, tf);
}

Chart& Overlook::OpenChart(int symbol, const FactoryDeclaration& decl, int tf) {
	ASSERT(symbol >= 0);
	if (tf == -1) tf = GetTimeframeIndex();
	
	Chart& view = cman.AddChart();
	view.Init(symbol, decl, tf);
	
	StorePreviousProfile();
	return view;
}

Chart* Overlook::GetChart(int i) {
	if (i < 0 || i >= cman.GetCount())
		return NULL;
	SubWindow& win = cman.Get(i);
	return dynamic_cast<Chart*>(win.GetSubWindowCtrl());
}

void Overlook::OpenSpeculation() {
	cman.AddSpeculation();
	cman.Get(cman.GetCount()-1).Maximize();
	cman.Get(cman.GetCount()-1).Maximize();
	StorePreviousProfile();
}

void Overlook::SetFactory(int f) {
	Chart* c = cman.GetVisibleChart();
	if (c)
		c->SetFactory(f);
}

void Overlook::SetTimeframe(int tf_id) {
	for(int i = 0; i < tf_buttons.GetCount(); i++) {
		if (i == tf_id) continue;
		tf_buttons[i].Set(false);
	}
	
	Chart* c = cman.GetVisibleChart();
	if (c) {
		c->SetTimeframe(tf_id);
		Refresh();
	}
}

void Overlook::DeepRefresh() {
	System& sys = GetSystem();
	MetaTrader& mt = GetMetaTrader();
	
	DLOG("DeepRefresh");
	
	Thread::Start(THISBACK(RefreshCommon));
	
	static Mutex m;
	
	if (m.TryEnter())
	{
		DLOG("DeepRefresh entered");
		
		if (Config::have_sys_signal && runtime.Elapsed() > 60*1000)
			sys.RefreshReal();
		
		mt_refresh.Reset();
		
		PostCallback(THISBACK(DeepRefreshData));
		
		m.Leave();
	}
}

void Overlook::RefreshCommon() {
	System& sys = GetSystem();
	
	static Mutex m;
	
	DLOG("Overlook::RefreshCommon locking");
	if (m.TryEnter()) {
		DLOG("Overlook::RefreshCommon locked " << sys.CommonFactories().GetCount());
		for(int i = 0; i < sys.CommonFactories().GetCount(); i++) {
			DLOG("Overlook::RefreshCommon start " << i);
			sys.CommonFactories()[i].b()->Start();
		}
		m.Leave();
	}
}

void Overlook::DeepRefreshData() {
	cman.RefreshWindows();
}

void Overlook::RefreshData() {
	#ifndef flagNOSECOND
	if (mt_refresh.Elapsed() >= 1000)
	#else
	if (mt_refresh.Elapsed() >= 10*1000)
	#endif
	{
		Thread::Start(THISBACK(DeepRefresh));
	}
	
	WriteKeepalive();
	Data();
	
	if (!Thread::IsShutdownThreads())
		statusbar_cb.Set(1000, THISBACK(RefreshData));
}

void Overlook::Data() {
	System& sys = GetSystem();
	MetaTrader& mt = GetMetaTrader();
	
	String info;
	
	double bal = mt.AccountBalance();
	double eq = mt.AccountEquity();
	double pro = eq - bal;
	info
		<< "Time: " << Format("%", GetUtcTime())
		<< " Balance: " << NormalizeDouble(bal, 2)
		<< " Equity: " << NormalizeDouble(eq, 2)
		<< " Free margin: " << NormalizeDouble(mt.AccountFreeMargin(), 2)
		<< " Profit: " << NormalizeDouble(pro, 2);
	
	status.Set(info);
	
	
	String ninfo;
	ninfo = IntStr(mt.GetInputBytes() / 1024) + "k / " + IntStr(mt.GetOutputBytes());
	ninfo += mt.IsDemo() ? " Demo " : " REAL ";
	ninfo += mt.IsConnected() ? "Connected" : "Disconnect";
	network.Set(ninfo);
	
	watch.Data();
	
	if (trade.IsVisible())			RefreshTrades();
	if (exposure.IsVisible())		RefreshExposure();
	if (trade_history.IsVisible())	RefreshTradesHistory();
	if (jobs_hsplit.IsVisible())	RefreshJobs();
	if (debuglist.IsVisible())		RefreshDebug();
	//if (arb.IsVisible())			arb.Data();
	for(int i = 0; i < sys.CommonFactories().GetCount(); i++) {
		CommonCtrl* c = dynamic_cast<CommonCtrl*>(sys.CommonFactories()[i].c());
		if (c && c->IsVisible())
			c->Data();
	}
}

void Overlook::RefreshTrades() {
	MetaTrader& mt = GetMetaTrader();
	int cursor = trade.GetCursor();
	
	const Vector<Order>& orders = mt.GetOpenOrders();
	int count = orders.GetCount();
	for(int i = 0; i < count; i++) {
		const libmt::Order& o = orders[i];
		if (o.type == -1) break;
		trade.Set(i, 0, o.ticket);
		trade.Set(i, 1, o.begin);
		trade.Set(i, 2, o.GetTypeString());
		trade.Set(i, 3, o.volume);
		trade.Set(i, 4, mt.GetSymbol(o.symbol).name);
		trade.Set(i, 5, o.open);
		trade.Set(i, 6, o.stoploss);
		trade.Set(i, 7, o.takeprofit);
		trade.Set(i, 8, o.close);
		trade.Set(i, 9, o.commission);
		trade.Set(i, 10, o.swap);
		trade.Set(i, 11, o.profit);
		trade.Set(i, 12, Format("%2n", o.profit / (o.volume / 0.01)));
	}
	trade.SetCount(count);
	
	if (cursor >= 0 && cursor < trade.GetCount())
		trade.SetCursor(cursor);
	
}

void Overlook::RefreshExposure() {
	MetaTrader& mt = GetMetaTrader();
	
	exposure.Clear();
	
	String base = mt.AccountCurrency();
	double leverage = mt.AccountLeverage();
	double base_volume = mt.AccountEquity() * leverage;
	
	VectorMap<String, double> cur_volumes;
	VectorMap<int, double> idx_volumes;
	
	const Vector<Order>& orders = mt.GetOpenOrders();
	int count = orders.GetCount();
	int sym_count = mt.GetSymbolCount();
	
	for(int i = 0; i < count; i++) {
		const libmt::Order& bo = orders[i];
		
		const Symbol& sym = mt.GetSymbol(bo.symbol);
		
		if (sym.margin_calc_mode == Symbol::CALCMODE_FOREX) {
			ASSERT(sym.name.GetCount() == 6); // TODO: allow EUR/USD and EURUSDm style names
			String a = sym.name.Left(3);
			String b = sym.name.Mid(3,3);
			
			if (a == base) {
				// For example: base=USD, sym=USDCHF, cmd=buy, lots=0.01, a=USD, b=CHF
				int j = cur_volumes.Find(b);
				double& cur_volume = j == -1 ? cur_volumes.Add(b, 0) : cur_volumes[j];
				if (bo.type == OP_BUY)
					cur_volume += -1 * bo.volume * sym.lotsize * mt.RealtimeAsk(bo.symbol);
				else if (bo.type == OP_SELL)
					cur_volume += bo.volume * sym.lotsize * mt.RealtimeBid(bo.symbol);
			}
			else if (b == base) {
				// For example: base=USD, sym=AUDUSD, cmd=buy, lots=0.01, a=AUD, b=USD
				int j = cur_volumes.Find(a);
				double& cur_volume = j == -1 ? cur_volumes.Add(a, 0) : cur_volumes[j];
				if (bo.type == OP_BUY)
					cur_volume += bo.volume * sym.lotsize;
				else if (bo.type == OP_SELL)
					cur_volume += -1 * bo.volume * sym.lotsize;
			}
			else {
				// Find proxy symbol
				//for (int side = 0; side < 2 && !found; side++)
				for(int k = 0; k < sym_count; k++) {
					String s = mt.GetSymbol(k).name;
					if ( (s.Left(3)  == base && (s.Mid(3,3) == a || s.Mid(3,3) == b)) ||
						 (s.Mid(3,3) == base && (s.Left(3)  == a || s.Left(3)  == b)) ) {
						// For example: base=USD, sym=CHFJPY, cmd=buy, lots=0.01, s=USDCHF, a=CHF, b=JPY
						//  - CHF += 0.01 * 1000
						{
							int j = cur_volumes.Find(a);
							double& cur_volume = j == -1 ? cur_volumes.Add(a, 0) : cur_volumes[j];
							if (bo.type == OP_BUY)
								cur_volume += bo.volume * sym.lotsize;
							else if (bo.type == OP_SELL)
								cur_volume += -1 * bo.volume * sym.lotsize;
						}
						//  - JPY += -1 * 0.01 * 1000 * open-price
						{
							int j = cur_volumes.Find(b);
							double& cur_volume = j == -1 ? cur_volumes.Add(b, 0) : cur_volumes[j];
							if (bo.type == OP_BUY)
								cur_volume += -1 * bo.volume * sym.lotsize * bo.open;
							else if (bo.type == OP_SELL)
								cur_volume += bo.volume * sym.lotsize * bo.open;
						}
						break;
					}
				}
				
				
				
			}
		}
		else {
			int j = idx_volumes.Find(bo.symbol);
			double& idx_volume = j == -1 ? idx_volumes.Add(bo.symbol, 0) : idx_volumes[j];
			double value = bo.volume * sym.contract_size;
			if (bo.type == OP_SELL) value *= -1;
			idx_volume += value;
		}
		
	}
	
	
	// Get values in base currency: currencies
	VectorMap<String, double> cur_rates, cur_base_values;
	for(int i = 0; i < cur_volumes.GetCount(); i++) {
		String cur = cur_volumes.GetKey(i);
		bool found = false;
		double rate;
		for(int j = 0; j < sym_count; j++) {
			String s = mt.GetSymbol(j).name;
			
			if (s.Left(3) == cur && s.Mid(3,3) == base) {
				rate = mt.RealtimeBid(j);
				cur_rates.Add(cur, rate);
				found = true;
				break;
			}
			else if (s.Mid(3,3) == cur && s.Left(3) == base) {
				rate = 1 / mt.RealtimeAsk(j);
				cur_rates.Add(cur, rate);
				found = true;
				break;
			}
		}
		
		if (!found) Panic("not found");
		
		double volume = cur_volumes[i];
		double base_value = volume / leverage * rate;
		cur_base_values.Add(cur, base_value);
	}
	
	// Get values in base currency: Indices and CDFs
	VectorMap<int, double> idx_rates, idx_base_values;
	for(int i = 0; i < idx_volumes.GetCount(); i++) {
		int id = idx_volumes.GetKey(i);
		Symbol bs = mt.GetSymbol(id);
		String cur = bs.currency_base;
		
		double rate;
		double volume = idx_volumes[i];
		if (cur == base) {
			if (volume < 0)		rate = mt.RealtimeAsk(id);
			else				rate = mt.RealtimeBid(id);
			idx_rates.Add(id, rate);
			double base_value = volume * rate * fabs(volume / bs.contract_size);
			idx_base_values.Add(id, base_value);
		} else {
			bool found = false;
			for(int j = 0; j < sym_count; j++) {
				String s = mt.GetSymbol(j).name;
				
				if (s.Left(3) == cur && s.Mid(3,3) == base) {
					rate = mt.RealtimeBid(j);
					if (volume < 0)		rate *= mt.RealtimeAsk(id);
					else				rate *= mt.RealtimeBid(id);
					idx_rates.Add(id, rate);
					found = true;
					break;
				}
				else if (s.Mid(3,3) == cur && s.Left(3) == base) {
					rate = 1 / mt.RealtimeAsk(j);
					if (volume < 0)		rate *= mt.RealtimeAsk(id);
					else				rate *= mt.RealtimeBid(id);
					idx_rates.Add(id, rate);
					found = true;
					break;
				}
			}
			
			if (!found) Panic("not found");
			
			double base_value = volume * rate * bs.margin_factor;// * abs(volume / bs.contract_size);
			idx_base_values.Add(id, base_value);
		}
		
		
	}
	
	
	// Display currencies
	Vector<double> base_values;
	for(int i = 0; i < cur_volumes.GetCount(); i++) {
		int j;
		const String& cur = cur_volumes.GetKey(i);
		double rate = 0;
		double base_value = 0;
		j = cur_rates.Find(cur);
		if (j != -1) rate = cur_rates[j];
		j = cur_base_values.Find(cur);
		if (j != -1) base_value = cur_base_values[j];
		exposure.Add(cur_volumes.GetKey(i), Format("%0!,n", cur_volumes[i]), Format("%4!,n", rate), Format("%2!,n", base_value));
		base_values.Add(base_value);
		
		if (base_value > 0)
			base_volume -= base_value * leverage * 2;
		else
			base_volume -= base_value * leverage;
	}
	
	// Display indices and CDFs
	for(int i = 0; i < idx_volumes.GetCount(); i++) {
		int j;
		int id = idx_volumes.GetKey(i);
		double rate = 0;
		double base_value = 0;
		j = idx_rates.Find(id);
		if (j != -1) rate = idx_rates[j];
		j = idx_base_values.Find(id);
		if (j != -1) base_value = idx_base_values[j];
		const Symbol& bs = mt.GetSymbol(idx_volumes.GetKey(i));
		exposure.Add(bs.name, Format("%0!,n", idx_volumes[i]), Format("%4!,n", rate), Format("%2!,n", base_value), base_value);
		base_values.Add(base_value);
		
		if (bs.currency_base != base) {
			if (base_value > 0)
				base_volume -= base_value * leverage;
			else
				base_volume += base_value * leverage;
		}
	}
	
	// Display base currency
	base_values.Add(base_volume);
	exposure.Add(base, Format("%0!,n", base_volume), 1.00, Format("%2!,n", base_volume / leverage), base_volume);
	
	
	for(int i = 0; i < exposure.GetCount(); i++) {
		exposure.Set(i, 4, base_values[i] / base_volume);
		exposure.SetDisplay(i, 4, Single<AssetGraphDislay>());
	}
}

void Overlook::RefreshTradesHistory() {
	MetaTrader& mt = GetMetaTrader();
	const Vector<Order>& orders = mt.GetHistoryOrders();
	int count = orders.GetCount();
	for(int i = 0; i < count; i++) {
		const libmt::Order& bo = orders[count - 1 - i];
		if (bo.is_open) continue;
		trade_history.Set(i, 0, bo.ticket);
		trade_history.Set(i, 1, bo.begin);
		trade_history.Set(i, 2, bo.GetTypeString());
		trade_history.Set(i, 3, bo.volume);
		if (bo.symbol >= 0 && bo.symbol < mt.GetSymbolCount())
			trade_history.Set(i, 4, mt.GetSymbol(bo.symbol).name);
		trade_history.Set(i, 5, bo.open);
		trade_history.Set(i, 6, bo.stoploss);
		trade_history.Set(i, 7, bo.takeprofit);
		trade_history.Set(i, 8, bo.end);
		trade_history.Set(i, 9, bo.close);
		trade_history.Set(i, 10, bo.swap);
		trade_history.Set(i, 11, bo.profit);
	}
}

void Overlook::RefreshJobs() {
	System& sys = GetSystem();
	
	int row = 0;
	for(int i = 0; i < sys.GetJobThreadCount(); i++) {
		JobThread& thrd = sys.GetJobThread(i);
		/*
		// TODO: support thread overview
		joblist.Set(row, 0, i);
		joblist.Set(row, 1, -1);
		joblist.Set(row, 2, sys.GetSymbol(thrd.symbol) + " job thread");
		joblist.Set(row, 3, sys.GetPeriodString(thrd.tf));
		joblist.Set(row, 4, "");
		joblist.Set(row, 5, "");
		joblist.Set(row, 6, "");
		*/
		
		READLOCK(thrd.job_lock) {
			for(int j = 0; j < thrd.jobs.GetCount(); j++) {
				const Job& job = *thrd.jobs[j];
				const Core& core = *job.core;
				joblist.Set(row, 0, i);
				joblist.Set(row, 1, j);
				joblist.Set(row, 2, sys.GetSymbol(core.GetSymbol()));
				joblist.Set(row, 3, sys.GetPeriodString(core.GetTf()));
				joblist.Set(row, 4, job.title);
				joblist.Set(row, 5, thrd.is_fail ? "FAIL" : job.GetStateString());
				joblist.Set(row, 6, job.total > 0 ? job.actual * 100 / job.total : 0);
				joblist.SetDisplay(row, 4, Single<JobProgressDislay>());
				row++;
			}
		}
	}
	
	int cursor = joblist.GetCursor();
	if (cursor >= 0 && cursor < joblist.GetCount()) {
		int thrd_id = joblist.Get(cursor, 0);
		int thrd_job_id = joblist.Get(cursor, 1);
		JobThread& thrd = sys.GetJobThread(thrd_id);
		if (thrd_job_id == -1) {
			// TODO: support thread overview
		} else {
			Job& job = *thrd.jobs[thrd_job_id];
			Ctrl* ctrl = &*job.ctrl;
			if (prev_job_ctrl != ctrl) {
				if (prev_job_ctrl)
					job_ctrl.RemoveChild(prev_job_ctrl);
				if (ctrl)
					job_ctrl.Add(ctrl->SizePos());
				prev_job_ctrl = ctrl;
			}
			ctrl->Refresh();
		}
	}
}

struct DebugMessageLine : public Display {
	virtual void Paint(Draw& w, const Rect& r, const Value& q, Color ink, Color paper, dword style) const {
		String err = q;
		int type = 0;
		bool focuscursor = (style & (FOCUS|CURSOR)) == (FOCUS|CURSOR) || (style & SELECT);
		if (err.Left(9) == "warning: ")	{
			err = err.Mid(9);
			if (!focuscursor) paper =  Color(255, 252, 192);
		}
		if (err.Left(7) == "error: ") {
			err = err.Mid(7);
			if (!focuscursor) paper = Color(255, 192, 192);
		}
		if (err.Left(4) == "ok: ") {
			err = err.Mid(4);
			if (!focuscursor) paper = Color(207, 255, 204);
		}
		w.DrawRect(r, paper);
		Point pt = r.TopLeft();
		Font fnt = StdFont();
		w.DrawText(pt.x, pt.y+1, err, fnt, ink);
	}
};

void Overlook::RefreshDebug() {
	System& sys = GetSystem();
	
	LOCK(sys.inspection_lock) {
		for(int i = 0; i < sys.inspection_results.GetCount(); i++) {
			const InspectionResult& ir = sys.inspection_results[i];
			
			debuglist.Set(i, 0, GetFileName(ir.file));
			debuglist.Set(i, 1, ir.line);
			debuglist.Set(i, 2, sys.GetSymbol(ir.symbol));
			debuglist.Set(i, 3, sys.GetPeriodString(ir.tf));
			debuglist.Set(i, 4, ir.msg);
			debuglist.SetDisplay(i, 4, Single<DebugMessageLine>());
		}
	}
}

void Overlook::ToggleRightOffset() {
	bool b = right_offset.Get();
	Chart* c = cman.GetVisibleChart();
	if (c) {
		c->SetRightOffset(b);
	}
}

void Overlook::ToggleKeepAtEnd() {
	bool b = keep_at_end.Get();
	Chart* c = cman.GetVisibleChart();
	if (c) {
		c->SetKeepAtEnd(b);
	}
}

void Overlook::ActiveWindowChanged() {
	Chart* c = cman.GetVisibleChart();
	if (c) {
		bool b = c->GetRightOffset();
		right_offset.Set(b);
		
		int tf_id = c->GetTf();
		if (tf_id != -1)
			for(int i = 0; i < tf_buttons.GetCount(); i++)
				tf_buttons[i].Set(i == tf_id);
		
		b = c->GetKeepAtEnd();
		keep_at_end.Set(b);
	}
}


void Overlook::LoadAdvisorProfile() {
	System& sys = GetSystem();
	MetaTrader& mt = GetMetaTrader();
	Profile profile;
	
	int tf = 5;
	int id = System::Find<BollingerBands>();
	int sym_count = mt.GetSymbolCount();
	for(int i = 0; i < sym_count; i++) {
		String sym = mt.GetSymbol(i).name;
		if (
			sym != "EURUSD" &&
			sym != "GBPUSD" &&
			sym != "USDCHF" &&
			sym != "USDJPY" &&
			sym != "USDCAD" &&
			sym != "AUDUSD" &&
			sym != "NZDUSD" &&
			sym != "EURCHF" &&
			sym != "EURJPY" &&
			sym != "EURGBP"
			) continue;
		ProfileGroup& pgroup = profile.charts.Add();
		pgroup.symbol = i;
		pgroup.tf = tf;
		pgroup.keep_at_end = true;
		pgroup.right_offset = true;
		pgroup.decl.factory = id;
	}
	
	LoadProfile(profile);
	TileWindow();
}

void Overlook::LoadMajorPairProfile(int tf) {
	System& sys = GetSystem();
	MetaTrader& mt = GetMetaTrader();
	Profile profile;
	
	int id = System::Find<SpeculationOscillator>();
	int sym_count = mt.GetSymbolCount();
	for(int i = 0; i < sym_count; i++) {
		String sym = mt.GetSymbol(i).name;
		if (
			sym != "EURUSD" &&
			sym != "GBPUSD" &&
			sym != "USDCHF" &&
			sym != "USDJPY" &&
			sym != "USDCAD" &&
			sym != "AUDUSD" &&
			sym != "NZDUSD" &&
			sym != "EURCHF" &&
			sym != "EURJPY" &&
			sym != "EURGBP"
			) continue;
		ProfileGroup& pgroup = profile.charts.Add();
		pgroup.symbol = i;
		pgroup.tf = tf;
		pgroup.keep_at_end = true;
		pgroup.right_offset = true;
		pgroup.decl.factory = id;
	}
	
	LoadProfile(profile);
	TileWindow();
}

void Overlook::LoadMajorCurrencyProfile(int tf) {
	System& sys = GetSystem();
	MetaTrader& mt = GetMetaTrader();
	Profile profile;
	
	int id = System::Find<SpeculationOscillator>();
	int sym_count = sys.GetSymbolCount();
	for(int i = 0; i < sym_count; i++) {
		String sym = sys.GetSymbol(i);
		if (
			sym != "CAD1" &&
			sym != "CHF1" &&
			sym != "JPY1" &&
			sym != "USD1" &&
			sym != "EUR1" &&
			sym != "GBP1" /*&&
			sym != "AUD1" &&
			sym != "NZD1"*/
			) continue;
		ProfileGroup& pgroup = profile.charts.Add();
		pgroup.symbol = i;
		pgroup.tf = tf;
		pgroup.keep_at_end = true;
		pgroup.right_offset = true;
		pgroup.decl.factory = id;
	}
	
	LoadProfile(profile);
	TileWindow();
}

void Overlook::LoadMajorActiveNetProfile(int tf) {
	System& sys = GetSystem();
	MetaTrader& mt = GetMetaTrader();
	Profile profile;
	
	int id = System::Find<BollingerBands>();
	int sym_count = sys.GetSymbolCount();
	for(int i = 0; i < sym_count; i++) {
		String sym = sys.GetSymbol(i);
		if (sym != "ActiveNet") continue;
		ProfileGroup& pgroup = profile.charts.Add();
		pgroup.symbol = i;
		pgroup.tf = tf;
		pgroup.keep_at_end = true;
		pgroup.right_offset = true;
		pgroup.decl.factory = id;
	}
	
	LoadProfile(profile);
	TileWindow();
}

void Overlook::LoadSymbolProfile(int sym, int tf, int factory) {
	System& sys = GetSystem();
	MetaTrader& mt = GetMetaTrader();
	Profile profile;
	
	ProfileGroup& pgroup = profile.charts.Add();
	pgroup.symbol = sym;
	pgroup.tf = tf;
	pgroup.keep_at_end = true;
	pgroup.right_offset = true;
	if (factory == -1)
		pgroup.decl.factory = System::Find<BollingerBands>();
	else
		pgroup.decl.factory = factory;
	
	LoadProfile(profile);
	TileWindow();
}

void Overlook::LoadOpenOrderCharts() {
	System& sys = GetSystem();
	Profile profile;
	
	int tf = 0;
	int id = System::Find<MinimalLabel>();
	
	MetaTrader& mt = GetMetaTrader();
	mt.Enter();
	const Vector<Order>& orders = mt.GetOpenOrders();
	Index<int> open_symbols;
	for (auto& o : orders)
		open_symbols.FindAdd(o.symbol);
	mt.Leave();
	
	int common_pos = 0;
	for(int i = 0; i < open_symbols.GetCount(); i++) {
		int sym = open_symbols[i];
		
		ProfileGroup& pgroup = profile.charts.Add();
		pgroup.symbol = sym;
		pgroup.tf = tf;
		pgroup.keep_at_end = true;
		pgroup.right_offset = true;
		pgroup.decl.factory = id;
	}
	
	LoadProfile(profile);
	TileWindow();
}

void Overlook::LoadPreviousProfile() {
	LoadProfileFromFile(current_profile, GetOverlookFile("current_profile.bin"));
	LoadProfile(current_profile);
}

void Overlook::StorePreviousProfile() {
	StoreProfile(current_profile);
	StoreProfileToFile(current_profile, GetOverlookFile("current_profile.bin"));
}

void Overlook::SaveProfile() {
	WithEnterProfileName<TopWindow> tw;
	CtrlLayout(tw);
	bool save = false;
	tw.ok				<< [&] {save = true; tw.Close();};
	tw.name.WhenEnter	<< [&] {save = true; tw.Close();};
	tw.cancel			<< [&] {tw.Close();};
	tw.name.SetFocus();
	tw.Run();
	if (save) {
		String profile_dir = GetOverlookFile("Profiles");
		RealizeDirectory(profile_dir);
		String fname = tw.name.GetData();
		if (GetFileExt(fname) != ".bin") fname += ".bin";
		String profile_file = AppendFileName(profile_dir, fname);
		StoreProfile(current_profile);
		StoreProfileToFile(current_profile, profile_file);
	}
}

void Overlook::LoadProfile(Profile& profile) {
	System& sys = GetSystem();
	cman.CloseAll();
	
	for(int i = 0; i < profile.charts.GetCount(); i++) {
		const ProfileGroup& pchart	= profile.charts[i];
		if (pchart.type == 0) {
			if (pchart.symbol < 0 || pchart.tf < 0) continue;
			if (pchart.symbol >= sys.GetSymbolCount() || pchart.tf >= sys.GetPeriodCount()) continue;
			Chart& chart				= OpenChart(pchart.symbol, pchart.decl, pchart.tf);
			chart.shift					= pchart.shift;
			
			SubWindow& swin = cman.GetWindow(chart);
			if (pchart.is_maximized) {
				swin.SetStoredRect(pchart.rect);
				if (!swin.IsMaximized()) swin.Maximize();
			} else {
				if (swin.IsMaximized()) swin.Maximize();
				swin.SetRect(pchart.rect);
			}
			
			chart.SetRightOffset(pchart.right_offset);
			chart.SetKeepAtEnd(pchart.keep_at_end);
		}
		else if (pchart.type == 1) {
			OpenSpeculation();
		}
	}
	
	StorePreviousProfile();
	ActiveWindowChanged();
}

void Overlook::StoreProfile(Profile& profile) {
	profile.charts.Clear();
	
	for(int i = 0; i < cman.GetGroupCount(); i++) {
		Chart* chart_ptr	= cman.GetGroup(i);
		if (chart_ptr) {
			Chart& chart = *chart_ptr;
			
			ProfileGroup& pchart		= profile.charts.Add();
			pchart.type					= 0;
			pchart.decl					= chart.decl;
			pchart.symbol				= chart.symbol;
			pchart.tf					= chart.tf;
			pchart.shift				= chart.shift;
			pchart.right_offset			= chart.right_offset;
			pchart.keep_at_end			= chart.keep_at_end;
			
			SubWindow& swin = cman.GetWindow(chart);
			if (swin.IsMaximized()) {
				pchart.is_maximized = true;
				pchart.rect = swin.GetStoredRect();
			} else {
				pchart.is_maximized = false;
				pchart.rect = swin.GetRect();
			}
		}
		/*else if (fcast_ptr) {
			ProfileGroup& pchart		= profile.charts.Add();
			pchart.type					= 1;
		}*/
	}
}

void Overlook::SetProfileFromFile(String path) {
	LoadProfileFromFile(current_profile, path);
	LoadProfile(current_profile);
}

void Overlook::LoadProfileFromFile(Profile& profile, String path) {
	FileIn in(path);
	if (!in.IsOpen()) return;
	in % profile;
}

void Overlook::StoreProfileToFile(Profile& profile, String path) {
	FileOut out(path);
	if (!out.IsOpen()) return;
	out % profile;
}











void AssetGraphDislay::Paint(Draw& w, const Rect& r, const Value& q, Color ink, Color paper, dword style) const {
	w.DrawRect(r, paper);
	Rect g = r;
	g.top += 2;
	g.bottom -= 2;
	double d = q;
	if (d < 0) {
		Color clr = Color(135, 22, 0);
		g.left  += (int)(g.Width() * (1.0 + d));
		w.DrawRect(g, clr);
	} else {
		Color clr = Color(0, 134, 0);
		g.right -= (int)(g.Width() * (1.0 - d));
		w.DrawRect(g, clr);
	}
}










OptionWindow::OptionWindow() {
	Title("Options");
	CtrlLayout(*this);
	
	ok << [=]{Close();};
}









NewScriptDialog::NewScriptDialog() {
	System& sys = GetSystem();
	
	Title("Run Script");
	
	Add(scriptlbl.TopPos(0, 30).LeftPos(0, 200-3));
	scriptlbl.AlignRight();
	scriptlbl.SetLabel("Script:");
	Add(script.TopPos(0, 30).LeftPos(200, 300));
	
	for(int i = 0; i < sys.ScriptCoreFactories().GetCount(); i++) {
		script.Add(sys.ScriptCoreFactories()[i].a);
	}
	script.SetIndex(0);
	RefreshArgs();
	script <<= THISBACK(RefreshArgs);
	
	Add(ok);
	Add(cancel);
	ok.SetLabel("OK");
	cancel.SetLabel("Cancel");
	ok << [=]{is_ok = true; Close();};
	cancel << [=]{Close();};
}

void NewScriptDialog::RefreshArgs() {
	int script_id = script.GetIndex();
	
	
	for(int i = 0; i < arglabels.GetCount(); i++) {
		RemoveChild(&arglabels[i]);
		RemoveChild(&argctrls[i]);
	}
	arglabels.Clear();
	argctrls.Clear();
	
	
	ScriptCore& sc = *System::ScriptCoreFactories()[script_id].c();
	
	ArgScript args;
	sc.Arg(args);
	for(int i = 0; i < args.titles.GetCount(); i++) {
		int y = 30 + i * 30;
		Upp::Label& arglabel = arglabels.Add();
		EditIntSpin& argctrl = argctrls.Add();
		Add(arglabel.TopPos(y, 30).LeftPos(0, 200-3));
		arglabel.SetLabel(args.titles[i]);
		arglabel.AlignRight();
		Add(argctrl.TopPos(y, 30).LeftPos(200, 300));
		argctrl.MinMax(args.mins[i], args.maxs[i]);
		argctrl.SetData(*args.args[i]);
	}
	
	int y = 30 + args.titles.GetCount() * 30;
	ok.TopPos(y, 30).RightPos(0, 100);
	cancel.TopPos(y, 30).RightPos(100, 100);
	
	int h = 30 + args.titles.GetCount() * 30 + 30;
	Rect r = GetRect();
	SetRect(r.left, r.top, 500, h);
}

}
