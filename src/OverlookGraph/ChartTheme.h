#ifndef _Overlook_ChartTheme_h_
#define _Overlook_ChartTheme_h_

#include <Core/Core.h>

namespace Overlook {

// ============================================================================
// Chart visual theme -- G2 graph-theming core (Seppo directive 2026-12-24:
// "Graph theming is high priority too."). Structure follows MT4 GUI model v0.7
// screen dialog-chart-properties ("Properties of <SYMBOL>,<TF>"): Colors tab =
// scheme-preset dropdown + eleven color slots; Common tab = chart-type radio
// group (Bar / Candlesticks / Line) + display flags. Control STATES were
// unreadable in the captures (VERIFICATIONS.md), so defaults below are NOT
// copied from capture selections.
//
// Value provenance:
//   Default()        -- keeps Overlook's CURRENT rendered look byte-for-byte
//                       (the DATAUP/DATADOWN palette + White bg + Gray grid),
//                       so wiring the theme changes nothing visually by itself.
//   CaptureDefaults()-- runtime sample values observed in Seppo's terminal
//                       capture (Background Black, Foreground White, Grid
//                       LightSlateGray, Bar Up "013830", Bar Down "202,43,43",
//                       Bull DarkGreen, Bear Maroon, Line Lime, Volumes
//                       LimeGreen, "sk line" Red, Stop levels Red). The "013830"
//                       token reads as an unseparated RGB triple -> 0,138,30
//                       (anomaly flagged in the model; verify against live UI).
//   Named presets    -- Yellow On Black / Green On Black / Black On White: the
//                       capture showed ONLY these three names (list partial,
//                       completeness unknown); their COLOR CONTENTS are not in
//                       the capture and are INFERRED here -- flagged per preset.
// ============================================================================

// Common-tab chart-type radio group (model props.cm.typeBar/typeCandlesticks/
// typeLine; exclusivity is domain inference, state at capture UNPROVEN).
enum { CHART_THEME_BAR, CHART_THEME_CANDLESTICKS, CHART_THEME_LINE };

struct ChartTheme {
	// ---- Colors-tab slots (model field ids props.f.*) ----
	Color background   = Black();       // sample: Black
	Color foreground   = White();       // sample: White
	Color grid         = GrayColor();   // sample: LightSlateGray
	Color barUp        = White();       // bar-chart mode, up bar   (sample: 0,138,30?)
	Color barDown      = White();       // bar-chart mode, down bar (sample: 202,43,43)
	Color bullCandle   = White();       // candlestick body, up     (sample: DarkGreen)
	Color bearCandle   = White();       // candlestick body, down   (sample: Maroon)
	Color lineGraph    = Black();       // line-chart mode polyline (sample: Lime)
	Color volumes      = Color(50, 205, 50);   // sample: LimeGreen [reserved -- no volume pane yet]
	Color tickLine     = Color(255, 0, 0);     // model label anomaly "sk line" (leading chars lost; candidate "Tick line")
	Color stopLevels   = Color(255, 0, 0);     // sample: Red
	// Extra beyond the model's eleven droplists: wick/border colors. Not a
	// modeled slot; kept so the current two-tone candle rendering survives the
	// theme wiring instead of being approximated.
	Color wickUp       = White();
	Color wickDown     = White();

	String scheme = "Default";
	int  chartType = CHART_THEME_CANDLESTICKS;

	// ---- Common-tab flags (model props.cm.*) ----
	// showGrid is CONSUMED by the paint path now. The rest are persisted with
	// the theme but not yet consumed (wiring lands per-flag as behavior work;
	// capture states unresolved, see VERIFICATIONS.md). scaleFixSecond and
	// fixedMaximum rows are skipped: labels unreadable / type anomalous in
	// capture -- add once verified against the live UI.
	bool showGrid                 = true;
	bool showOhlc                 = false; // reserved
	bool showAskLine              = false; // reserved
	bool showPeriodSeparators     = false; // reserved
	bool showVolumes              = false; // reserved
	bool showObjectDescriptions   = false; // reserved
	bool offlineChart             = false; // reserved
	bool chartOnForeground        = false; // reserved
	bool chartShift               = false; // reserved
	bool chartAutoscroll          = false; // reserved
	bool scaleFixOneToOne         = false; // reserved (semantics unclear in model)

	// Darken helper for derived wick colors (defined before first use; MSVC
	// in-class-body lookup stays happy regardless of declaration order here).
	static Color Derive(Color c, double k) {
		return Color((int)(c.GetR() * k), (int)(c.GetG() * k), (int)(c.GetB() * k));
	}

