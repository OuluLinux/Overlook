#ifndef _Overlook_ChartObjects_h_
#define _Overlook_ChartObjects_h_

#include <Core/Core.h>
#include <CtrlLib/CtrlLib.h>       // Callback -- header stays self-contained (separate compilation)
#include <OverlookCore/Common.h>   // ChartObject v2 + OBJ_* enum

namespace Overlook {

class Chart;

// ============================================================================
// G5a chart-object store + MQL-facing facade (design: repo
// tmp/27-g5-graph-objects-design.md; Seppo ruling 2026-12-25).
//
// Ownership (Seppo-ruled recommendation): objects are SHARED per symbol+tf --
// one ObjStore per pair, every chart window showing that pair renders the same
// array. NOT per-window layers (MT4's exact split can layer on later).
//
// Threading: mutations are expected from the GUI thread and (future) script
// threads; the facade serializes with its own mutex. ObjStore itself is dumb.
//
// Persistence: flat file per store, GetOverlookFile("chart-objects-<sym>-<tf>.obj"),
// binary Stream dump with a magic header. Saved on every mutation.
// ============================================================================

class ObjStore {
	int sym = -1, tf = -1;
	Array<ChartObject> objs;

public:
	typedef ObjStore CLASSNAME;

	ObjStore() {}
	ObjStore(int sym, int tf) : sym(sym), tf(tf) {}

	static String PathFor(int sym, int tf);

	void Load();               // missing/corrupt file -> empty store (never fatal)
	void Save() const;         // silent no-op on IO failure (same policy as themes)

	int Find(const String& name) const;              // index or -1
	int Add(const String& name, int type);          // appends; returns index or -1 if duplicate name
	bool Remove(int i);
	bool RemoveName(const String& name);
	int DeleteAll();
	int GetCount() const {return objs.GetCount();}
	ChartObject& operator[](int i) {return objs[i];}
	const ChartObject& operator[](int i) const {return objs[i];}
	int GetSymbol() const {return sym;}
	int GetTf() const {return tf;}
};

// Process-wide registry; stores live forever once created (tiny, and charts
// hold raw pointers into them -- process lifetime keeps references valid).
ObjStore& GetObjStore(int sym, int tf);

// ---- Synthetic bar-time model ----------------------------------------------
// PROVENANCE CAVEAT (G5a): Overlook's render pipeline has NO real per-bar
// timestamps yet -- DataBridge's time plumbing is stubbed (DataBridge.cpp is
// an empty shell) and the price buffers carry no time axis. Anchors are stored
// as true epoch seconds (MT4 semantics, MQL-compatible), but anchor->screen
// conversion derives bar offsets arithmetically from the bar period against a
// host-clock reference floored to the period boundary:
//     bars_from_latest = (ref - t) / period_seconds
// Host-vs-broker clock drift therefore offsets ALL objects uniformly until the
// storage layer exposes genuine per-bar times (task #34 territory). Documented
// deviation from the design doc's ideal; the API surface does not change when
// the real mapping lands -- only these helpers' internals do.
int64 ObjectsRefTime(int period_sec);                       // now floored to boundary
int   ObjectsBarsFromLatest(int64 t, int period_sec);       // >=0; uses its own ref
int64 ObjectsTimeAtBarsFromLatest(int bfl, int period_sec);

// ---- Facade ------------------------------------------------------------------
// ONE implementation, two callers (design S5): Insert-menu handlers and future
// MQL intrinsics bind these names. Property constants deliberately mirror
// MQL4/5 ENUM_OBJECT_PROPERTY_* where the mapping is 1:1 so an MQL binding is
// a name-mapping exercise, not a redesign.
namespace ChartObjects {

enum Prop {
	PROP_TIME1,      // a0.time   (MQL OBJPROP_TIME1 domain)
	PROP_PRICE1,     // a0.price
	PROP_TIME2,      // a1.time
	PROP_PRICE2,     // a1.price
	PROP_TIME3,      // a2.time
	PROP_PRICE3,     // a2.price
	PROP_COLOR,      // packed 0xRRGGBB stroke color (-1 unset)
	PROP_COLOR_BG,   // packed 0xRRGGBB fill (-1 none)
	PROP_STYLE,
	PROP_WIDTH,
	PROP_TEXT,
	PROP_NAME,
	PROP_TYPE,
	PROP_SHOW,
	PROP_SELECTABLE
};

// Human-readable type name (props dialog labels, future MQL diagnostics).
String ObjectTypeName(int type);

// Create returns the new object's index, or -1 (duplicate name / bad args).
int  Create(int sym, int tf, const String& name, int type,
            int64 t1 = 0, double p1 = 0, int64 t2 = 0, double p2 = 0);
bool Delete(int sym, int tf, const String& name);
int  DeleteAll(int sym, int tf);
int  Total(int sym, int tf);
String GetName(int sym, int tf, int index);
bool SetInteger(int sym, int tf, const String& name, Prop prop, int value);
bool SetDouble(int sym, int tf, const String& name, Prop prop, double value);
bool SetString(int sym, int tf, const String& name, Prop prop, const String& value);

// Getter family (design S5 contract: "bool Get... (same shapes)"). Reads are
// lock-serialized like the setters so a script thread never observes a torn
// object mid-mutation. Typed routing mirrors the setter rules: epoch times and
// prices come back as doubles (int64-exact up to 2^53); everything else as
// integers; TEXT/NAME additionally as strings. PROP_NAME/PROP_TYPE always
// answer on all three routes so callers can probe an object's identity without
// knowing which route it lives on.
bool GetInteger(int sym, int tf, const String& name, Prop prop, int& out);
bool GetDouble (int sym, int tf, const String& name, Prop prop, double& out);
bool GetString (int sym, int tf, const String& name, Prop prop, String& out);

// Fired after EVERY successful mutation; Overlook wires this once at startup
// to repaint the visible chart. Null-safe when unwired. NB: this fork's bare
// Callback IS CallbackN<> (zero-arg); Callback<void()> is NOT valid syntax here.
extern Callback WhenObjectsChanged;

// Seam for the per-object PROPERTIES dialog (package split 2026-12-25):
// GraphCtrl (middle layer) must not include GUI Dialogs.h, so the right-click
// Properties action routes through here -- the app layer registers a handler
// taking (symbol, tf, object). Unwired = headless graph contexts: the menu
// item logs and no-ops. Same fork rule as above: plain function or THISBACK
// method; raw lambdas do not convert.
extern Callback3<int, int, const ChartObject&> WhenRequestObjectProps;

}

}

#endif