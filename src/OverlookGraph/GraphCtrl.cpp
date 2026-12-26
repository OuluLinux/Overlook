// Middle-layer package (OverlookGraph): NO app-level headers here. This file
// must compile without Overlook.h / Dialogs.h so console tools can link the
// exact same paint path (Seppo 2026-12-25: headless graph dump proves the
// factoring). GUI-only concerns (object properties dialog) arrive via seams.
#include <CtrlLib/CtrlLib.h>
#include <OverlookCore/Common.h>
#include <OverlookCore/System.h>
#include <OverlookCore/Core.h>
#include <OverlookCore/DataBridge.h>
#include "ChartTheme.h"
#include "ChartObjects.h"
#include "GraphCtrl.h"
#include "Chart.h"   // chart-> member access needs the complete type (was via Overlook.h pre-split)
#include <math.h>    // sqrt for G5c channel geometry (this fork's Upp has no sqrt wrapper)

namespace Overlook {

// Static vars
static int border = 2;
static int right_off = 50;
static int bottom_off = 15;
static int grid = 40;
static int fonth = 8;
static Font gridfont = Arial(fonth);

// TEMP(diag): headless rect export target (see -diag in main.cpp)
Vector<Rect> g_diag_candle_rects;
bool g_diag_capture = false;
int  g_diag_thin_skipped = 0;   // GAP-policy thin rows skipped in paint loop
int  g_diag_guard_skipped = 0;  // rows refused by the render guards below (2026-12-26)
double g_diag_window_lo = DBL_MAX;  // raw min low over painted window (unmasked)
double g_diag_window_hi = -DBL_MAX; // raw max high over painted window (unmasked)


// Temporary
// G2 (2026-12-24): the old DATAUP/DATADOWN/DATAUP_DARK/DATADOWN_DARK macro
// palette was REMOVED -- chart colors now come from Chart::GetTheme() so the
// Properties dialog (scheme presets / per-slot colors) actually drives the
// paint path. Default() reproduces the removed constants byte-for-byte.
// Speculation.cpp and RemoteProto/Client.cpp still carry their own private
// copies of the old macros (out of G2 scope; follow-up task noted in tmp/26).


GraphCtrl::GraphCtrl() {
	chart = 0;
	count = 0;
	shift = 0;
	
	latest_screen_count = 0;
	mouse_left_is_down = false;
	show_timevalue_tool = false;
	right_offset = false;
	
	latest_left_down_pt.x = -1;
	latest_mouse_move_pt.x = -1;
	
	WantFocus();
	IgnoreMouse(false);
}

// EMPTY-second render policy (#34-contract follow-up; decided 2026-12-24):
// class-B sub-minute stores carry PROV_EMPTY thin seconds as faithful zero
// rows (o=l=h=0, tick-count slot=0). Prov does not travel to the renderer,
// so the render-layer emptiness proxy is: tick slot <= 0 AND low==0 AND
// high==0. Real bars never satisfy all three simultaneously (FX prices are
// never zero; real volume/tick counts are positive), so M1+ cores are
// untouched by this mask. Policy = GAP: rows stay in the buffers (timeline
// integrity preserved) but are excluded from autoscale and left unpainted.
static bool GraphThinRow(Core& v, int pos) {
	if (v.GetVisibleCount() <= 3)
		return false;             // non class-B layout: never mask
	// Tick/prov column backing check (2026-12-26): on imported cores buffer 3
	// can be MUCH shorter than the price columns (observed [3730,3635,3639,
	// 391,24996,396]). Reading GetBufferValue(3, pos) past its total hit stale
	// memory whose nonzero garbage claimed "real tick evidence" and let wild
	// bars through this mask -- one origin of the fan artifact. Unbacked pos
	// simply has no prov info; fall through to the price-based decision.
	int v3 = v.GetBuffer(3).GetCount();
	if ((v3 == 0 || pos < v3) && v.GetBufferValue(3, pos) > 0)
		return false;                          // real tick evidence: never mask
	return v.GetBufferValue(1, pos) == 0 && v.GetBufferValue(2, pos) == 0;
}

// ---- RENDER GUARDS (Seppo 2026-12-26, approved after --stats evidence) -------
// Imported cores can carry DIFFERENT per-buffer resident counts (observed on
// EURUSD,M15: open=3730, low=3635, high=3639, time=24996). PaintCandlesticks
// used to iterate one shared count and read every buffer at that pos; rows
// past a short buffer's total fell into page-in refusals whose stale/uninit
// doubles then painted as wild wicks (the right-edge vertical-fan artifact --
// y coords of 88008+ / garbage, nondeterministic across runs). Two guards now
// protect every row before any GetBufferValue touches it:
//
//   GraphUnbackedRow: EVERY column buffer the row needs must actually hold
//   that row. Policy matches the GAP rule above -- the pixel column stays
//   empty, timeline geometry (indexed by i, not pos) is untouched.
//
//   PriceOK: belt-and-suspenders value sanity even for backed rows -- FX/CFD
//   prices are strictly positive finite magnitudes here (the same premise the
//   thin-row proxy already relies on), so NaN/inf/negative/stale-garbage
//   values are refused instead of being cast to screen ints (a negative or
//   enormous double became an out-of-pane LINE through the old code path).
static bool GraphUnbackedRow(Core& v, int pos) {
	// PRICE COLUMNS ONLY (0..2 = O/L/H). Secondary columns legitimately carry
	// their own lengths (tick/prov observed at 391 rows vs 3730 prices on an
	// imported M15 core); folding them into this positional guard blanked the
	// whole chart on 2026-12-26. Their value-safety is GraphThinRow's job.
	for (int j = 0; j < 3; j++) {
		int cnt = v.GetBuffer(j).GetCount();
		// cnt == 0 means the buffer has NOT BEEN PROMOTED yet (resident-mode
		// laziness), NOT that the row is missing -- refusing on it deadlocked
		// the whole chart to blank (every row skipped because no GetBufferValue
		// ran first to trigger promotion). Only a KNOWN-NONZERO short length is
		// proof of a count mismatch.
		if (cnt > 0 && pos >= cnt)
			return true;
	}
	return false;
}

static bool PriceOK(double p) {
	return p == p                     // NaN refuses everything downstream
	    && p > 0                      // zero/negative is the empty-row signature
	    && p < DBL_MAX * 0.5;         // inf + runaway casts refuse loudly
}

void GraphCtrl::GetDataRange(Core& cont, int buffer, bool thin_mask) {
	
	if (buffer >= cont.GetVisibleCount()) {
		LOG("GraphCtrl::GetDataRange error no settings for buffer");
		return;
	}
	
	int style = cont.GetBufferStyle(buffer);
	if (style == DRAW_NONE) return;
	
	bool skip_zero = false;
	if (style == DRAW_SECTION || style == DRAW_ARROW) skip_zero = true;
	else if (style == DRAW_HISTOGRAM) {
		if (hi < 0) hi = 0;
		if (lo > 0) lo = 0;
	}
	
	System& sys = GetSystem();
	int sym = cont.GetSymbol();
	int tf = cont.GetTf();
	int c = cont.GetBuffer(buffer).GetCount();
	bool get_hi = !cont.HasMaximum();
	bool get_lo = !cont.HasMinimum();
	bool get_any = get_hi || get_lo;
	if (!get_hi)
		hi = cont.GetMaximum();
	if (!get_lo)
		lo = cont.GetMinimum();
	if (!get_any) return;
    int data_shift = cont.GetBuffer(buffer).shift;
    int data_begin = cont.GetBuffer(buffer).begin;
    ASSERT(data_begin >= 0);
    
    if (cont.GetBuffer(buffer).IsEmpty()) {
        return;
    }
    
	for(int i = 0; i < count; i++) {
        int pos = c - 1 - (shift + i + data_shift);
        // Off-by-one fix (was `pos >`): pos == GetCount() is one past the last
        // row -- GetBufferValue there read stale memory into the autoscale range.
        if (pos >= cont.GetBuffer(buffer).GetCount()) continue;
        if (pos >= c || pos < data_begin) continue;
        // Render-guard discipline applies to autoscale too: one poisoned row
        // outside [lo..hi] would crush every candle toward the pane center.
        if (GraphUnbackedRow(cont, pos)) continue;
        double value = cont.GetBufferValue(buffer, pos);
        if (skip_zero && value == 0) continue;
        if (thin_mask && GraphThinRow(cont, pos)) continue;
		if (get_hi && value > hi)
			hi = value;
		if (get_lo && value  < lo)
			lo = value;
    }

	// NOTE: no per-core point padding here. DataBridge::point defaults to
	// 0.01 (SetPoint is never called on imported/live cores alike) and this
	// function runs twice per candlestick core (low+high), so the old
	// hi+=point/lo-=point padded every price chart by +-0.02 -- dwarfing a
	// ~0.003-wide M1 window and crushing candles into a thin band near the
	// center. Margin is applied once, proportionally, in Paint().
}

// Headless-dump split (2026-12-25): RenderTo pushes EVERY primitive straight
// into the given surface -- hand it a logging/proxy device and each draw
// command becomes visible/traceable. Paint keeps the window behaviour: build
// an offscreen ImageDraw, render into it, blit once.
void GraphCtrl::RenderTo(Draw& w) {
	if (src.IsEmpty()) {w.DrawRect(GetSize(), chart ? chart->theme.background : White()); return;}


	System& sys = GetSystem();

	Size sz(GetSize());

	w.DrawRect(sz, chart->GetBackground());
	
	
	div = chart->GetWidthDivider();
	shift = chart->GetShift();
	
	// Enable offset
	int max_future_bars = 0;
	for(int i = 0; i < src.GetCount(); i++) {
		Core* c = dynamic_cast<Core*>(&*src[i]);
		if (!c) return;
		max_future_bars = Upp::max(max_future_bars, c->GetFutureBars());
	}
	
	// Set shift with right offset
	int max_right_offset = Upp::max(max_future_bars, 10);
	int right_offset = (this->right_offset || max_future_bars ? Upp::max(max_right_offset - shift, 0) : 0);
	shift = Upp::max(shift - max_right_offset, 0);
	
	// Get real count of bars in the screen
	real_screen_count = (GetRect().GetWidth() - right_off - 2 * border) / div;
	count = real_screen_count - right_offset;
    latest_screen_count = count;
    
    if (!src[0]) return;
    
    int sym = src[0]->GetSymbol();
    int tf = src[0]->GetTf();
    if (sym == -1 || tf == -1) {
        LOG("GraphCtrl::RenderTo invalid tf");
        return;
    }
    
    data_count = src[0]->GetBufferCount() > 0 ? src[0]->GetBuffer(0).GetCount() : src[0]->GetLabelBuffer(0, 0).signal.GetCount();
    int max_shift = data_count - count;
    
    if (max_shift < 0) max_shift = 0;
    if (shift > max_shift) {
		shift = max_shift;
		chart->SetShift(shift);
    }
    
	hi = -DBL_MAX;
    lo = DBL_MAX;
    for(int i = 0; i < src.GetCount(); i++) {
		Core* cont_ = dynamic_cast<Core*>(&*src[i]);
		if (!cont_) return; // just bail out
		
		Core& cont = *cont_;
		// cont.Refresh();
		
		if (cont.IsHeatmap())
			PaintHeatmap(w, cont);
		
		if (cont.GetOutputCount() == 0)
			continue;
		
		if (dynamic_cast<DataBridge*>(&cont)) {
		    GetDataRange(cont, 1, true); // low  (thin-row mask: GAP policy)
		    GetDataRange(cont, 2, true); // high (thin-row mask: GAP policy)
		}
		else {
			int bufs = cont.GetVisibleCount();
			for(int j = 0; j < bufs; j++) {
				GetDataRange(cont, j);
			}
		}
		
	}

	// Y-scale policy: the drawn range should fill the pane, leaving only a
	// small symmetric margin top and bottom. 5% of the data span per side
	// (~91% utilization); flat or empty windows get deterministic fallbacks
	// so no division by a zero/huge diff can paint garbage at the center.
	if (hi < -DBL_MAX / 2 || lo > DBL_MAX / 2) {
		hi = 1; // nothing collectable (empty buffers): neutral baseline scale
		lo = 0;
	}
	else if (hi <= lo) {
		double m = hi * 1e-4; // single-price window: absolute-value fallback span
		if (m < 0) m = -m;
		if (m < 1e-5) m = 1e-5;
		hi += m;
		lo -= m;
	}
	else {
		double pad = (hi - lo) * 0.05;
		hi += pad;
		lo -= pad;
	}

	if (chart->theme.showGrid) DrawGrid(w, false);

	String graph_label;
	DataBridge* bd_src = NULL;
	for(int i = 0; i < src.GetCount(); i++) {
		Core& cont = *dynamic_cast<Core*>(&*src[i]);
		if (cont.GetOutputCount() == 0)
			continue;
		DataBridge* bardata = dynamic_cast<DataBridge*>(&cont);
		if (bardata) {
			bd_src = bardata;
			obj_period_sec = Upp::max(1, cont.GetSecondPeriod());   // G5a anchor-time model input
			PaintCandlesticks(w, cont);
		} else {
			if (graph_label.GetCount()) graph_label += ", ";
			
			graph_label += System::GetCoreFactories()[cont.GetFactory()].a;
			
			int bufs = cont.GetVisibleCount();
			for(int j = bufs-1; j >= 0; j--) {
				PaintCoreLine(w, cont, shift,j);
			}
		}
		
		// G5a: shared object layer -- main pane only (unchanged guard), now fed
		// by the process-wide per-symbol+tf store instead of the dead per-window
		// Array. Inner loop renamed k (the old code shadowed the src index i).
		if (id == 0 && i == 0 && chart) {
			ObjStore& st = chart->GetObjects();
			for(int k = 0; k < st.GetCount(); k++) {
				DrawObject(w, cont, st[k]);
			}
		}
	}
	
	DrawLabels(w, *dynamic_cast<Core*>(&*src.Top()));
	DrawBorder(w);
	DrawLines(w, *dynamic_cast<Core*>(&*src.Top()));
	
	w.DrawText(5,5, graph_label, StdFont(10), GrayColor());

    if (show_timevalue_tool && bd_src) {
        w.DrawLine(latest_mouse_move_pt.x, 0, latest_mouse_move_pt.x, sz.cy, 1, Black());
        w.DrawLine(0, latest_mouse_move_pt.y, sz.cx,  latest_mouse_move_pt.y, 1, Black());
        
        if (latest_mouse_move_pt.y >= 0) {
	        int x = latest_mouse_move_pt.x;
	        int pos = data_count - count + (x - border) / div - shift;
	        last_time_value_tool_pos = pos;
	        if (pos >= 0 && pos < data_count) {
	            Time t = Time(1970,1,1) + bd_src->GetBuffer(4).Get(pos);
	            String timestr = Format("%", t);
	            Font fnt = StdFont(12);
	            Size str_sz = GetTextSize(timestr, fnt);
	            x = x - str_sz.cx / 2;
	            int y = sz.cy-15;
	            w.DrawRect(x, y, str_sz.cx, str_sz.cy, Black());
	            w.DrawText(x, y, timestr, fnt, White());
	        }
        }
    }
}

void GraphCtrl::Paint(Draw& draw) {
	Size sz(GetSize());
	ImageDraw w(sz);
	RenderTo(w);
	draw.DrawImage(0, 0, w);
}

void GraphCtrl::DrawGrid(Draw& W, bool draw_vert_grid) {
	System& sys = GetSystem();
	int gridw, gridh, w, h, y, pos, c;
	double diff, step;
	Rect r(GetGraphCtrlRect());
	Color gridcolor = chart->GetGridColor();
	Core& pb = chart->GetCore();
    int sym = chart->GetSymbol();
    int tf = chart->GetTf();
    if (sym == -1 || tf == -1) return;
    if (&pb == NULL || pb.GetBufferCount() == 0) return;
    
	y = r.top;
    w = r.GetWidth();
	h = r.GetHeight();
	c = pb.GetBuffer(0).GetCount();
	
	gridw = w / grid + 1;
    gridh = h / grid + 1;
    
	diff = hi - lo;
    step = diff / (1.*h / grid);

	for(int i = 1; i < gridw; i++)
        W.DrawLine(border + i*grid, y, border + i*grid, y+h, PEN_DOT, gridcolor);

	DataBridge* bardata = dynamic_cast<DataBridge*>(&*src[0]);
	if (!bardata) return;
	ConstBuffer& time_buf = bardata->GetBuffer(4);
	int digits = bardata->GetDigits();
	
	int gridstep = 4;
    for(int i = gridw - 1; i >= gridstep; i-=gridstep ) {
        pos = c - count - shift + i * grid/div;
        if (pos >= c || pos < 0) continue;
        
        Time time = Time(1970,1,1) + time_buf.Get(pos);
        String text = Format("%", time);
        Size text_sz = GetTextSize(text, gridfont);
        W.DrawText(border+i*grid-text_sz.cx-5, y+h+2, text, gridfont, gridcolor);
        W.DrawLine(border+i*grid, y+h, border + i * grid, y+h+fonth, PEN_SOLID, gridcolor);
    }
    if (draw_vert_grid) {
	    for(int i = 0; i < gridh; i++) {
	        String text = FormatDoubleFix(hi - i*step, digits); // TODO: digits according to symbol
	        
	        W.DrawLine(border, y+i*grid, w + border, y+i*grid, PEN_DOT, gridcolor);
	        W.DrawText(3+w+2*border, y+i*grid-fonth/2, text, gridfont, gridcolor);
	    }
    } else {
        double v;
        int vy;
        String text;
        
        v = 0;
        vy = (int)(y + (diff - (v - lo)) / diff * h);
        W.DrawLine(r.left, vy, r.left + w, vy, PEN_DOT, gridcolor);
        text = FormatDoubleFix(v, digits);
        W.DrawText(3+w+2*border, vy-fonth/2, text, gridfont, gridcolor);
        
        v = hi;
        vy = (int)(y + (diff - (v - lo)) / diff * h);
        W.DrawLine(r.left, vy, r.left + w, vy, PEN_DOT, gridcolor);
        text = FormatDoubleFix(v, digits);
        W.DrawText(3+w+2*border, vy-fonth/2, text, gridfont, gridcolor);
        
        v = lo;
        vy =(int)(y + (diff - (v - lo)) / diff * h);
        W.DrawLine(r.left, vy, r.left + w, vy, PEN_DOT, gridcolor);
        text = FormatDoubleFix(v, digits);
        W.DrawText(3+w+2*border, vy-fonth/2, text, gridfont, gridcolor);
    }
}

void GraphCtrl::DrawBorder(Draw& W) {
	Color gridcolor = chart->GetGridColor();
	Rect r(GetGraphCtrlRect());
    int x, y, w, h;
    
    x = border;
    y = r.top;
    w = r.GetWidth();
    h = r.GetHeight();
    
	Vector<Point> P;
    P << Point(x, y) << Point(x+w, y) << Point(x+w, y+h) << Point(x, y+h) << Point(x,y);
    W.DrawPolyline(P, 1, gridcolor);
}

Rect GraphCtrl::GetGraphCtrlRect() {
	Rect r(GetSize());
	
	r.top += border;
	r.left += border;
	r.right -= border + right_off;
	r.bottom -= border + bottom_off;
    
    return r;
}

void GraphCtrl::PaintHeatmap(Draw& W, Core& values) {
	
    Rect r(GetGraphCtrlRect());
    double diff = hi - lo;
    int h = 10;
    double ystep = diff * h / r.Height();
    int hcount = diff / ystep;
    
	c = values.GetBars();
    
	for(int i = 0; i < count; i++) {
        Vector<Point> P;
        double O, H, L, C;
        pos = c - (count + shift - i);
        if (pos >= c || pos < 0) continue;
        
        int x = r.left + i * div;
        
        for(int j = 0; j < hcount; j++) {
            double in = lo + diff - j * ystep;
            double d = values.GetHeatmapValue(pos, in);
            
			int y = r.top + j * h;
			
			//Color clr = (i + j) % 2 ? GrayColor(128) : GrayColor(128+64);
			Color clr;
			if (d > 0)
				clr = Blend(White, Color(255, 199, 199), d * 255);
			else
				clr = Blend(White, Color(199, 199, 255), -d * 255);
			W.DrawRect(x, y, div, h, clr);
        }
	}
    
}



void GraphCtrl::PaintCandlesticks(Draw& W, Core& values) {
	const ChartTheme& th = chart->theme;
	if (th.showGrid) DrawGrid(W, true);

	int f, pos, x, y, h, c, w;
	double diff;
	Vector<Point> linePts;   // CHART_THEME_LINE close-price polyline
    Rect r(GetGraphCtrlRect());
	System& sys = GetSystem();
    int sym = chart->GetSymbol();
    int tf = chart->GetTf();
    
    f = 2;
    x = border;
	y = r.top;
    h = r.GetHeight();
    w = r.GetWidth();
	c = values.GetBuffer(2).GetCount();
	diff = hi - lo;

	for(int i = 0; i < count; i++) {
        Vector<Point> P;
        double O, H, L, C;
        pos = c - (count + shift - i);
        if (pos >= c || pos < 0) continue;

        // GAP policy (#34 follow-up): thin seconds are left unpainted; x stays
        // aligned because geometry indexes i, not pos (same trick as the
        // bounds-skip above). An empty pixel column IS the gap marker.
        // Unbacked-row refusal BEFORE any probe read: on count-mismatched
        // imported cores the diag probes below would themselves hit the same
        // stale memory the guards exist to refuse.
        if (GraphUnbackedRow(values, pos)) {g_diag_guard_skipped++; continue;}

        { double dbg_l = values.GetBufferValue(1, pos); double dbg_h = values.GetBufferValue(2, pos); if (dbg_l < g_diag_window_lo) g_diag_window_lo = dbg_l; if (dbg_h > g_diag_window_hi) g_diag_window_hi = dbg_h; } if (GraphThinRow(values, pos)) {g_diag_thin_skipped++; continue;}

        double open  = values.GetBufferValue(0, pos);
        double low   = values.GetBufferValue(1, pos);
        double high  = values.GetBufferValue(2, pos);
		// Close = next row's open, but NEVER a thin row's zero: bridge across
		// the gap to the next real bar so a candle adjacent to an EMPTY second
		// does not draw a body plunging to zero (MT4-style continuous line).
		int cp = pos + 1;
		while (cp < c && (GraphUnbackedRow(values, cp) || GraphThinRow(values, cp))) cp++;
		double close =
			cp < c ?
				values.GetBufferValue(0, cp) :
				open;

        // Value sanity even for backed rows: refuse NaN/inf/non-positive before
        // they become screen-int casts (the exact path that painted the fan).
        if (!PriceOK(open) || !PriceOK(low) || !PriceOK(high) || !PriceOK(close)) {
            g_diag_guard_skipped++;
            continue;
        }

        O = (1 - (open  - lo) / diff) * h;
        H = (1 - (high  - lo) / diff) * h;
        L = (1 - (low   - lo) / diff) * h;
        C = (1 - (close - lo) / diff) * h;

        if (g_diag_capture) {
            // TEMP(diag): candle body bounding rect in virtual-window pixels.
            // NOTE: this U++ tree's Rect ctor is (left, top, right, bottom).
            double btop = Upp::min(y + O, y + C);
            double bbot = Upp::max(y + O, y + C);
            int bx = x + i * div + f;
            g_diag_candle_rects.Add(Rect(bx, (int)btop, bx + div - 2 * f, (int)bbot));
        }
		
		P <<
			Point((int)(x+i*div+f),		(int)(y+O)) <<
			Point((int)(x+(i+1)*div-f),	(int)(y+O)) <<
			Point((int)(x+(i+1)*div-f),	(int)(y+C)) <<
			Point((int)(x+i*div+f),		(int)(y+C)) <<
			Point((int)(x+i*div+f),		(int)(y+O));
        
        // Chart-type radio group (Common tab): screen-space C<O == close above
        // open == bullish (y grows downward), same predicate the old palette used.
        if (th.chartType == CHART_THEME_BAR) {
            Color bc = C < O ? th.barUp : th.barDown;
            int xc = (int)(x+(i+0.5)*div);
            int hw = Upp::max(div/2 - 1, 1);
            W.DrawLine(xc, (int)(y+H), xc, (int)(y+L), 1, bc);          // high-low stem
            W.DrawLine(xc-hw, (int)(y+O), xc, (int)(y+O), 1, bc);       // open tick (left)
            W.DrawLine(xc, (int)(y+C), xc+hw, (int)(y+C), 1, bc);       // close tick (right)
        }
        else if (th.chartType == CHART_THEME_LINE) {
            linePts.Add(Point((int)(x+(i+0.5)*div), (int)(y+C)));
        }
        else {
	        Color c, c2;
	        if (C < O) {c = th.bullCandle; c2 = th.wickUp;}
	        else {c = th.bearCandle; c2 = th.wickDown;}

	        W.DrawLine(
				(int)(x+(i+0.5)*div), (int)(y+H),
				(int)(x+(i+0.5)*div), (int)(y+L),
				2, c2);
	        W.DrawPolygon(P, c, 1, c2);
        }
    }

    if (th.chartType == CHART_THEME_LINE && linePts.GetCount() >= 2)
        W.DrawPolyline(linePts, 1, th.lineGraph);

    DrawBorder(W);

    // Draw indicator about window range in total data range
	int shift_x  = c ? (c - shift - count) * w / c : 0;
	int width_x = c ? count * w / c + 1 : 0;
    W.DrawRect(shift_x, 0, width_x, 3, Blue());
}

void GraphCtrl::PaintCoreLine(Draw& W, Core& cont, int shift, int buffer) {
	r = GetGraphCtrlRect();
    
    bool skip_zero;
    Color value_color = cont.GetBufferColor(buffer);
	System& sys = GetSystem();
    int sym = chart->GetSymbol();
    int tf = chart->GetTf();
    
    x = border;
	y = r.top;
    h = r.GetHeight();
	c = cont.GetBuffer(0).GetCount();
	diff = hi - lo;
	data_shift = cont.GetBuffer(buffer).shift;
	data_begin = cont.GetBuffer(buffer).begin;
	data_count = c;
	skip_zero = false;
	draw_type = 0;
	style = cont.GetBufferStyle(buffer);
	line_width = cont.GetBufferLineWidth(buffer);
	line_style = cont.GetBufferType(buffer);
	
	switch (style) {
		case DRAW_LINE:
			break;
		case DRAW_ARROW:
			draw_type = 2;
			skip_zero = true;
			break;
		case DRAW_HISTOGRAM:
			draw_type = 1;
			break;
		case DRAW_SECTION:
			skip_zero = true;
			break;
		case DRAW_NONE:
			draw_type = -1;
			break;
		default:
			break;
	}
	
	if (line_width == 0) draw_type = -1;

	buf_count = cont.GetBars();

	if (draw_type == 0) {
		Vector<Point> P;
		int begin = 0;
		int end = real_screen_count;
		if (style==DRAW_SECTION) {
			begin -= 200;
			end += 200;
		}
		for(int i = begin; i < end; i++) {
	        double V;
			pos = c - (count + shift - i + data_shift);
	        if (pos >= data_count || pos < data_begin || pos >= buf_count)
				continue;
	        
	        double value = cont.GetBufferValue(buffer, pos);
	        if (skip_zero && value == 0) continue;
	        
	        if (value < lo) value = lo;
	        if (value > hi) value = hi;
	        
			int xi = (x+(i+0.5)*div);
			
	        
	        V = (1 - (value  - lo) / diff) * h;
			
			P << Point((int)xi, (int)(y+V));
		}
		
		if (line_style == STYLE_DASH)				line_width = PEN_DASH;
		else if (line_style == STYLE_DOT)			line_width = PEN_DOT;
		else if (line_style == STYLE_DASHDOT)		line_width = PEN_DASHDOT;
		else if (line_style == STYLE_DASHDOTDOT)	line_width = PEN_DASHDOTDOT;
		
		if (P.GetCount() >= 2)
			W.DrawPolyline(P, line_width, value_color);
	}
	else if (draw_type == 1) {
		for(int i = 0; i < real_screen_count; i++) {
	        double V, Z;
	        pos = c - (count + shift - i + data_shift);
	        if (pos >= data_count || pos < data_begin)
				continue;
	        
	        double value = cont.GetBufferValue(buffer, pos);
	        if (skip_zero && value == 0) continue;
	        V = (1 - (value  - lo) / diff) * h;
			Z = (1 - (0      - lo) / diff) * h;
			int xV = (int)(x+(i+0.25)*div);
			int yV = (int)(y+V);
			int yZ = (int)(y+Z);
			int height = abs(yV-yZ);
			if (value < 0) {
				W.DrawRect(xV, yZ, div/2, height, value_color);
			} else {
				W.DrawRect(xV, yV, div/2, height, value_color);
			}
		}
	}
	else if (draw_type == 2) {
		int chr = cont.GetBufferArrow(buffer);
		String str;
		str.Cat(chr);
		for(int i = 0; i < real_screen_count; i++) {
	        double V;
			pos = c - (count + shift - i + data_shift);
	        if (pos >= data_count || pos < data_begin)
				continue;
	        
	        double value = cont.GetBufferValue(buffer, pos);
	        if (skip_zero && value == 0) continue;
	        V = (1 - (value  - lo) / diff) * h;
	        
	        W.DrawText((int)(x+(i+0.5)*div), (int)(y+V), str, StdFont(), value_color);
		}
	}
}

void GraphCtrl::DrawLabels(Draw& d, Core& cont) {
    x = border;
    r = GetGraphCtrlRect();
    y = r.top;
    int row = 0;
	for (int l = 0; l < cont.GetLabelCount(); l++) {
		for(int b = 0; b < cont.GetLabelBufferCount(l); b++) {
			ConstLabelSignal& lb = cont.GetLabelBuffer(l, b);
			ConstVectorBool& labelvec = lb.signal;
			ConstVectorBool& enabledvec = lb.enabled;
			int label_data_count = lb.signal.GetCount();
			int begin = 0;
			int end = real_screen_count;
			for(int i = begin; i < end; i++) {
		        int pos = label_data_count - (count + shift - i);
		        if (pos < 0 || pos >= label_data_count)
					continue;
		        
		        int xi = (x+(i+0.5)*div);
				
				bool label = labelvec.Get(pos);
				bool enabled = enabledvec.Get(pos);
				if (enabled) {
					if (label)	d.DrawRect(xi - 2, y+border - 2 + 4*row, 4, 4, Color(255, 96, 96));
					else		d.DrawRect(xi - 2, y+border - 2 + 4*row, 4, 4, Color(104, 99, 255));
				}
			}
			row++;
		}
	}
}

void GraphCtrl::DrawLines(Draw& d, Core& cont) {
	if (cont.IsCoreSeparateWindow()) {
		Rect r = GetGraphCtrlRect();
		double diff = hi - lo;
		int h = r.GetHeight();
		int w = r.GetWidth();
		Color grid_color = chart->GetGridColor();
		String text;
		for(int i = 0; i < cont.GetCoreLevelCount(); i++) {
			double value = cont.GetCoreLevelValue(i);
			int type = cont.GetCoreLevelType(i);
			int line_width = cont.GetCoreLevelLineWidth(i);
			
			if (type == STYLE_DASH)				line_width = PEN_DASH;
			else if (type == STYLE_DOT)			line_width = PEN_DOT;
			else if (type == STYLE_DASHDOT)		line_width = PEN_DASHDOT;
			else if (type == STYLE_DASHDOTDOT)	line_width = PEN_DASHDOTDOT;
			else if (line_width == 1)			line_width = PEN_DOT;
			
			int y = (int)(r.top +  (1 - (value  - lo) / diff) * h);
			
			d.DrawLine(r.left, y, r.left+w, y, line_width, grid_color);
			text = FormatDoubleFix(value, 5);
	        d.DrawText(3+w+2*border, y-fonth/2, text, gridfont, grid_color);
		}
		
	} else {
		// TODO: make level-line with level-line-value difference to datacator-line
	}
}

// ---- G5a object paint (tier-1 geometry) --------------------------------------
// Anchor->screen mapping runs through the SYNTHETIC bar-time model documented
// in ChartObjects.h: col(t) = count + shift - 1 - bars_from_latest(t),
// x = border + (col+0.5)*div -- the same window math the v1 pos-based renderer
// used, fed by period arithmetic instead of raw history indices. The price axis
// (hi/lo/diff/r) is untouched. Real per-bar timestamps will only change the
// helpers' internals, not this layout.
//
// Fidelity notes (deliberate, G5a scope): style!=0 (dot/dash) persists but is
// not yet rendered -- every line draws solid; mark glyphs are simple geometric
// stand-ins pending a visual-spec pass against the live terminal; price labels
// use a fixed-width bubble. Selection/handles land in G5b.

static Color ObjColor(int packed, Color fallback) {
	if (packed < 0) return fallback;   // unset -> theme default (ties into G2 theming)
	return Color((packed >> 16) & 0xFF, (packed >> 8) & 0xFF, packed & 0xFF);
}

// Grow an endpoint away from (ax,ay) until outside the rect's neighbourhood --
// bounded walk, no division, safe for degenerate zero-length directions.
static void ExtendAway(int& ex, int& ey, int ax, int ay, const Rect& clip) {
	int dx = ex - ax, dy = ey - ay;
	if (!dx && !dy) { ex = ax + 1; return; }
	// Manual bounds test -- this fork's Rect has no Expanded().
	int L = clip.left - 100000, R = clip.right + 100000;
	int T = clip.top - 100000, B = clip.bottom + 100000;
	int guard = 0;
	while (ex >= L && ex <= R && ey >= T && ey <= B && guard++ < 4096) {
		ex += dx >= 0 ? 512 : -512;
		ey += dy >= 0 ? 512 : -512;
	}
}

// ---- G5c Gann pixel-space helpers --------------------------------------------
// Gann geometry is defined in SCREEN pixels (MT4-faithful: the angle set belongs
// to the chart surface, not to price/time axes). Infinite lines are drawn as
// clipped segments: parametric slab test against the pane rect, direction vector
// need not be normalized (only its RATIO matters), axis-parallel dirs safe.
// Returns false when the line misses the rect entirely.
static bool ClipLineSeg(int px, int py, double vx, double vy, const Rect& rc,
                        int& x0, int& y0, int& x1, int& y1) {
	double tmin = -DBL_MAX, tmax = DBL_MAX;
	// X slab
	if (vx == 0) {
		if (px < rc.left || px > rc.right) return false;
	} else {
		double ta = (rc.left - px) / vx, tb = (rc.right - px) / vx;
		if (ta > tb) { double tmp = ta; ta = tb; tb = tmp; }
		if (ta > tmin) tmin = ta;
		if (tb < tmax) tmax = tb;
	}
	// Y slab
	if (vy == 0) {
		if (py < rc.top || py > rc.bottom) return false;
	} else {
		double ta = (rc.top - py) / vy, tb = (rc.bottom - py) / vy;
		if (ta > tb) { double tmp = ta; ta = tb; tb = tmp; }
		if (ta > tmin) tmin = ta;
		if (tb < tmax) tmax = tb;
	}
	if (tmax < tmin || tmax < 0) return false;      // behind viewer or no overlap
	if (tmin < 0) tmin = 0;                          // clamp entry to the pivot side
	x0 = px + (int)(tmin * vx); y0 = py + (int)(tmin * vy);
	x1 = px + (int)(tmax * vx); y1 = py + (int)(tmax * vy);
	return true;
}

void GraphCtrl::DrawObject(Draw& d, Core& cont, const ChartObject& co) {
	if (!co.show || !chart) return;
	obj_period_sec = Upp::max(1, cont.GetSecondPeriod());   // refresh synthetic-time input
	if (!PrepObjGeom()) return;
	auto XAt = [&](int64 t) { return ObjX(t); };
	auto YAt = [&](double p) { return ObjY(p); };
	Color pen = ObjColor(co.clr, chart->theme.foreground);
	int wdt = Upp::max(1, co.width);

	switch (co.type) {
	case OBJ_VLINE: {
		int x = XAt(co.a0.time);
		if (x >= r.left - 1 && x <= r.right + 1)
			d.DrawLine(x, r.top, x, r.bottom, wdt, pen);
		break;
	}
	case OBJ_HLINE: {
		int y = YAt(co.a0.price);
		d.DrawLine(r.left, y, r.right, y, wdt, pen);
		break;
	}
	case OBJ_TREND: {
		int x0 = XAt(co.a0.time), y0 = YAt(co.a0.price);
		int x1 = XAt(co.a1.time), y1 = YAt(co.a1.price);
		// Extend both ends across the pane (v1 trick: walk OUT of the rect).
		int ydiff = y0 - y1, xdiff = x0 - x1;
		while (r.Contains(Point(x1, y1))) { x1 -= xdiff; y1 -= ydiff; }
		while (r.Contains(Point(x0, y0))) { x0 += xdiff; y0 += ydiff; }
		d.DrawLine(x0, y0, x1, y1, wdt, pen);
		break;
	}
	case OBJ_RAY: {
		int x0 = XAt(co.a0.time), y0 = YAt(co.a0.price);
		int x1 = XAt(co.a1.time), y1 = YAt(co.a1.price);
		ExtendAway(x1, y1, x0, y0, r);
		d.DrawLine(x0, y0, x1, y1, wdt, pen);
		break;
	}
	case OBJ_SEGMENT: {
		d.DrawLine(XAt(co.a0.time), YAt(co.a0.price),
		           XAt(co.a1.time), YAt(co.a1.price), wdt, pen);
		break;
	}
	case OBJ_RECTANGLE: {
		int x0 = XAt(co.a0.time), y0 = YAt(co.a0.price);
		int x1 = XAt(co.a1.time), y1 = YAt(co.a1.price);
		int rx = Upp::min(x0, x1), ry = Upp::min(y0, y1);
		int rw = Upp::abs(x1 - x0), rh = Upp::abs(y1 - y0);
		if (co.bg >= 0)
			d.DrawRect(rx, ry, rw, rh, ObjColor(co.bg, Color(230, 230, 230)));
		d.DrawLine(rx, ry, rx + rw, ry, wdt, pen);
		d.DrawLine(rx + rw, ry, rx + rw, ry + rh, wdt, pen);
		d.DrawLine(rx + rw, ry + rh, rx, ry + rh, wdt, pen);
		d.DrawLine(rx, ry + rh, rx, ry, wdt, pen);
		break;
	}
	case OBJ_TRIANGLE: {
		// Three corners a0/a1/a2 as plain lines (DrawPolygon fill semantics
		// vary across forks; explicit lines render identically everywhere).
		int ax = XAt(co.a0.time), ay = YAt(co.a0.price);
		int bx = XAt(co.a1.time), by = YAt(co.a1.price);
		int cx = XAt(co.a2.time), cy = YAt(co.a2.price);
		d.DrawLine(ax, ay, bx, by, wdt, pen);
		d.DrawLine(bx, by, cx, cy, wdt, pen);
		d.DrawLine(cx, cy, ax, ay, wdt, pen);
		break;
	}
	case OBJ_ELLIPSE: {
		int x0 = XAt(co.a0.time), y0 = YAt(co.a0.price);
		int x1 = XAt(co.a2.time), y1 = YAt(co.a2.price);
		int rx = Upp::min(x0, x1), ry = Upp::min(y0, y1);
		int rw = Upp::max(1, Upp::abs(x1 - x0)), rh = Upp::max(1, Upp::abs(y1 - y0));
		d.DrawEllipse(rx, ry, rw, rh, Null, wdt, pen);
		break;
	}
	case OBJ_TEXT: {
		int x = XAt(co.a0.time), y = YAt(co.a0.price);
		WString wt(co.text);   // UTF-8 decode; DrawText has no String overload here
		d.DrawText(x, y - fonth, wt, StdFont(), pen);
		break;
	}
	case OBJ_ARROW_UP:
	case OBJ_ARROW_DOWN: {
		int x = XAt(co.a0.time), y = YAt(co.a0.price);
		int s = 6 + co.width;
		if (co.type == OBJ_ARROW_UP) {
			d.DrawLine(x, y - s, x - s / 2, y + s / 2, wdt, pen);
			d.DrawLine(x, y - s, x + s / 2, y + s / 2, wdt, pen);
			d.DrawLine(x - s / 2, y + s / 2, x + s / 2, y + s / 2, wdt, pen);
		} else {
			d.DrawLine(x, y + s, x - s / 2, y - s / 2, wdt, pen);
			d.DrawLine(x, y + s, x + s / 2, y - s / 2, wdt, pen);
			d.DrawLine(x - s / 2, y - s / 2, x + s / 2, y - s / 2, wdt, pen);
		}
		break;
	}
	case OBJ_MARK_THUMBS_UP:
	case OBJ_MARK_THUMBS_DOWN:
	case OBJ_MARK_STOP: {
		int x = XAt(co.a0.time), y = YAt(co.a0.price);
		int s = 5;
		d.DrawRect(x - s, y - s, 2 * s, 2 * s, pen);          // square body
		int dot = co.type == OBJ_MARK_THUMBS_DOWN ? -2 : 2;   // +/- marker dot
		d.DrawRect(x - 1, y + dot - 1, 3, 3, chart->theme.background);
		break;
	}
	case OBJ_MARK_CHECK: {
		int x = XAt(co.a0.time), y = YAt(co.a0.price);
		d.DrawLine(x - 5, y, x - 1, y + 4, wdt, pen);
		d.DrawLine(x - 1, y + 4, x + 6, y - 5, wdt, pen);
		break;
	}
	case OBJ_PRICE_LABEL_LEFT:
	case OBJ_PRICE_LABEL_RIGHT: {
		int y = YAt(co.a0.price);
		String cap = co.text.GetCount() ? co.text
		   : FormatDoubleFix(co.a0.price, 5);                  // digits-agnostic default
		WString wt(cap);
		int bw = 90, bh = fonth + 6;
		int bx = co.type == OBJ_PRICE_LABEL_LEFT ? r.left + 2 : r.right - bw - 2;
		int by = Upp::clamp(y - bh / 2, r.top, r.bottom - bh);
		d.DrawRect(bx, by, bw, bh, chart->theme.background);
		d.DrawLine(bx, by, bx + bw, by, wdt, pen);
		d.DrawLine(bx + bw, by, bx + bw, by + bh, wdt, pen);
		d.DrawLine(bx + bw, by + bh, bx, by + bh, wdt, pen);
		d.DrawLine(bx, by + bh, bx, by, wdt, pen);
		d.DrawText(bx + 4, by + 3, wt, StdFont(), pen);
		break;
	}
	case OBJ_FIBO_RETRACE: {
		// G5c tier-2: geometry DERIVED at paint time from the two base anchors;
		// nothing extra is stored. Standard MT4 level set; each level price
		// interpolates linearly between a0.price (0%) and a1.price (100%).
		static const double LVLS[7] = {0.0, 0.236, 0.382, 0.5, 0.618, 0.764, 1.0};
		int x0 = XAt(co.a0.time), y0 = YAt(co.a0.price);
		int x1 = XAt(co.a1.time), y1 = YAt(co.a1.price);
		d.DrawLine(x0, y0, x1, y1, wdt, pen);          // the swing itself
		int lx = Upp::max(x0, x1);                     // levels run rightward
		if (lx < r.left) lx = r.left;
		for(int k = 0; k < 7; k++) {
			double pr = co.a0.price + LVLS[k] * (co.a1.price - co.a0.price);
			int ly = YAt(pr);
			d.DrawLine(lx, ly, r.right, ly, wdt, pen);
			String cap = Format("%0.1f%%", LVLS[k] * 100.0) + "  " + FormatDoubleFix(pr, 5);
			WString wt(cap);
			d.DrawText(r.right - 160, ly - fonth - 2, wt, StdFont(), pen);
		}
		break;
	}
	// ---- G5c channels group -------------------------------------------------
	// Shared idiom for every channel leaf: compute a slope/intercept relationship
	// (in PRICE PER BAR-COLUMN units), then evaluate it at the two screen columns
	// bounding the pane so each line spans left edge..right edge regardless of
	// where the anchors sit. colToX is inverted straight from ObjX's own formula
	// (col = count+shift-1-(d/period)) so paint and hit-test cannot disagree.
	case OBJ_FIBO_CHANNEL: {
		// Judgment reading of MT4 "Fibonacci" channel (design tmp/27 S6 flag):
		// the trend base through a0..a1 plus parallel copies offset VERTICALLY by
		// the swing height |p1-p0| above and below -- a symmetric band whose width
		// equals the defining swing. Flagged for Seppo review against live MT4.
		int x0 = XAt(co.a0.time), y0 = YAt(co.a0.price);
		int x1 = XAt(co.a1.time), y1 = YAt(co.a1.price);
		d.DrawLine(x0, y0, x1, y1, wdt, pen);              // the trend base itself
		double dpix = (double)(y1 - y0) / (double)(x1 - x0 ? x1 - x0 : 1); // dy/dx
		for(int k = -1; k <= 1; k += 2) {                  // upper + lower copies
			int oy = Upp::clamp((int)((double)y0 + k * Upp::abs(y1 - y0)),
			                    r.top - 200000, r.bottom + 200000);
			// walk the copy across the full pane using the SAME screen slope
			int ly = oy + (int)(dpix * (double)(r.left - x0));
			int ry = oy + (int)(dpix * (double)(r.right - x0));
			d.DrawLine(r.left, ly, r.right, ry, wdt, pen);
		}
		break;
	}
	case OBJ_REGRESSION_CHANNEL:
	case OBJ_STDDEV_CHANNEL: {
		// Least-squares fit of a TYPICAL price ((o+h+l)/3 -- cores here carry no
		// close column; deviation flagged) over the anchor span, mapped to buffer
		// rows through the synthetic-time model. Every row passes the task-037
		// guard pair BEFORE any GetBufferValue touches it (unbacked pos refused,
		// values PriceOK-checked) -- the regression must not ingest stale-page-in
		// garbage or the fit line paints wild across the pane.
		int period = obj_period_sec > 0 ? obj_period_sec : 60;
		int ba = ObjectsBarsFromLatest(co.a0.time, period);
		int bb = ObjectsBarsFromLatest(co.a1.time, period);
		if (ba > bb) { int tmpv = ba; ba = bb; bb = tmpv; }  // ba = newer end (small bfl)
		// Resident row window [jA..jB]: every price buffer clamped to its OWN
		// count (per-buffer counts differ on imported cores -- task 037 lesson);
		// row index grows with bar age, so the newer anchor maps to the LARGER row.
		int nres = Upp::min(cont.GetBuffer(0).GetCount(),
		             Upp::min(cont.GetBuffer(1).GetCount(), cont.GetBuffer(2).GetCount()));
		int jA = Upp::max(0, nres - 1 - bb);
		int jB = Upp::min(nres - 1, nres - 1 - ba);
		double sx = 0, sy = 0, sxy = 0, sxx = 0;
		int cnt = 0;
		for (int pos = jA; pos <= jB && pos >= 0; pos++) {
			if (GraphUnbackedRow(cont, pos)) continue;     // lazy-unpromoted: skip
			double o = cont.GetBufferValue(0, pos);
			double l = cont.GetBufferValue(1, pos);
			double h = cont.GetBufferValue(2, pos);
			if (!PriceOK(o) || !PriceOK(l) || !PriceOK(h)) continue;
			double tp = (o + h + l) / 3.0;                 // typical-price proxy
			double x = (double)pos;
			sx += x; sy += tp; sxy += x * tp; sxx += x * x;
			cnt++;
		}
		if (cnt >= 8) {                                    // degenerate fits refused
			double den = cnt * sxx - sx * sx;
			if (den != 0) {
				double slope = (cnt * sxy - sx * sy) / den;      // price per row index
				double icept = (sy - slope * sx) / cnt;
				// Residual sigma for the StdDev variant.
				double sse = 0;
				if (co.type == OBJ_STDDEV_CHANNEL) {
					for (int pos = jA; pos <= jB && pos >= 0; pos++) {
						if (GraphUnbackedRow(cont, pos)) continue;
						double o = cont.GetBufferValue(0, pos);
						double l = cont.GetBufferValue(1, pos);
						double h = cont.GetBufferValue(2, pos);
						if (!PriceOK(o) || !PriceOK(l) || !PriceOK(h)) continue;
						double e = (o + h + l) / 3.0 - (icept + slope * (double)pos);
						sse += e * e;
					}
				}
				double sigma = co.type == OBJ_STDDEV_CHANNEL && cnt > 2
				             ? sqrt(sse / (cnt - 2)) : 0.0;
				// Row index <-> screen column: ObjX uses col=count+shift-1-(t-based);
				// data rows increase with age exactly like decreasing col, so pin the
				// mapping on the newest resident row (index nres-1 = newest painted col).
				auto priceAtCol = [&](int col) {
					int row = (nres - 1) - (count + shift - 1 - col);
					return icept + slope * (double)row;
				};
				// Evaluate the fit at both pane-edge columns via priceAtCol.
				int colL = (int)((r.left - border) / div - 0.5);
				int colR = (int)((r.right - border) / div - 0.5);
				int plY = ObjY(priceAtCol(colL)), prY = ObjY(priceAtCol(colR));
				d.DrawLine(r.left, plY, r.right, prY, wdt, pen);   // fit center line
				if (sigma > 0) {                                   // +/- 1-sigma bands
					Color band = ObjColor(co.bg >= 0 ? co.bg : co.clr, chart->theme.foreground);
					int bu = ObjY(priceAtCol(colL) + sigma), bv = ObjY(priceAtCol(colR) + sigma);
					d.DrawLine(r.left, bu, r.right, bv, wdt, band);
					bu = ObjY(priceAtCol(colL) - sigma); bv = ObjY(priceAtCol(colR) - sigma);
					d.DrawLine(r.left, bu, r.right, bv, wdt, band);
				}
			}
		}
		break;
	}
	case OBJ_EQUIDISTANT_CHANNEL: {
		// Midline through a0..a1 extended across the pane; a2 sets the half-width
		// as its vertical deviation from that midline (evaluated at a2's own time
		// column), mirrored to both sides. Three draggable anchors ride the G5b
		// handle machinery unchanged.
		int x0 = XAt(co.a0.time), y0 = YAt(co.a0.price);
		int x1 = XAt(co.a1.time), y1 = YAt(co.a1.price);
		int x2 = XAt(co.a2.time), y2 = YAt(co.a2.price);
		double dx = (double)(x1 - x0), dy = (double)(y1 - y0);
		double len2 = dx * dx + dy * dy;
		// Signed perpendicular offset of a2 from the midline, measured along the
		// line's normal (dy,-dx)/|.| -- robust for near-vertical swings too.
		double off = 0;
		if (len2 > 1e-9) {
			double nx = dy / sqrt(len2), ny = -dx / sqrt(len2);
			off = (double)(x2 - x0) * nx + (double)(y2 - y0) * ny;
		}
		// Normalize the direction vector so both parallels use one step scale.
		// (named dblen, NOT L -- 'L' collides with a macro on this toolchain.)
		double dblen = sqrt(len2);
		if (dblen > 1e-9 && off != 0) {
			double ux = dx / dblen, uy = dy / dblen;         // unit direction (px)
			double nx2 = uy, ny2 = -ux;                    // unit normal (px)
			// Span generously past the pane edges; Draw clips to the image canvas.
			// (named reach, NOT 'far' -- BazaarCore's GeomExt.h #defines 'far' away.)
			double reach = 100000.0;
			for(int k = -1; k <= 1; k += 2) {
				double cx = (x0 + x1) / 2.0 + k * off * nx2;
				double cy = (y0 + y1) / 2.0 + k * off * ny2;
				d.DrawLine((int)(cx - reach * ux), (int)(cy - reach * uy),
				           (int)(cx + reach * ux), (int)(cy + reach * uy), wdt, pen);
			}
		}
		d.DrawLine(x0, y0, x1, y1, wdt, pen);              // midline visible
		break;
	}
	// ---- G5c Gann group ------------------------------------------------------
	// All three leaves pivot on a0 alone (MT4: single-click family) and live in
	// SCREEN-pixel space -- zooming changes the price/time scale but not the
	// drawn angles, exactly like MT4's angle tools.
	case OBJ_GANN_LINE: {
		// The 1:1 diagonal through the pivot: direction (1,1) spans down-right /
		// up-left as one infinite line, clipped to the pane. (Judgment: MT4 offers
		// an angle choice per line; without a props bag the default is the 45deg
		// staple -- flagged for Seppo.)
		int px = ObjX(co.a0.time), py = ObjY(co.a0.price);
		int ax, ay, bx2, by2;
		if (ClipLineSeg(px, py, 1, 1, r, ax, ay, bx2, by2))
			d.DrawLine(ax, ay, bx2, by2, wdt, pen);
		break;
	}
	case OBJ_GANN_FAN: {
		// Classic 9-angle fan radiating from the pivot toward the right edge,
		// slopes k/8 for k in {1,2,3,4,8,16,32,64,128} would explode past shallow;
		// MT4's actual fan set is the reciprocal ladder 1:8..8:1 PLUS horizontals.
		// Chosen set (flagged): the 8 Gann ratios measured against the horizontal,
		// direction (8,k) and its steep complement (k,8), mirrored above/below so
		// the fan opens symmetrically -- 16 rays total, all clipped at pane edges.
		int px = ObjX(co.a0.time), py = ObjY(co.a0.price);
		static const int GK[8] = {1, 2, 3, 4, 6, 8, 12, 16};   // gentle->steep ladder
		for(int k = 0; k < 8; k++) {
			for(int sgn = -1; sgn <= 1; sgn += 2) {            // above + below pivot
				int ax, ay, bx2, by2;
				if (ClipLineSeg(px, py, 8.0, sgn * GK[k], r, ax, ay, bx2, by2))
					d.DrawLine(ax, ay, bx2, by2, wdt, pen);    // slope k/8 form
				if (ClipLineSeg(px, py, (double)GK[k], sgn * 8.0, r, ax, ay, bx2, by2))
					d.DrawLine(ax, ay, bx2, by2, wdt, pen);    // steep complement
			}
		}
		break;
	}
	case OBJ_GANN_GRID: {
		// Lattice anchored at the pivot: verticals+horizontals every `grid` px
		// across the pane, plus BOTH 45-degree diagonals through the pivot with
		// parallel copies stepped by `grid` px of intercept (a diamond lattice --
		// MT4's grid look). Every member goes through the same ClipLineSeg.
		int px = ObjX(co.a0.time), py = ObjY(co.a0.price);
		int ax, ay, bx2, by2;
		// Axis-parallel families (vertical at px; horizontals stepping up/down).
		if (ClipLineSeg(px, py, 0, 1, r, ax, ay, bx2, by2))
			d.DrawLine(ax, ay, bx2, by2, wdt, pen);
		for (int yy = py + grid; yy <= r.bottom; yy += grid)
			if (ClipLineSeg(px, yy, 1, 0, r, ax, ay, bx2, by2))
				d.DrawLine(ax, ay, bx2, by2, wdt, pen);
		for (int yy = py - grid; yy >= r.top; yy -= grid)
			if (ClipLineSeg(px, yy, 1, 0, r, ax, ay, bx2, by2))
				d.DrawLine(ax, ay, bx2, by2, wdt, pen);
		// Diagonal families: slope +1 and -1 through the pivot, then parallel
		// copies offset by multiples of grid*sqrt(2) ALONG THE NORMAL -- which in
		// intercept terms is just shifting the start point along x by grid steps
		// (for 45deg lines a pure-x shift moves the line grid px perpendicular-ish;
		// exact-perpendicular would need /sqrt(2) scaling -- visual parity chosen).
		for (int sx = 0; sx <= Upp::max(r.GetWidth(), r.GetHeight()) + grid; sx += grid) {
			for (int sgn = -1; sgn <= 1; sgn += 2) {
				if (ClipLineSeg(px + sgn * sx, py, 1, 1, r, ax, ay, bx2, by2))
					d.DrawLine(ax, ay, bx2, by2, wdt, pen);
				if (ClipLineSeg(px + sgn * sx, py, 1, -1, r, ax, ay, bx2, by2))
					d.DrawLine(ax, ay, bx2, by2, wdt, pen);
			}
		}
		break;
	}
	// ---- G5c remaining Fibonacci leaves --------------------------------------
	case OBJ_FIBO_EXPANSION: {
		// MT4 expansion semantics (judgment, flagged): the a0..a1 swing defines
		// the impulse vector; levels project FROM a2 along that same price delta.
		// Standard extension set -- internal targets 1.0/1.27/1.618 plus the
		// 2.618 runner and the -0.27/-0.618 pullback shelf below the origin.
		static const double EX[7] = {-0.618, -0.27, 0.0, 1.0, 1.27, 1.618, 2.618};
		double dp = co.a1.price - co.a0.price;               // impulse magnitude
		int lx = Upp::max(Upp::max(XAt(co.a0.time), XAt(co.a1.time)), XAt(co.a2.time));
		if (lx < r.left) lx = r.left;
		for(int k = 0; k < 7; k++) {
			double pr = co.a2.price + EX[k] * dp;
			int ly = YAt(pr);
			d.DrawLine(lx, ly, r.right, ly, wdt, pen);
			String cap = Format("%0.3f", EX[k]) + "  " + FormatDoubleFix(pr, 5);
			WString wt(cap);
			d.DrawText(r.right - 160, ly - fonth - 2, wt, StdFont(), pen);
		}
		// Impulse segment itself so the operator sees the defining swing.
		d.DrawLine(XAt(co.a0.time), YAt(co.a0.price), XAt(co.a1.time), YAt(co.a1.price),
		         wdt, pen);
		break;
	}
	case OBJ_FIBO_FAN: {
		// Fan rays from the pivot a0 whose pixel slopes are the classic ratios of
		// the reference swing's screen slope (a0->a1). Degenerate vertical/horizontal
		// references refuse cleanly instead of dividing by zero. Ratios extend past
		// the pane edge via ClipLineSeg (same clipper the gann family uses).
		int px = ObjX(co.a0.time), py = ObjY(co.a0.price);
		int qx = ObjX(co.a1.time), qy = ObjY(co.a1.price);
		if (qx == px || qy == py) break;                     // no usable slope
		double base = (double)(qy - py) / (double)(qx - px); // reference screen slope
		static const double FR[4] = {0.382, 0.5, 0.618, 0.764};
		for(int k = 0; k < 4; k++) {
			int ax, ay, bx2, by2;
			if (ClipLineSeg(px, py, 1.0, base * FR[k], r, ax, ay, bx2, by2))
				d.DrawLine(ax, ay, bx2, by2, wdt, pen);
		}
		d.DrawLine(px, py, qx, qy, wdt, pen);                // reference ray visible
		break;
	}
	case OBJ_FIBO_ARC: {
		// Concentric quarter-arcs opening rightward around the pivot a0; radii are
		// the classic retracement ratios times the pivot->reference distance in
		// PIXELS (MT4 arcs live in chart space; judgment flagged). Polygonized at
		// 2-degree steps -- this fork's arc ops vary, explicit segments always paint.
		int px = ObjX(co.a0.time), py = ObjY(co.a0.price);
		int qx = ObjX(co.a1.time), qy = ObjY(co.a1.price);
		double rad0 = sqrt((double)((qx - px) * (qx - px) + (qy - py) * (qy - py)));
		if (rad0 < 4) break;                                 // degenerate radius refuses
		static const double AR[5] = {0.382, 0.5, 0.618, 0.764, 1.0};
		for(int k = 0; k < 5; k++) {
			double rad = rad0 * AR[k];
			int prevx = 0, prevy = 0;
			bool first = true;
			for (int deg = -90; deg <= 90; deg += 2) {       // right-opening sweep
				double a = deg * 3.14159265358979323846 / 180.0;
				int cxp = px + (int)(rad * cos(a));
				int cyp = py + (int)(rad * sin(a));
				if (!first) d.DrawLine(prevx, prevy, cxp, cyp, wdt, pen);
				prevx = cxp; prevy = cyp; first = false;
			}
		}
		d.DrawLine(px, py, qx, qy, wdt, pen);                // radius reference visible
		break;
	}
	case OBJ_TIME_ZONES: {
		// Recurring-duration zones (judgment flagged): the a0..a1 duration T is
		// projected FORWARD from a1 as consecutive bands, each spanning T with its
		// first 38.2% filled (the "zone" window); alternation-free plain hatching
		// keeps it readable without bg colors. Vertical separators mark boundaries.
		int64 T = co.a1.time - co.a0.time;
		if (T <= 0) break;                                   // backwards/reflex refs refuse
		int x1 = ObjX(co.a1.time);
		for(int k = 1; k <= 8; k++) {
			int64 zs = co.a1.time + (int64)k * T;            // zone start
			int64 ze = zs + (int64)(0.382 * (double)T);      // zone end (filled part)
			int zx0 = ObjX(zs), zx1 = ObjX(zs + T), zf = ObjX(ze);
			if (zx1 < r.left || zx0 > r.right) continue;     // fully off-pane: skip
			zx0 = Upp::max(zx0, r.left); zx1 = Upp::min(zx1, r.right);
			d.DrawLine(zx0, r.top, zx0, r.bottom, wdt, pen); // band boundary
			d.DrawLine(zx1, r.top, zx1, r.bottom, wdt, pen);
			zf = Upp::min(zf, r.right);
			if (zf > zx0)                                    // filled zone head
				d.DrawLine(zx0, r.top, zf, r.bottom, wdt * 2, pen);
			if (k == 1) {                                    // caption on first zone only
				String cap = "TZ x" + AsString(k);
				WString wt(cap);
				d.DrawText(zx0 + 3, r.top + fonth + 2, wt, StdFont(), pen);
			}
		}
		break;
	}
	default:
		break;   // unknown tier-2 values draw nothing
	}

	// G5b: selection decoration -- hollow squares at the used anchors, drawn in
	// theme ink so they stay readable on any palette. Name-keyed match (not
	// index) because stores are shared and indices shift under insert/delete.
	if (obj_sel_name == co.name) {
		Point hp[3];
		int hn = ObjAnchorPts(co, hp);
		for(int k = 0; k < hn; k++) {
			d.DrawRect(hp[k].x - 4, hp[k].y - 4, 8, 8, chart->theme.foreground);
			d.DrawRect(hp[k].x - 2, hp[k].y - 2, 4, 4, chart->theme.background);
		}
	}
}

// Inverse of the DrawObject mapping (synthetic time model -- see header caveat).
// obj_period_sec is captured by Paint whenever a DataBridge core is seen, so
// this works without a Core handle; default 60s until the first paint.
bool GraphCtrl::ScreenToAnchor(Point p, int64& time_out, double& price_out) {
	if (div <= 0 || diff <= 0 || h <= 0 || !data_count) return false;
	int period = obj_period_sec > 0 ? obj_period_sec : 60;
	Rect gr = GetGraphCtrlRect();
	double col = (p.x - border) / (double)div - 0.5;
	int bfl = count + shift - 1 - (int)col;
	time_out = ObjectsTimeAtBarsFromLatest(bfl, period);
	price_out = lo + (1 - (p.y - gr.top) / (double)h) * diff;
	return true;
}

// ---- G5b object selection / drag / delete ------------------------------------
// Geometry caching shared by painter, handles and hit-test. PrepObjGeom mirrors
// the old DrawObject prologue (same members, same GetGraphCtrlRect call), so
// all three paths see identical coordinates within one paint cycle.

bool GraphCtrl::PrepObjGeom() {
	if (!chart || !data_count || div <= 0) return false;
	buf_count = data_count;
	r = GetGraphCtrlRect();
	diff = hi - lo;
	h = r.GetHeight();
	return diff > 0 && h > 0;
}

int GraphCtrl::ObjX(int64 t) const {
	int period = obj_period_sec > 0 ? obj_period_sec : 60;
	int64 d = ObjectsRefTime(period) - t;
	if (d < 0) d = 0;                       // future-dated anchor clamps to newest bar
	int col = count + shift - 1 - (int)(d / period);
	return border + (int)((col + 0.5) * div);
}

int GraphCtrl::ObjY(double p) const {
	return (int)(r.top + (1 - (p - lo) / diff) * h);
}

// Screen points of an object's draggable anchors (handle decoration in the
// painter AND handle grab-tests in HitObject share this single mapping).
int GraphCtrl::ObjAnchorPts(const ChartObject& co, Point out[3]) const {
	switch (co.type) {
	case OBJ_VLINE:
		out[0] = Point(ObjX(co.a0.time), (r.top + r.bottom) / 2);
		return 1;
	case OBJ_HLINE:
		out[0] = Point((r.left + r.right) / 2, ObjY(co.a0.price));
		return 1;
	case OBJ_TREND: case OBJ_RAY: case OBJ_SEGMENT: case OBJ_RECTANGLE:
	case OBJ_FIBO_RETRACE: case OBJ_FIBO_CHANNEL:
	case OBJ_REGRESSION_CHANNEL: case OBJ_STDDEV_CHANNEL:
	case OBJ_FIBO_FAN: case OBJ_FIBO_ARC: case OBJ_TIME_ZONES:
		out[0] = Point(ObjX(co.a0.time), ObjY(co.a0.price));
		out[1] = Point(ObjX(co.a1.time), ObjY(co.a1.price));
		return 2;
	case OBJ_EQUIDISTANT_CHANNEL: case OBJ_FIBO_EXPANSION:
		out[0] = Point(ObjX(co.a0.time), ObjY(co.a0.price));
		out[1] = Point(ObjX(co.a1.time), ObjY(co.a1.price));
		out[2] = Point(ObjX(co.a2.time), ObjY(co.a2.price));
		return 3;
	case OBJ_TRIANGLE: case OBJ_ELLIPSE:
		out[0] = Point(ObjX(co.a0.time), ObjY(co.a0.price));
		out[1] = Point(ObjX(co.a1.time), ObjY(co.a1.price));
		out[2] = Point(ObjX(co.a2.time), ObjY(co.a2.price));
		return 3;
	case OBJ_PRICE_LABEL_LEFT: case OBJ_PRICE_LABEL_RIGHT: {
		// Bubble centre -- recomputes the painter's bubble box exactly.
		int y = ObjY(co.a0.price);
		int bw = 90, bh = fonth + 6;
		int bx = co.type == OBJ_PRICE_LABEL_LEFT ? r.left + 2 : r.right - bw - 2;
		int by = Upp::clamp(y - bh / 2, r.top, r.bottom - bh);
		out[0] = Point(bx + bw / 2, by + bh / 2);
		return 1;
	}
	default:   // text/arrows/marks: single glyph anchor
		out[0] = Point(ObjX(co.a0.time), ObjY(co.a0.price));
		return 1;
	}
}

static int DistSq(Point a, Point b) {
	int dx = a.x - b.x, dy = a.y - b.y;
	return dx * dx + dy * dy;
}

static double DistSegSq(Point p, Point a, Point b) {
	double abx = b.x - a.x, aby = b.y - a.y;
	double l2 = abx * abx + aby * aby;
	if (l2 < 1e-9) return DistSq(p, a);
	double t = ((p.x - a.x) * abx + (p.y - a.y) * aby) / l2;
	t = Upp::clamp(t, 0.0, 1.0);
	Point q(a.x + (int)(t * abx), a.y + (int)(t * aby));
	return DistSq(p, q);
}

// Topmost-first store scan; returns the hit index and classifies the grab:
// anchor_out 0 = body (whole-object drag), 1..3 = individual anchor drag.
// Locked objects (!selectable) are skipped entirely, MT4-style. Ellipse/triangle
// body tests use bbox containment -- corner clicks slightly outside the curve
// still select the shape (deliberate simplification, logged in the design doc).
int GraphCtrl::HitObject(Point p, int& anchor_out) {
	anchor_out = 0;
	if (!chart || !PrepObjGeom()) return -1;
	ObjStore& st = chart->GetObjects();
	const int HA_SQ = 7 * 7;    // anchor-handle grab radius^2
	const int TH = 5;           // stroke grab distance
	for(int i = st.GetCount() - 1; i >= 0; i--) {   // last drawn = topmost
		const ChartObject& co = st[i];
		if (!co.show || !co.selectable) continue;
		Point pts[3];
		int n = ObjAnchorPts(co, pts);
		for(int k = 0; k < n; k++)
			if (DistSq(p, pts[k]) <= HA_SQ) { anchor_out = k + 1; return i; }
		switch (co.type) {
		case OBJ_VLINE:
			if (Upp::abs(pts[0].x - p.x) <= TH) return i;
			break;
		case OBJ_HLINE:
			if (Upp::abs(pts[0].y - p.y) <= TH) return i;
			break;
		case OBJ_TREND: case OBJ_RAY: case OBJ_SEGMENT:
			if (DistSegSq(p, pts[0], pts[1]) <= (double)(TH * TH)) return i;
			break;
		case OBJ_RECTANGLE: {
			int L = Upp::min(pts[0].x, pts[1].x), R = Upp::max(pts[0].x, pts[1].x);
			int T = Upp::min(pts[0].y, pts[1].y), B = Upp::max(pts[0].y, pts[1].y);
			if (p.x >= L && p.x <= R && p.y >= T && p.y <= B) return i;
			break;
		}
		case OBJ_TRIANGLE: case OBJ_ELLIPSE: {
			int L = Upp::min(Upp::min(pts[0].x, pts[1].x), pts[2].x);
			int R = Upp::max(Upp::max(pts[0].x, pts[1].x), pts[2].x);
			int T = Upp::min(Upp::min(pts[0].y, pts[1].y), pts[2].y);
			int B = Upp::max(Upp::max(pts[0].y, pts[1].y), pts[2].y);
			if (p.x >= L && p.x <= R && p.y >= T && p.y <= B) return i;
			break;
		}
		case OBJ_TEXT: {
			// Rough caption box around the painted glyph origin.
			int gx = pts[0].x, gy = pts[0].y - fonth;
			int w = 12 + co.text.GetCount() * 7;
			if (p.x >= gx - 2 && p.x <= gx + w && p.y >= gy - 2 && p.y <= gy + fonth + 2) return i;
			break;
		}
		case OBJ_ARROW_UP: case OBJ_ARROW_DOWN:
		case OBJ_MARK_THUMBS_UP: case OBJ_MARK_THUMBS_DOWN:
		case OBJ_MARK_STOP: case OBJ_MARK_CHECK:
		case OBJ_GANN_LINE: case OBJ_GANN_FAN: case OBJ_GANN_GRID:
			// Gann families pivot on the single anchor -- grab radius around it
			// (the radiating lines are decoration, not separate grab targets).
			if (Upp::abs(p.x - pts[0].x) <= 9 && Upp::abs(p.y - pts[0].y) <= 9) return i;
			break;
		case OBJ_PRICE_LABEL_LEFT: case OBJ_PRICE_LABEL_RIGHT: {
			int y = ObjY(co.a0.price);
			int bw = 90, bh = fonth + 6;
			int bx = co.type == OBJ_PRICE_LABEL_LEFT ? r.left + 2 : r.right - bw - 2;
			int by = Upp::clamp(y - bh / 2, r.top, r.bottom - bh);
			if (p.x >= bx && p.x <= bx + bw && p.y >= by && p.y <= by + bh) return i;
			break;
		}
		case OBJ_FIBO_RETRACE: {
			// Body = the whole level-field region: horizontally from the leftmost
			// anchor onward (levels span to the pane's right edge), vertically
			// bounded by the extreme anchor prices (levels interpolate between
			// them, so extremes sit at L=0% / L=100%).
			int L = Upp::min(pts[0].x, pts[1].x);
			double plo = Upp::min(co.a0.price, co.a1.price);
			double phi = Upp::max(co.a0.price, co.a1.price);
			int yT = ObjY(phi) - TH, yB = ObjY(plo) + TH;
			if (p.x >= L && p.x <= r.right && p.y >= yT && p.y <= yB) return i;
			break;
		}
		case OBJ_FIBO_CHANNEL: case OBJ_REGRESSION_CHANNEL: case OBJ_STDDEV_CHANNEL: {
			// Channel bodies = band around the a0..a1 base line: test distance to
			// the base segment inflated by the band half-height in px (swing height
			// for fibo-channel; +/-1 sigma approximated by half the swing here --
			// exact sigma lives in paint space only). Anchors remain the precise grab.
			double dseg = DistSegSq(p, pts[0], pts[1]);
			double halfband = (double)Upp::abs(pts[1].y - pts[0].y) + 20.0;
			if (dseg <= halfband * halfband) return i;
			break;
		}
		case OBJ_EQUIDISTANT_CHANNEL: {
			// Same band idiom over the midline, width set by a2's deviation.
			double mx = (pts[0].x + pts[1].x) / 2.0, my = (pts[0].y + pts[1].y) / 2.0;
			double nx = pts[2].x - mx, ny = pts[2].y - my;
			double halfw = sqrt(nx * nx + ny * ny) + 20.0;
			if (DistSegSq(p, pts[0], pts[1]) <= halfw * halfw) return i;
			break;
		}
		case OBJ_FIBO_EXPANSION: {
			// Level-field region like retracement: right of the leftmost anchor,
			// vertically bounded by the projected extreme levels (-0.618..+2.618 of
			// the impulse measured from a2 -- compute both ends).
			double dp = co.a1.price - co.a0.price;
			double plo = Upp::min(co.a2.price - 0.618 * dp, co.a2.price + 2.618 * dp);
			double phi = Upp::max(co.a2.price - 0.618 * dp, co.a2.price + 2.618 * dp);
			int L = Upp::min(Upp::min(pts[0].x, pts[1].x), pts[2].x);
			int yT = ObjY(phi) - TH, yB = ObjY(plo) + TH;
			if (p.x >= L && p.x <= r.right && p.y >= yT && p.y <= yB) return i;
			break;
		}
		case OBJ_FIBO_FAN: case OBJ_FIBO_ARC: {
			// Fan/arc bodies = generous disk around the pivot (the rays sweep far
			// but clicking deep inside the fan should still select it).
			int dx2 = p.x - pts[0].x, dy2 = p.y - pts[0].y;
			if (dx2 * dx2 + dy2 * dy2 <= 60 * 60) return i;
			break;
		}
		case OBJ_TIME_ZONES: {
			// Any painted zone band column selects the object.
			int64 T = co.a1.time - co.a0.time;
			if (T > 0) {
				int64 t; double pv;
				ScreenToAnchor(p, t, pv);
				if (t >= co.a1.time) {
					int64 off = (t - co.a1.time) % T;
					if (off >= 0 && off <= (int64)(0.382 * (double)T)) return i;
				}
			}
			break;
		}
		default:
			break;
		}
	}
	return -1;
}

// Live drag update. NOTE (deviation from the facade-only path, deliberate):
// per-mousemove writes mutate the ObjStore DIRECTLY for responsiveness; the
// file save happens once on release in EndObjectDrag. The facade remains the
// canonical API for programmatic/external callers.
void GraphCtrl::UpdateObjectDrag(Point p) {
	if (!chart) return;
	int64 t;
	double pv;
	if (!ScreenToAnchor(p, t, pv)) return;
	ObjStore& st = chart->GetObjects();
	int i = st.Find(obj_sel_name);
	if (i < 0) { obj_drag = false; return; }
	ChartObject& o = st[i];
	if (obj_drag_anchor >= 1) {
		ObjAnchor* a = obj_drag_anchor == 1 ? &o.a0 : obj_drag_anchor == 2 ? &o.a1 : &o.a2;
		a->time = t;
		a->price = pv;
	}
	else {
		int64 dt = t - drag_t0;
		double dp = pv - drag_p0;
		o.a0.time = drag_orig[0].time + dt;
		o.a0.price = drag_orig[0].price + dp;
		o.a1.time = drag_orig[1].time + dt;
		o.a1.price = drag_orig[1].price + dp;
		o.a2.time = drag_orig[2].time + dt;
		o.a2.price = drag_orig[2].price + dp;
	}
	chart->Refresh();
}

void GraphCtrl::EndObjectDrag() {
	if (!obj_drag) return;
	obj_drag = false;
	if (chart) {
		int i = chart->GetObjects().Find(obj_sel_name);
		if (i >= 0) chart->GetObjects().Save();   // single write per drag gesture
		chart->Refresh();
	}
}

void GraphCtrl::LocalObjectMenu(Bar& bar) {
	bar.Add(true, "Properties", THISBACK(MenuObjectProps));
	bar.Add(true, "Delete", THISBACK(MenuObjectDelete));
}

void GraphCtrl::MenuObjectProps() {
	if (!chart || !obj_sel_name.GetCount()) return;
	ObjStore& st = chart->GetObjects();
	int i = st.Find(obj_sel_name);
	if (i < 0) return;
	// Seam (package split): the properties DIALOG lives in the GUI app layer;
	// this middle-layer paint path only knows the callback. Unwired = headless
	// graph contexts (console dump tools) -- log and no-op there.
	if (ChartObjects::WhenRequestObjectProps)
		ChartObjects::WhenRequestObjectProps(chart->GetSymbol(), chart->GetTf(), st[i]);
	else
		LOG("MenuObjectProps: no props-dialog handler wired (headless graph context?)");
}

void GraphCtrl::MenuObjectDelete() {
	if (!chart || !obj_sel_name.GetCount()) return;
	// Facade route: keeps persistence + WhenObjectsChanged repaint consistent
	// with every other deletion source.
	ChartObjects::Delete(chart->GetSymbol(), chart->GetTf(), obj_sel_name);
	obj_sel_name.Clear();
	chart->Refresh();
}

bool GraphCtrl::Key(dword key, int count) {
	// G5b: Delete removes the selected object (via facade: persistence + repaint
	// ride the canonical path). Only consumed when something is actually selected.
	if (key == K_DELETE && obj_sel_name.GetCount()) {
		MenuObjectDelete();
		return true;
	}
	if (key == K_LEFT) {
		Seek(GetPos() + 10);
		return true;
	}
	if (key == K_RIGHT) {
		Seek(GetPos() - 10);
		return true;
	}
	if (key == K_HOME) {
		Seek(GetCount() - 1);
		return true;
	}
	if (key == K_END) {
		Seek(0);
		return true;
	}
	if (key == K_PAGEDOWN) {
		Seek(GetPos() - latest_screen_count);
		return true;
	}
	if (key == K_PAGEUP) {
		Seek(GetPos() + latest_screen_count);
		return true;
	}
	return false;
}

void GraphCtrl::MouseMove(Point p, dword keyflags) {
	// G5b: an active object drag suppresses pan entirely -- the gesture belongs
	// to the object, not the chart scroll.
	if (obj_drag) {
		UpdateObjectDrag(p);
		latest_mouse_move_pt = p;
		return;
	}
	if (mouse_left_is_down && latest_mouse_move_pt.x != -1) {
		int diff = latest_mouse_move_pt.x - p.x;
		Seek(GetPos() - diff);
	}
	latest_mouse_move_pt = p;

	if (show_timevalue_tool) {
		WhenMouseMove(p, this);
	}
}

void GraphCtrl::MouseWheel(Point p, int zdelta, dword keyflags) {
	// TODO: if in center area
	Seek(GetPos() + zdelta / 10);
}

void GraphCtrl::LeftDown(Point p, dword keyflags) {
	latest_left_down_pt = p;
	latest_mouse_move_pt = p;
	SetFocus();
	// G5b: object capture precedes pan -- a click on a selectable object grabs
	// it (anchor handle when within handle radius, whole body otherwise);
	// empty-space clicks clear the selection and fall through to normal nav.
	int anchor = 0;
	int i = HitObject(p, anchor);
	if (i >= 0) {
		ObjStore& st = chart->GetObjects();
		const ChartObject& o = st[i];
		obj_sel_name = o.name;
		obj_drag = true;
		obj_drag_anchor = anchor;
		drag_orig[0] = o.a0;
		drag_orig[1] = o.a1;
		drag_orig[2] = o.a2;
		ScreenToAnchor(p, drag_t0, drag_p0);
		mouse_left_is_down = true;
		if (show_timevalue_tool)
			WhenTimeValueTool(false);
		chart->Refresh();
		return;
	}
	obj_sel_name.Clear();
	mouse_left_is_down = true;
	if (show_timevalue_tool)
		WhenTimeValueTool(false);
}

void GraphCtrl::LeftUp(Point p, dword keyflags) {
	EndObjectDrag();   // commits any object-drag mutation with one store save
	mouse_left_is_down = false;
}

void GraphCtrl::RightDown(Point p, dword) {
	SetFocus();
	// G5b: right-click ON an object selects it and opens the object menu;
	// right-click on empty space keeps the full chart context menu.
	int anchor = 0;
	int i = HitObject(p, anchor);
	if (i >= 0) {
		obj_sel_name = chart->GetObjects()[i].name;
		chart->Refresh();
		MenuBar::Execute(THISBACK(LocalObjectMenu));
		return;
	}
	chart->OpenContextMenu();
}

void GraphCtrl::MiddleDown(Point p, dword keyflags) {
	WhenTimeValueTool(!show_timevalue_tool);
	WhenMouseMove(p, this);
}

int GraphCtrl::GetCount() {
	if (!chart || !chart->GetCore().GetBufferCount()) return 0;
	int c = chart->GetCore().GetBuffer(0).GetCount();
    return c;
}

int GraphCtrl::GetPos() {
	return chart->GetShift();
}

void GraphCtrl::Seek(int pos) {
	pos = Upp::max(0, Upp::min(GetCount()-1, pos));
	chart->SetShift(pos);
	chart->Refresh();
}

void GraphCtrl::GotMouseMove(Point p, GraphCtrl* g) {
	latest_mouse_move_pt.x = p.x;
	if (g == this)
		latest_mouse_move_pt.y = p.y;
	else
		latest_mouse_move_pt.y = -1;
	Refresh();
}

}