	// ---- Presets ----
	static ChartTheme Default() {
		// Current Overlook rendering, verbatim (GraphCtrl.cpp DATAUP palette):
		ChartTheme t;
		t.background = White();
		t.foreground = Black();
		t.grid = GrayColor();
		t.barUp = Color(56, 212, 150);
		t.barDown = Color(28, 85, 150);
		t.wickUp = Color(0, 138, 78);
		t.wickDown = Color(23, 58, 99);
		t.bullCandle = Color(56, 212, 150);
		t.bearCandle = Color(28, 85, 150);
		t.lineGraph = Black();
		t.volumes = Color(50, 205, 50);
		t.tickLine = Color(255, 0, 0);
		t.stopLevels = Color(255, 0, 0);
		t.scheme = "Default";
		return t;
	}

	static ChartTheme CaptureDefaults() {
		// Values sampled from the terminal capture (provenance above); wicks
		// derived by darkening the body colors (no modeled slot exists).
		ChartTheme t;
		t.background = Black();
		t.foreground = White();
		t.grid = Color(119, 136, 153);   // "LightSlateGray"
		t.barUp = Color(0, 138, 30);
		t.barDown = Color(202, 43, 43);
		t.bullCandle = Color(0, 100, 0);      // "DarkGreen"
		t.bearCandle = Color(128, 0, 0);      // "Maroon"
		t.lineGraph = Color(0, 255, 0);       // "Lime"
		t.volumes = Color(50, 205, 50);       // "LimeGreen"
		t.tickLine = Color(255, 0, 0);        // "Red" (pure red; U++ Red() is 128,0,0)
		t.stopLevels = Color(255, 0, 0);
		t.wickUp = Derive(t.bullCandle, 0.7);
		t.wickDown = Derive(t.bearCandle, 0.7);
		t.scheme = "Capture defaults";
		return t;
	}

	// [INFERRED contents] Names only come from the capture; palettes below are
	// this project's reasonable reading of each name.
	static ChartTheme YellowOnBlack() {
		ChartTheme t = CaptureDefaults();
		t.background = Black();
		t.foreground = Yellow();
		t.grid = Color(90, 90, 90);
		t.barUp = Color(0, 192, 0);
		t.barDown = Color(255, 64, 64);
		t.bullCandle = Color(0, 192, 0);
		t.bearCandle = Color(255, 64, 64);
		t.lineGraph = Yellow();
		t.wickUp = Derive(t.barUp, 0.7);
		t.wickDown = Derive(t.barDown, 0.7);
		t.scheme = "Yellow On Black";
		return t;
	}

	static ChartTheme GreenOnBlack() {
		ChartTheme t = CaptureDefaults();
		t.background = Black();
		t.foreground = Color(0, 255, 0);   // "Lime"
		t.grid = Color(0, 90, 0);
		t.barUp = Color(0, 230, 118);
		t.barDown = Color(0, 150, 80);
		t.bullCandle = Color(0, 230, 118);
		t.bearCandle = Color(0, 150, 80);
		t.lineGraph = Color(0, 255, 0);
		t.volumes = Color(0, 180, 90);
		t.wickUp = Derive(t.barUp, 0.7);
		t.wickDown = Derive(t.barDown, 0.7);
		t.scheme = "Green On Black";
		return t;
	}

	static ChartTheme BlackOnWhite() {
		ChartTheme t = CaptureDefaults();
		t.background = White();
		t.foreground = Black();
		t.grid = Color(211, 211, 211);   // "LightGray"
		t.barUp = Color(0, 138, 30);
		t.barDown = Color(202, 43, 43);
		t.bullCandle = Color(0, 138, 30);
		t.bearCandle = Color(202, 43, 43);
		t.lineGraph = Black();
		t.wickUp = Derive(t.barUp, 0.7);
		t.wickDown = Derive(t.barDown, 0.7);
		t.scheme = "Black On White";
		return t;
	}

	// Preset registry for the scheme selector (model list.colorSchemePresets
	// was PARTIAL -- only three names legible; "Default" and "Capture defaults"
	// are additions of this project, flagged as such). Plain name strings in a
	// fixed order: the DropList index doubles as the preset id. Deliberately no
	// custom struct here -- this fork's Vector relocation demands guest-clean
	// members (Topt.h static_assert), so plain String vectors are the safe road.
	static Vector<String> PresetNames() {
		Vector<String> p;
		p.Add("Default");
		p.Add("Capture defaults");
		p.Add("Yellow On Black");
		p.Add("Green On Black");
		p.Add("Black On White");
		return p;
	}

	static ChartTheme PresetByName(const String& name) {
		if (name == "Capture defaults") return CaptureDefaults();
		if (name == "Yellow On Black")  return YellowOnBlack();
		if (name == "Green On Black")   return GreenOnBlack();
		if (name == "Black On White")   return BlackOnWhite();
		return Default();
	}

	// ---- Persistence (simple key=value lines; colors as "r,g,b") ----
	String ToString() const;
	static ChartTheme Parse(const String& text);
};

// File helpers (implemented in Chart.cpp -- they need GetOverlookFile from
// OverlookCore/Common.h, which stays out of this header to keep it lean).
void StoreChartTheme(const ChartTheme& t, const String& path);
ChartTheme LoadChartTheme(const String& path);   // missing/corrupt file -> Default()

}

#endif
