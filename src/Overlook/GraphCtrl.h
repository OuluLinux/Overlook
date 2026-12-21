#ifndef _Overlook_GraphCtrl_h_
#define _Overlook_GraphCtrl_h_

namespace Overlook {

enum {GRAPH_PRICE_NONE, GRAPH_PRICE_BAR, GRAPH_PRICE_CANDLESTICKS, GRAPH_PRICE_LINE};

class Chart;

// TEMP(diag): headless chart-render diagnostics (-diag in main.cpp).
// PaintCandlesticks appends every painted candle body rect here while
// g_diag_capture is set; the diag run writes them to its output file.
extern Vector<Rect> g_diag_candle_rects;
extern bool g_diag_capture;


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
	void PostRefresh() {PostCallback(THISBACK(GraphCtrlRefresh));}
	void GraphCtrlRefresh() {Refresh();}
	void AddSource(Ptr<CoreIO> new_src) {
		this->src.Add(new_src);
		// TEMP(graph-empty): trace which cores get wired into each graph pane
		if (new_src)
			LOG("TEMP(addsource) factory=" << new_src->GetFactory() << " sym=" << new_src->GetSymbol() << " tf=" << new_src->GetTimeframe() << " outputs=" << new_src->GetOutputCount() << " buffers=" << new_src->GetBufferCount());
	}
	void SetRightOffset(bool b=true) {right_offset = b;}
	virtual void Paint(Draw& w);
	virtual bool Key(dword key, int count);
	virtual void MouseMove(Point p, dword keyflags);
	virtual void MouseWheel(Point p, int zdelta, dword keyflags);
	virtual void LeftDown(Point p, dword keyflags);
	virtual void LeftUp(Point p, dword keyflags);
	virtual void RightDown(Point, dword);
	virtual void MiddleDown(Point p, dword keyflags);
	
	void GetDataRange(Core& cont, int buffer);
	int GetCount();
	int GetPos();
	bool IsTimeValueToolShown() const {return show_timevalue_tool;}
	
	void Seek(int pos);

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
