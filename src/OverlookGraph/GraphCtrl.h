#ifndef _Overlook_GraphCtrl_h_
#define _Overlook_GraphCtrl_h_

// Self-contained middle-layer header (package split 2026-12-25).
#include <CtrlLib/CtrlLib.h>
#include <OverlookCore/Core.h>      // Ptr<CoreIO> sources

#include "ChartObjects.h"   // G5b: ObjStore/ObjAnchor types for interaction state

namespace Overlook {

enum {GRAPH_PRICE_NONE, GRAPH_PRICE_BAR, GRAPH_PRICE_CANDLESTICKS, GRAPH_PRICE_LINE};

class Chart;

// TEMP(diag): headless chart-render diagnostics (-diag in main.cpp).
// PaintCandlesticks appends every painted candle body rect here while
// g_diag_capture is set; the diag run writes them to its output file.
extern Vector<Rect> g_diag_candle_rects;
extern bool g_diag_capture;
extern int  g_diag_thin_skipped;
extern int  g_diag_guard_skipped;   // rows refused by render guards (count-mismatch / bad-value)
extern double g_diag_window_lo;
extern double g_diag_window_hi;


// Class for different visual settings of a graph
class GraphSettings : public Moveable<GraphSettings> {
	
	
	// Vars
	//Vector<double> settings;
	int type;
	
	
public:
	
	//IndiSettingNode node;
	
	
	
	// Ctors
	GraphSettings() {type = -1;}
	GraphSettings(const GraphSettings& gs) {*this = gs;}
	
	
	// Main funcs
	GraphSettings& operator= (const GraphSettings& gs) {
		//node = gs.node;
		type = gs.type;
		return *this;
	}
	/*GraphSettings& operator= (const IndiSettingNode& in) {
		node = in;
		return *this;
	}*/
	
	
	// Get funcs
	int GetType() const {return type;}
	
	// Set funcs
	void SetType(int i) {type = i;}
	
};

class GraphCtrl : public Ctrl {
	
protected:
	friend class Overlook;
	
	Vector<Ptr<CoreIO> > src;
	Point latest_left_down_pt, latest_mouse_move_pt;
	double hi, lo;
	int shift;
	int div, count;
	int datapos;
	int real_screen_count, latest_screen_count;
	int last_time_value_tool_pos = 0;
	int id = -1;
	bool mouse_left_is_down, show_timevalue_tool;
	bool right_offset;
	
	
	Rect r;
    double diff;
    int pos, x, y, h, c, data_shift, data_begin, data_count, draw_type, style, line_width, line_style;
	int buf_count;
	// G5a: bar length in seconds captured per paint (DataBridge cores), used by
	// ScreenToAnchor for the synthetic anchor-time mapping. Default 60s.
	int obj_period_sec = 60;

	// ---- G5b object interaction state ---------------------------------------
	String obj_sel_name;          // selected object NAME (" " = none); name-keyed so
	                              // it survives index shifts from inserts/deletes
	bool   obj_drag = false;      // left-button object drag; suppresses pan while true
	int    obj_drag_anchor = 0;   // 0 = whole body, 1..3 -> a0..a2
	ObjAnchor drag_orig[3];       // anchor snapshot taken at drag start (body deltas)
	int64  drag_t0 = 0;           // grab-point time/price (delta origin for body drags)
	double drag_p0 = 0;

	bool  PrepObjGeom();                        // caches r/diff/h; false when unusable
	int   ObjX(int64 t) const;                  // synthetic time model -> screen x
	int   ObjY(double p) const;                 // price -> screen y
	int   ObjAnchorPts(const ChartObject& co, Point out[3]) const;  // handle points + count
	int   HitObject(Point p, int& anchor_out);  // topmost hit store index, or -1
	void  UpdateObjectDrag(Point p);
	void  EndObjectDrag();
	void  LocalObjectMenu(Bar& bar);
	void  MenuObjectProps();
	void  MenuObjectDelete();
	
protected:
	friend class Chart;
	
	Chart* chart = NULL;
	
	
	void ShowTimeValueTool(bool b) {show_timevalue_tool = b;}
	void GotMouseMove(Point p, GraphCtrl* g);
	void DrawBorder(Draw& W);
	void DrawGrid(Draw& W, bool draw_vert_grid);
	void DrawLines(Draw& d, Core& cont);
	void PaintCoreLine(Draw& d, Core& cont, int shift, int buffer);
	void DrawLabels(Draw& d, Core& cont);
	void PaintHeatmap(Draw& d, Core& cont);
	void DrawObject(Draw& d, Core& cont, const ChartObject& co);
	Rect GetGraphCtrlRect();
	
	
public:
	
    typedef GraphCtrl CLASSNAME;
    GraphCtrl();
    
    void PaintCandlesticks(Draw& W, Core& values);
	// Headless-dump seam (2026-12-25): render every primitive straight into
	// the given surface; Paint() = offscreen ImageDraw + RenderTo + one blit.
	void RenderTo(Draw& w);
	void PostRefresh() {PostCallback(THISBACK(GraphCtrlRefresh));}
	void GraphCtrlRefresh() {Refresh();}
	void AddSource(Ptr<CoreIO> new_src) {
		this->src.Add(new_src);
	}
	void SetRightOffset(bool b=true) {right_offset = b;}
	virtual void Paint(Draw& w);
	virtual bool Key(dword key, int count);
	virtual void MouseMove(Point p, dword keyflags);
	virtual void MouseWheel(Point p, int zdelta, dword keyflags);
	virtual void LeftDown(Point p, dword keyflags);
	virtual void LeftUp(Point p, dword keyflags);
	virtual void RightDown(Point p, dword);
	virtual void MiddleDown(Point p, dword keyflags);
	
	void GetDataRange(Core& cont, int buffer, bool thin_mask = false);
	int GetCount();
	int GetPos();
	bool IsTimeValueToolShown() const {return show_timevalue_tool;}
	
	void Seek(int pos);

	// G5a: inverse of the object paint mapping -- screen point -> anchor
	// (epoch seconds + price). Uses the synthetic bar-time model (see
	// ChartObjects.h caveat). Returns false when the pane has never painted
	// (no valid geometry yet) or div/h are unusable. Non-const because
	// GetGraphCtrlRect() mutates cached geometry in this fork.
	bool ScreenToAnchor(Point p, int64& time_out, double& price_out);

	// TEMP(diag): paint-geometry exposure for headless rect export
	int DbgScreenCount() const {return count;}
	int DbgShift() const {return shift;}
	double DbgHi() const {return hi;}
	double DbgLo() const {return lo;}
	
	Callback2<Point, GraphCtrl*> WhenMouseMove;
	Callback1<bool> WhenTimeValueTool;
	
	
};

}

#endif
