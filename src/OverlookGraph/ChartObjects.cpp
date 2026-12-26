#include "ChartObjects.h"
#include <OverlookCore/Common.h>   // GetOverlookFile

namespace Overlook {

// ---- ObjStore ---------------------------------------------------------------

String ObjStore::PathFor(int sym, int tf) {
	// Flat file per store -- no subdirectory creation needed (GetOverlookFile
	// resolves next to the exe in tmp\). Format-tagged with a magic header on
	// load so wrong-file mixes fail safe to empty.
	return GetOverlookFile(Format("chart-objects-%d-%d.obj", sym, tf));
}

// Persistence format (G5a revision): TEXT lines, same deliberately dumb shape
// as every other runtime store (chart-theme.ini, marketwatch.ini,
// global-variables.txt). This fork's Stream offers serialization (<<) only --
// there is NO operator>> extraction anywhere in Core/Stream.h -- so binary
// reads are impossible without hand-rolled decoders. Line 1 is the magic tag;
// each object is one tab-separated line of 15 fields:
//   name  type  t1 p1  t2 p2  t3 p3  clr bg  style width  show selectable text
// Times are int64 epoch seconds written/read via StrDbl((int64)) -- doubles
// hold them exactly to 2^53. Prices use %.17g (exact round-trip). TAB/newline
// inside name/text are neutralized to spaces at write time, so the line format
// cannot be corrupted by input. Corrupt/partial files degrade to whatever
// parsed cleanly -- never fatal.
static String ObjEsc(String s) {
	s.Replace("\t", " ");
	s.Replace("\n", " ");
	s.Replace("\r", " ");
	return s;
}

void ObjStore::Load() {
	objs.Clear();
	String content = LoadFile(PathFor(sym, tf));
	if (!content.GetCount()) return;
	Vector<String> lines = Split(content, '\n');
	if (!lines.GetCount() || lines[0] != "OVLOBJ1") return;   // not ours / wrong format
	for(int i = 1; i < lines.GetCount(); i++) {
		if (!lines[i].GetCount()) continue;
		Vector<String> f = Split(lines[i], '\t');
		if (f.GetCount() < 15) continue;
		ChartObject o;
		o.name = f[0];
		o.type = Atoi(f[1]);
		o.a0.time  = (int64)StrDbl(~f[2]);
		o.a0.price = StrDbl(~f[3]);
		o.a1.time  = (int64)StrDbl(~f[4]);
		o.a1.price = StrDbl(~f[5]);
		o.a2.time  = (int64)StrDbl(~f[6]);
		o.a2.price = StrDbl(~f[7]);
		o.clr   = Atoi(f[8]);
		o.bg    = Atoi(f[9]);
		o.style = Atoi(f[10]);
		o.width = Atoi(f[11]);
		o.show = Atoi(f[12]) != 0;
		o.selectable = Atoi(f[13]) != 0;
		o.text = f[14];
		objs.Add(o);
	}
}

void ObjStore::Save() const {
	FileOut f(PathFor(sym, tf));
	if (!f) return;
	f << String("OVLOBJ1\n");
	for(int i = 0; i < objs.GetCount(); i++) {
		const ChartObject& o = objs[i];
		// IMPORTANT: numbers go through STRING concatenation, never FileOut <<
		// directly -- Stream::Put writes RAW bytes for arithmetic types, which
		// would corrupt the text format. String::operator<< formats decimals.
		String line;
		line << ObjEsc(o.name) << "\t" << o.type
		     << "\t" << o.a0.time << "\t" << Format("%.17g", o.a0.price)
		     << "\t" << o.a1.time << "\t" << Format("%.17g", o.a1.price)
		     << "\t" << o.a2.time << "\t" << Format("%.17g", o.a2.price)
		     << "\t" << o.clr << "\t" << o.bg << "\t" << o.style << "\t" << o.width
		     << "\t" << (o.show ? 1 : 0) << "\t" << (o.selectable ? 1 : 0)
		     << "\t" << ObjEsc(o.text) << "\n";
		f << line;
	}
}

int ObjStore::Find(const String& name) const {
	for(int i = 0; i < objs.GetCount(); i++)
		if (objs[i].name == name)
			return i;
	return -1;
}

int ObjStore::Add(const String& name, int type) {
	if (!name.GetCount()) return -1;
	if (Find(name) >= 0) return -1;   // unique-name rule (MT4 semantics)
	ChartObject& o = objs.Add();
	o.name = name;
	o.type = type;
	return objs.GetCount() - 1;
}

bool ObjStore::Remove(int i) {
	if (i < 0 || i >= objs.GetCount()) return false;
	objs.Remove(i);
	return true;
}

bool ObjStore::RemoveName(const String& name) {
	int i = Find(name);
	if (i < 0) return false;
	objs.Remove(i);
	return true;
}

int ObjStore::DeleteAll() {
	int n = objs.GetCount();
	objs.Clear();
	return n;
}

// ---- Registry ----------------------------------------------------------------

ObjStore& GetObjStore(int sym, int tf) {
	// Raw-pointer registry on purpose: One<T> is non-copyable in this fork and
	// VectorMap's Add path demands it. Stores are process-lifetime BY DESIGN
	// (charts hold raw pointers into them; deliberate bounded leak, dozens max).
	static VectorMap<String, ObjStore*> stores;
	static Vector<ObjStore*> owned;
	String key = Format("%d:%d", sym, tf);
	int q = stores.Find(key);   // AMap::Find(int) -- returns -1 when absent
	if (q >= 0) return *stores[q];
	ObjStore* st = new ObjStore(sym, tf);
	st->Load();
	owned.Add(st);
	stores.Add(key, st);
	return *st;
}

// ---- Synthetic bar-time model (see caveat block in ChartObjects.h) -----------

int64 ObjectsRefTime(int period_sec) {
	if (period_sec <= 0) period_sec = 60;
	int64 now = GetSysTime().Get();
	return now - now % period_sec;   // floor to the current period boundary
}

int ObjectsBarsFromLatest(int64 t, int period_sec) {
	if (period_sec <= 0) period_sec = 60;
	int64 d = ObjectsRefTime(period_sec) - t;
	if (d <= 0) return 0;            // future-dated anchor clamps to newest bar
	return (int)(d / period_sec);
}

int64 ObjectsTimeAtBarsFromLatest(int bfl, int period_sec) {
	if (period_sec <= 0) period_sec = 60;
	return ObjectsRefTime(period_sec) - (int64)bfl * period_sec;
}

// ---- Facade ------------------------------------------------------------------

namespace ChartObjects {

Callback WhenObjectsChanged;
Callback3<int, int, const ChartObject&> WhenRequestObjectProps;

String ObjectTypeName(int type) {
	switch (type) {
	case OBJ_VLINE:          return "Vertical line";
	case OBJ_HLINE:          return "Horizontal line";
	case OBJ_TREND:          return "Trendline";
	case OBJ_RAY:            return "Ray";
	case OBJ_SEGMENT:        return "Segment";
	case OBJ_RECTANGLE:      return "Rectangle";
	case OBJ_TRIANGLE:       return "Triangle";
	case OBJ_ELLIPSE:        return "Ellipse";
	case OBJ_TEXT:           return "Text";
	case OBJ_ARROW_UP:       return "Arrow up";
	case OBJ_ARROW_DOWN:     return "Arrow down";
	case OBJ_MARK_THUMBS_UP: return "Mark thumbs up";
	case OBJ_MARK_THUMBS_DOWN:return "Mark thumbs down";
	case OBJ_MARK_STOP:      return "Mark stop";
	case OBJ_MARK_CHECK:     return "Mark check";
	case OBJ_PRICE_LABEL_LEFT: return "Price label left";
	case OBJ_PRICE_LABEL_RIGHT:return "Price label right";
	case OBJ_FIBO_RETRACE:   return "Fibonacci retracement";
	case OBJ_FIBO_CHANNEL:   return "Fibonacci channel";
	case OBJ_REGRESSION_CHANNEL: return "Regression channel";
	case OBJ_EQUIDISTANT_CHANNEL: return "Equidistant channel";
	case OBJ_STDDEV_CHANNEL: return "StdDev channel";
	case OBJ_GANN_LINE:      return "Gann line";
	case OBJ_GANN_FAN:       return "Gann fan";
	case OBJ_GANN_GRID:      return "Gann grid";
	case OBJ_FIBO_EXPANSION: return "Fibonacci expansion";
	case OBJ_FIBO_FAN:       return "Fibonacci fan";
	case OBJ_FIBO_ARC:       return "Fibonacci arc";
	case OBJ_TIME_ZONES:     return "Time zones";
	default: return Format("Type %d", type);
	}
}

static Mutex& FacadeMutex() {
	static Mutex m;
	return m;
}

int Create(int sym, int tf, const String& name, int type,
           int64 t1, double p1, int64 t2, double p2) {
	Mutex::Lock lock(FacadeMutex());
	ObjStore& st = GetObjStore(sym, tf);
	int i = st.Add(name, type);
	if (i < 0) return -1;
	ChartObject& o = st[i];
	o.a0.time = t1; o.a0.price = p1;
	o.a1.time = t2; o.a1.price = p2;
	st.Save();
	if (WhenObjectsChanged) WhenObjectsChanged();
	return i;
}

bool Delete(int sym, int tf, const String& name) {
	Mutex::Lock lock(FacadeMutex());
	ObjStore& st = GetObjStore(sym, tf);
	if (!st.RemoveName(name)) return false;
	st.Save();
	if (WhenObjectsChanged) WhenObjectsChanged();
	return true;
}

int DeleteAll(int sym, int tf) {
	Mutex::Lock lock(FacadeMutex());
	ObjStore& st = GetObjStore(sym, tf);
	int n = st.DeleteAll();
	if (n) {
		st.Save();
		if (WhenObjectsChanged) WhenObjectsChanged();
	}
	return n;
}

int Total(int sym, int tf) {
	Mutex::Lock lock(FacadeMutex());
	return GetObjStore(sym, tf).GetCount();
}

String GetName(int sym, int tf, int index) {
	Mutex::Lock lock(FacadeMutex());
	ObjStore& st = GetObjStore(sym, tf);
	if (index < 0 || index >= st.GetCount()) return "";
	return st[index].name;
}

// Mutating setter core: resolve object, apply, save, notify. prop validated
// per-type by the typed wrappers below.
static bool ApplyProp(int sym, int tf, const String& name, Prop prop,
                      int ival, double dval, const String& sval, int mode) {
	Mutex::Lock lock(FacadeMutex());
	ObjStore& st = GetObjStore(sym, tf);
	int i = st.Find(name);
	if (i < 0) return false;
	ChartObject& o = st[i];
	// Time props accept BOTH setters: epochs exceed int32 after 2038, so the
	// canonical route is SetDouble (doubles hold int64 epoch values exactly up
	// to 2^53); SetInteger remains for callers with small values. When both are
	// nonzero-ish the double wins.
	switch (prop) {
	case PROP_TIME1:   o.a0.time = dval != 0.0 ? (int64)dval : ival; break;
	case PROP_PRICE1:  o.a0.price = dval; break;
	case PROP_TIME2:   o.a1.time = dval != 0.0 ? (int64)dval : ival; break;
	case PROP_PRICE2:  o.a1.price = dval; break;
	case PROP_TIME3:   o.a2.time = dval != 0.0 ? (int64)dval : ival; break;
	case PROP_PRICE3:  o.a2.price = dval; break;
	case PROP_COLOR:   o.clr = ival; break;
	case PROP_COLOR_BG:o.bg = ival; break;
	case PROP_STYLE:   o.style = ival; break;
	case PROP_WIDTH:   o.width = ival; break;
	case PROP_TEXT:    o.text = sval; break;
	case PROP_NAME:
		// Rename must preserve uniqueness; refuse collisions like Add does.
		if (!sval.GetCount() || (st.Find(sval) >= 0 && st.Find(sval) != i)) return false;
		o.name = sval;
		break;
	case PROP_TYPE:    o.type = ival; break;
	case PROP_SHOW:    o.show = ival != 0; break;
	case PROP_SELECTABLE: o.selectable = ival != 0; break;
	default: return false;
	}
	(void)dval; (void)sval; (void)mode;
	st.Save();
	if (WhenObjectsChanged) WhenObjectsChanged();
	return true;
}

bool SetInteger(int sym, int tf, const String& name, Prop prop, int value) {
	return ApplyProp(sym, tf, name, prop, value, 0, "", 0);
}

bool SetDouble(int sym, int tf, const String& name, Prop prop, double value) {
	switch (prop) {
	case PROP_PRICE1: case PROP_PRICE2: case PROP_PRICE3:
	case PROP_TIME1: case PROP_TIME2: case PROP_TIME3:   // int64-safe epoch route
		return ApplyProp(sym, tf, name, prop, 0, value, "", 1);
	default:
		return false;   // remaining props go through SetInteger/SetString
	}
}

bool SetString(int sym, int tf, const String& name, Prop prop, const String& value) {
	switch (prop) {
	case PROP_TEXT: case PROP_NAME:
		return ApplyProp(sym, tf, name, prop, 0, 0, value, 2);
	default:
		return false;
	}
}

// ---- Getter family ------------------------------------------------------------
// One resolve-under-lock core feeding the three typed wrappers, so all routes
// see the same snapshot and an unknown object/prop fails identically on each.
static bool ReadProp(int sym, int tf, const String& name, Prop prop,
                     double& dval, int& ival, String& sval, bool& ok) {
	Mutex::Lock lock(FacadeMutex());
	ObjStore& st = GetObjStore(sym, tf);
	int i = st.Find(name);
	if (i < 0) return false;
	const ChartObject& o = st[i];
	ok = true;
	switch (prop) {
	case PROP_TIME1:   dval = (double)o.a0.time;   break;
	case PROP_PRICE1:  dval = o.a0.price;          break;
	case PROP_TIME2:   dval = (double)o.a1.time;   break;
	case PROP_PRICE2:  dval = o.a1.price;          break;
	case PROP_TIME3:   dval = (double)o.a2.time;   break;
	case PROP_PRICE3:  dval = o.a2.price;          break;
	case PROP_COLOR:   ival = o.clr;               break;
	case PROP_COLOR_BG:ival = o.bg;                break;
	case PROP_STYLE:   ival = o.style;             break;
	case PROP_WIDTH:   ival = o.width;             break;
	case PROP_TEXT:    sval = o.text;              break;
	case PROP_NAME:    sval = o.name;              break;
	case PROP_TYPE:    ival = o.type;              break;
	case PROP_SHOW:    ival = o.show ? 1 : 0;      break;
	case PROP_SELECTABLE: ival = o.selectable ? 1 : 0; break;
	default: ok = false; return false;
	}
	return true;
}

// Route rules per property class (documented in the header):
//   times/prices -> GetDouble only; style ints -> GetInteger (+GetString text
//   rendering for script clients); text/name -> GetString only.
static bool IsIntProp(Prop p) {
	switch (p) {
	case PROP_COLOR: case PROP_COLOR_BG: case PROP_STYLE: case PROP_WIDTH:
	case PROP_TYPE: case PROP_SHOW: case PROP_SELECTABLE:
		return true;
	default: return false;
	}
}

static bool IsDoubleProp(Prop p) {
	switch (p) {
	case PROP_TIME1: case PROP_PRICE1: case PROP_TIME2:
	case PROP_PRICE2: case PROP_TIME3: case PROP_PRICE3:
		return true;
	default: return false;
	}
}

bool GetInteger(int sym, int tf, const String& name, Prop prop, int& out) {
	if (!IsIntProp(prop)) return false;
	double d; int i; String s; bool ok;
	if (!ReadProp(sym, tf, name, prop, d, i, s, ok)) return false;
	out = i;
	return true;
}

bool GetDouble(int sym, int tf, const String& name, Prop prop, double& out) {
	if (!IsDoubleProp(prop)) return false;
	double d; int i; String s; bool ok;
	if (!ReadProp(sym, tf, name, prop, d, i, s, ok)) return false;
	out = d;
	return true;
}

bool GetString(int sym, int tf, const String& name, Prop prop, String& out) {
	double d; int i; String s; bool ok;
	if (!ReadProp(sym, tf, name, prop, d, i, s, ok)) return false;
	if (prop == PROP_TEXT || prop == PROP_NAME)
		out = s;
	else if (IsIntProp(prop))
		out = AsString(i);
	else
		out = FormatDoubleFix(d, 8);   // epoch/price props as fixed-point text
	return true;
}

}

}