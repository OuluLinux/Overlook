#include "Overlook.h"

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
	if (v.GetBufferValue(3, pos) > 0)
		return false;
	return v.GetBufferValue(1, pos) == 0 && v.GetBufferValue(2, pos) == 0;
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
        if (pos > cont.GetBuffer(buffer).GetCount()) continue;
        if (pos >= c || pos < data_begin) continue;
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

void GraphCtrl::Paint(Draw& draw) {
	if (src.IsEmpty()) {draw.DrawRect(GetSize(), chart ? chart->theme.background : White()); return;}
	
	
	System& sys = GetSystem();
	
	Size sz(GetSize());
	ImageDraw w(sz);
	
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
    
    if (!src[0]) {
		draw.DrawImage(0,0,w);
		return;
	}
    
    int sym = src[0]->GetSymbol();
    int tf = src[0]->GetTf();
    if (sym == -1 || tf == -1) {
        LOG("GraphCtrl::Paint invalid tf");
        draw.DrawImage(0,0,w);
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
		if (!cont_) {draw.DrawImage(0,0,w); return;} // just bail out
		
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
			PaintCandlesticks(w, cont);
		} else {
			if (graph_label.GetCount()) graph_label += ", ";
			
			graph_label += System::GetCoreFactories()[cont.GetFactory()].a;
			
			int bufs = cont.GetVisibleCount();
			for(int j = bufs-1; j >= 0; j--) {
				PaintCoreLine(w, cont, shift,j);
			}
		}
		
		if (id == 0 && i == 0) {
		    for(int i = 0; i < chart->objects.GetCount(); i++) {
				DrawObject(w, cont, chart->objects[i]);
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
    
    
    
    draw.DrawImage(0,0,w);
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
        { double dbg_l = values.GetBufferValue(1, pos); double dbg_h = values.GetBufferValue(2, pos); if (dbg_l < g_diag_window_lo) g_diag_window_lo = dbg_l; if (dbg_h > g_diag_window_hi) g_diag_window_hi = dbg_h; } if (GraphThinRow(values, pos)) {g_diag_thin_skipped++; continue;}

        double open  = values.GetBufferValue(0, pos);
        double low   = values.GetBufferValue(1, pos);
        double high  = values.GetBufferValue(2, pos);
		// Close = next row's open, but NEVER a thin row's zero: bridge across
		// the gap to the next real bar so a candle adjacent to an EMPTY second
		// does not draw a body plunging to zero (MT4-style continuous line).
		int cp = pos + 1;
		while (cp < c && GraphThinRow(values, cp)) cp++;
		double close =
			cp < c ?
				values.GetBufferValue(0, cp) :
				open;
        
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

void GraphCtrl::DrawObject(Draw& d, Core& cont, const ChartObject& co) {
	buf_count = data_count;
	r = GetGraphCtrlRect();
	diff = hi - lo;
	h = r.GetHeight();
	
	if (co.type == OBJ_TREND) {
		int x = border;
		int x0i = co.pos0 + count + shift - buf_count;
		int x0 = (x+(x0i+0.5)*div);
		int y0 = (int)(r.top +  (1 - (co.price0  - lo) / diff) * h);
		int x1i = co.pos1 + count + shift - buf_count;
		int x1 = (x+(x1i+0.5)*div);
		int y1 = (int)(r.top +  (1 - (co.price1  - lo) / diff) * h);
		
		int ydiff = y0 - y1;
		int xdiff = x0 - x1;
		while (r.Contains(Point(x1, y1))) {
			x1 -= xdiff;
			y1 -= ydiff;
		}
		while (r.Contains(Point(x0, y0))) {
			x0 += xdiff;
			y0 += ydiff;
		}
		
		d.DrawLine(x0, y0, x1, y1, 2, co.clr);
	}
	else if (co.type == OBJ_VLINE) {
		int x = border;
		int x0i = co.pos0 + count + shift - buf_count;
		int x0 = (x+(x0i+0.5)*div);
		
		d.DrawLine(x0, r.top, x0, r.bottom, 2, co.clr);
	}
}

bool GraphCtrl::Key(dword key, int count) {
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
	mouse_left_is_down = true;
	if (show_timevalue_tool)
		WhenTimeValueTool(false);
}

void GraphCtrl::LeftUp(Point p, dword keyflags) {
	mouse_left_is_down = false;
}

void GraphCtrl::RightDown(Point, dword) {
	SetFocus();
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
