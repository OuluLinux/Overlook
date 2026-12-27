#ifndef _Overlook_Common_h_
#define _Overlook_Common_h_

#undef ASSERTEXC

#undef DLOG
#define DLOG(x)

// GUI-only residue stays here but compiles away in console builds: the core
// pkg must link WITHOUT CtrlLib/Draw/Painter (Seppo 2026-12-24 CLI ruling).
#ifdef flagGUI
#include <CtrlLib/CtrlLib.h>
#include <PushNotification/PushNotification.h>
#define IMAGECLASS OverlookImg
#define IMAGEFILE <Overlook/Overlook.iml>
#include <Draw/iml_header.h>
#endif

#ifdef flagMSC
#include <intrin.h>
#endif


#define TRAININGAREA_FACTOR 0.95
#define SIGNALSCALE 100
#define MAX_SYMOPEN 5
#define FMLIMIT 0.6
#define TPLIMIT 0.1

#define REFRESH_FROM_FASTER 1

// First D1.N phase-pseudo-TF index under an 8-TF broker table (broker TFs
// 0..7, H12 at 8). Guards test phases by NAME via System::IsPhaseTf since
// 2026-12-23 (mgr #29 phase 2) -- appended real TFs (S1..S30) sit above the
// phase rows and must never be read as phases; this constant remains only
// for the phase-number arithmetic in DataBridgeCommon::SyncData.
#define PHASETF 9

namespace Config {
extern Upp::IniBool import_data;
extern Upp::IniBool use_internet_m1_data;
extern Upp::IniBool wait_mt4;
extern Upp::IniBool have_sys_signal;
extern Upp::IniBool fixed_tplimit;
extern Upp::IniString arg_addr;
extern Upp::IniInt arg_port;
extern Upp::IniInt start_time;
extern Upp::IniInt server_port;
extern Upp::IniInt server_max_sessions;
extern Upp::IniString server_title;

// G6 handoff seam (task 042, ruling in tmp/27 section 7): explicit full path
// to the MetaEditor executable. Empty = auto-locate (terminal folders ->
// PATH); set-but-missing REFUSES loudly instead of silently falling through.
extern Upp::IniString metaeditor_path;

// Runtime memory streaming: hard cap (MB) on the resident memory of cache-backed
// buffer values during interactive sessions; <= 0 disables enforcement (escape
// hatch). Batch/CLI modes switch the budget manager off entirely regardless.
extern Upp::IniInt mem_budget_mb;

// Storage-v2 P3: write v2-compressed value columns on -import instead of raw
// f64. DEFAULT OFF until the reader side (P3 tasks #23/#24: LoadCache/Get
// decode path + block index) lands -- D1 migration is purge-and-re-export, so
// enabling this before readers exist would destroy working caches with
// files nothing can load. See tmp/12-p3-worklog.md.
extern Upp::IniBool compress_v2;

// Storage-v2 P4: budget cap (MB) on the L1 converted-window cache (decoded
// quantized windows keyed sym/tf/col/block; see L1WindowCache.h). Swept from
// CacheBudget::Enforce() alongside the core-chain ceiling; <= 0 disables L1
// enforcement only (L2 residency budget is mem_budget_mb -- independent knobs).
extern Upp::IniInt l1_cache_mb;

// Storage-v2 P6 (#31, §7): total byte cap (MB) on the disk-backed f64 SCRATCH
// store under tmp\scratch (see ScratchStore.h). LRU-swept from
// CacheBudget::Enforce()'s tail beside the L1 forward; <= 0 disables sweeping.
// Scratch NEVER becomes permanent residence -- location-bounded + capped + no
// promotion API are the three structural guarantees behind that rule.
extern Upp::IniInt scratch_mb;

// Storage-v2 P7 (#32, §8/D11): byte cap (MB) on the indicator-validity MANIFEST
// tree under tmp\indcache (see IndCache.h). Class-dominant LRU sweep from
// CacheBudget::Enforce()'s tail; <= 0 disables sweeping. Value-tier capping
// stays a wiring-increment decision (tmp/17-p7-worklog.md boundary honesty).
extern Upp::IniInt indcache_mb;

extern Upp::IniBool email_enable;
extern Upp::IniString email_user;
extern Upp::IniString email_pass;
extern Upp::IniString email_server;
extern Upp::IniInt email_port;
}

// Loader-window progress bridge. IMPLEMENTED HERE in the core pkg (not in the
// GUI pkg): headless pipeline code calls this from worker/import threads; the
// GUI binary registers its loader-window writer via SetLoaderProgressHook().
// With no hook registered (every console/CLI shape) it is a cheap no-op.
typedef void (*LoaderProgressHook)(int done, int total, const Upp::String& text);
void SetLoaderProgressHook(LoaderProgressHook hook);
void LoaderProgress(int done, int total, const Upp::String& text);

namespace Overlook {
using namespace Upp;



inline String GetOverlookFile(String file) {
	String dir = AppendFileName(GetCurrentDirectory(), "tmp");
	RealizeDirectory(dir);
	return AppendFileName(dir, file);
}



class AgentGroup;
class Agent;

typedef const int ConstInt;



enum {
	PHASE_TRAINING,
	PHASE_REAL
};

class OnlineAverageWindow1 : Moveable<OnlineAverageWindow1> {
	Vector<double> win_a;
	double sum_a = 0.0;
	int period = 0, cursor = 0;
	int count = 0;
	
public:
	OnlineAverageWindow1() {}
	void SetPeriod(int i) {period = i; win_a.SetCount(i,0); cursor = 0;}
	void Add(double a) {
		double& da = win_a[cursor];
		sum_a -= da;
		da = a;
		sum_a += da;
		count++;
		cursor = (cursor + 1) % period;
	}
	double GetMean() const {return sum_a / min(count, period);}
	double GetSum() const {return sum_a;}
	int GetPeriod() const {return period;}
	void Serialize(Stream& s) {s % win_a % sum_a % period % cursor % count;}
	const Vector<double>& GetWindow() const {return win_a;}
};

class OnlineAverageWindow2 : Moveable<OnlineAverageWindow2> {
	Vector<double> win_a, win_b;
	double sum_a = 0.0, sum_b = 0.0;
	int period = 0, cursor = 0;
	
public:
	OnlineAverageWindow2() {}
	void SetPeriod(int i) {period = i; win_a.SetCount(i,0); win_b.SetCount(i,0);}
	void Add(double a, double b) {
		double& da = win_a[cursor];
		double& db = win_b[cursor];
		sum_a -= da;
		sum_b -= db;
		da = a;
		db = b;
		sum_a += da;
		sum_b += db;
		cursor = (cursor + 1) % period;
	}
	double GetMeanA() const {return sum_a / period;}
	double GetMeanB() const {return sum_b / period;}
	void Serialize(Stream& s) {s % win_a % win_b % sum_a % sum_b % period % cursor;}
};

struct OnlineAverage2 : Moveable<OnlineAverage2> {
	double mean_a, mean_b;
	int64 count;
	OnlineAverage2() : mean_a(0), mean_b(0), count(0) {}
	void Add(double a, double b) {
		if (count == 0) {
			mean_a = a;
			mean_b = b;
		} else {
			double delta_a = a - mean_a; mean_a += delta_a / count;
			double delta_b = b - mean_b; mean_b += delta_b / count;
		}
		count++;
	}
	void Serialize(Stream& s) {s % mean_a % mean_b % count;}
};

struct OnlineAverage1 : Moveable<OnlineAverage1> {
	double mean;
	int64 count;
	OnlineAverage1() : mean(0), count(0) {}
	void Clear() {mean = 0.0; count = 0;}
	void Add(double a) {
		if (count == 0) {
			mean = a;
		} else {
			double delta = a - mean;
			mean += delta / count;
		}
		count++;
	}
	double GetMean() const {return mean;}
	void Serialize(Stream& s) {s % mean % count;}
};

struct AveragePoint : Moveable<OnlineAverage1> {
	OnlineAverage1 x, y;
	int x_mean_int = 0, y_mean_int = 0;
	
	void Clear() {x.Clear(); y.Clear();}
	void Add(double x, double y) {this->x.Add(x); this->y.Add(y); x_mean_int = this->x.mean; y_mean_int = this->y.mean;}
	void Serialize(Stream& s) {s % x % y % x_mean_int % y_mean_int;}
};

inline double StandardNormalCDF(double x) {
	double sum = x;
	double value = x;
	for (int i = 1; i < 100; i++) {
		value = (value * x * x / (2 * i + 1));
		sum += value;
	}
	return 0.5 + (sum / sqrt(2*M_PI)) * pow(M_E, -1* x*x / 2);
}

inline double NormalCDF(double value, double mean, double deviation) {
	if (deviation == 0) {
		if (value < mean) return 0;
		else return 1;
	}
	double d = (value - mean) / deviation;
	d = StandardNormalCDF(d);
	if (!IsFin(d)) {
		if (value < mean) return 0;
		else return 1;
	}
	return d;
}

class OnlineVariance : Moveable<OnlineVariance> {
	
protected:

	// Vars
	int event_count;
	double mean, M2;
	
public:
	
	// Ctors
	OnlineVariance() : event_count(0), mean(0), M2(0) {}
	OnlineVariance(const OnlineVariance& src) {*this = src;}
	OnlineVariance& operator = (const OnlineVariance& src) {
		event_count			= src.event_count;
		mean				= src.mean;
		M2					= src.M2;
		return *this;
	}
	
	// Main funcs
	void Add(double value) {
		event_count++;
		double delta = value - mean;
        mean += delta/event_count;
        M2 += delta*(value - mean);
	}
	void Clear() {event_count = 0; mean = 0; M2 = 0;}
	void Serialize(Stream& s) {s % event_count % mean % M2;}
	
	// Get funcs
	int GetEventCount()		const {return event_count;}
	double GetSum()			const {return mean * event_count;}
	double GetMean()		const {return mean;}
	double GetVariance()	const {if (event_count < 2) return 0; else return M2 / (event_count - 1);}
	double GetDeviation()	const {return sqrt(GetVariance());}
	double GetCDF() const {
		if (!event_count) return 0;
		return NormalCDF(0, GetMean(), GetDeviation());
	}
	double GetCDF(double limit, bool rside) const {
		if (!event_count) return 0;
		if (rside == 1)
			return 1 - NormalCDF(limit, GetMean(), GetDeviation());
		else
			return     NormalCDF(limit, GetMean(), GetDeviation());
	}
	String ToString() const {
		return Format("events=%d mean-av=%f stddev=%f cdf=%f", event_count, GetMean(), GetDeviation(), GetCDF());
	}
	
};

class OnlineVarianceWindow : Moveable<OnlineVarianceWindow> {
	Vector<OnlineVariance> var;
	int cursor = 0;
	
public:
	OnlineVarianceWindow() {}
	
	void SetPeriod(int i) {var.SetCount(i);}
	
	void Add(double d) {
		var[cursor].Clear();
		for(int i = 0; i < var.GetCount(); i++)
			var[i].Add(d);
		cursor = (cursor + 1) % var.GetCount();
	}
	
	OnlineVariance& Get() {return var[cursor];}
	const OnlineVariance& Get() const {return var[cursor];}
	
	void Serialize(Stream& s) {s % var % cursor;}
};

class OnlineStdDevWindow : Moveable<OnlineStdDevWindow> {
	OnlineAverageWindow1 av;
	Vector<double> win_a;
	double sum_a = 0.0;
	int period = 0, cursor = 0;
	
public:
	OnlineStdDevWindow() {}
	void SetPeriod(int i) {period = i; win_a.SetCount(i,0); av.SetPeriod(i);}
	void Add(double a) {
		av.Add(a);
		a = a - av.GetMean();
		a = a * a;
		double& da = win_a[cursor];
		sum_a -= da;
		da = a;
		sum_a += da;
		cursor = (cursor + 1) % period;
	}
	double Get() const {return sqrt(sum_a / period);}
	double GetMean() const {return av.GetMean();}
	void Serialize(Stream& s) {s % av % win_a % sum_a % period % cursor;}
};

struct SimpleDistribution {
	VectorMap<double, int> values;
	int total = 0;
	
	void Add(double d) {values.GetAdd(d, 0)++; total++;}
	void Finish() {SortByKey(values, StdLess<double>());}
	double Limit(double factor) {
		int value_limit = factor * total;
		int sum = 0;
		for(int i = 0; i < values.GetCount(); i++) {
			int j = values[i];
			if (sum + j > value_limit) {
				return values.GetKey(i);
			}
			sum += j;
		}
		return values.TopKey();
	}
};

struct DerivZeroTrigger {
	int count;
	int16 I = 0;
	int16 read_pos0, read_pos1, read_pos2, write_pos;
	Vector<OnlineAverage1> av;
	
	DerivZeroTrigger() {Clear();}
	int GetPeriod() const {return I;}
	void SetPeriod(int i) {
		ASSERT(i > 0);
		I = i;
		Clear();
	}
	void Clear() {
		count = 0;
		read_pos2 = 3;
		read_pos1 = 2;
		read_pos0 = 1;
		write_pos = 0;
		av.SetCount(I+2);
		for(int i = 0; i < I+2; i++)
			av[i].Clear();
	}
	void Add(double d) {
		ASSERT(I > 0);
		write_pos = read_pos0;
		read_pos0 = read_pos1;
		read_pos1 = read_pos2;
		read_pos2 = (read_pos2 + 1) % (I+2);
		av[write_pos].Clear();
		for(int i = 0; i < I; i++)
			av[(read_pos2 + i) % (I+2)].Add(d);
		count++;
	}
	bool IsTriggered() const {
		if (count < I+2) return false;
		const OnlineAverage1& av0 = av[read_pos0];
		const OnlineAverage1& av1 = av[read_pos1];
		const OnlineAverage1& av2 = av[read_pos2];
		ASSERT(av0.count == av1.count);
		ASSERT(av0.count == av2.count);
		double diff0 = av0.mean - av1.mean;
		double diff1 = av1.mean - av2.mean;
		return diff0 * diff1 <= 0.0;
	}
	double GetChange() const {
		if (count < I+2) return 0.0;
		const OnlineAverage1& av1 = av[read_pos1];
		const OnlineAverage1& av2 = av[read_pos2];
		ASSERT(av1.count == av2.count);
		return av2.mean / av1.mean - 1.0;
	}
};

struct ValueBase {
	int count=0, visible=0, data_type=-1, min=-1, max=-1, factory=-1;
	const char* s0 = "";
	void* data = NULL;
	void* data2 = NULL;
	ValueBase() {}
	virtual ~ValueBase() {}
	enum {IN_, INOPT_, OUT_, LBL_, INT_, PERS_};
	void operator = (const ValueBase& vb) {
		count		= vb.count;
		visible		= vb.visible;
		data_type	= vb.data_type;
		min			= vb.min;
		max			= vb.max;
		factory		= vb.factory;
		s0			= vb.s0;
		data		= vb.data;
		data2		= vb.data2;
	}
};

struct ValueRegister {
	ValueRegister() {}
	
	virtual void IO(const ValueBase& base) = 0;
	virtual ValueRegister& operator % (const ValueBase& base) {IO(base); return *this;}
};

struct FactoryDeclaration : Moveable<FactoryDeclaration> {
	static const int max_args = 16;
	int args[max_args];
	int factory = -1;
	int arg_count = 0;
	
	FactoryDeclaration() {}
	FactoryDeclaration(const FactoryDeclaration& src) {*this = src;}
	FactoryDeclaration& Set(int i) {factory = i; return *this;}
	FactoryDeclaration& AddArg(int i) {ASSERT(arg_count >= 0 && arg_count < max_args); args[arg_count++] = i; return *this;}
	FactoryDeclaration& operator=(const FactoryDeclaration& src) {
		factory = src.factory;
		arg_count = src.arg_count;
		for(int i = 0; i < max_args; i++) args[i] = src.args[i];
		return *this;
	}
	
	unsigned GetHashValue() {
		CombineHash ch;
		ch << factory << 1;
		for(int i = 0; i < arg_count; i++)
			ch << args[i] << 1;
		return ch;
	}
	
	void Serialize(Stream& s) {
		if (s.IsLoading()) {
			s.Get(args, sizeof(int) * max_args);
		}
		else if (s.IsStoring()) {
			s.Put(args, sizeof(int) * max_args);
		}
		s % factory % arg_count;
	}
};

class ConfExc : public String {
public:
	ConfExc() {}
	ConfExc(const String& desc) : String(desc) {}
};

struct DataExc : public String {
	DataExc() {
		#ifdef flagDEBUG
		Panic("debug DataExc");
		#endif
	}
	
	DataExc(String msg) : String(msg) {
		#ifdef flagDEBUG
		Panic(msg);
		#endif
	}
};
#define ASSERTEXC(x) if (!(x)) throw ::Overlook::DataExc(#x);
#define ASSERTEXC_(x, msg) if (!(x)) throw ::Overlook::DataExc(msg);


struct UserExc : public Exc {
	UserExc() {}
	UserExc(String msg) : Exc(msg) {}
};
#define ASSERTUSER(x) if (!(x)) throw ::Overlook::UserExc(#x);
#define ASSERTUSER_(x, msg) if (!(x)) throw ::Overlook::UserExc(msg);



// Helper macros for indicator short names
#define SHORTNAME0(x) x
#define SHORTNAME1(x, a1) x "(" + DblStr(a1) + ")"
#define SHORTNAME2(x, a1, a2) x "(" + DblStr(a1) + "," + DblStr(a2) + ")"
#define SHORTNAME3(x, a1, a2, a3) x "(" + DblStr(a1) + "," + DblStr(a2) + "," + DblStr(a3) + ")"
#define SHORTNAME4(x, a1, a2, a3, a4) x "(" + DblStr(a1) + "," + DblStr(a2) + "," + DblStr(a3) + "," + DblStr(a4) + ")"
#define SHORTNAME5(x, a1, a2, a3, a4, a5) x "(" + DblStr(a1) + "," + DblStr(a2) + "," + DblStr(a3) + "," + DblStr(a4) + "," + DblStr(a5) + ")"
#define SHORTNAME6(x, a1, a2, a3, a4, a5, a6) x "(" + DblStr(a1) + "," + DblStr(a2) + "," + DblStr(a3) + "," + DblStr(a4) + "," + DblStr(a5) + "," + DblStr(a6) +  ")"
#define SHORTNAME7(x, a1, a2, a3, a4, a5, a6, a7) x "(" + DblStr(a1) + "," + DblStr(a2) + "," + DblStr(a3) + "," + DblStr(a4) + "," + DblStr(a5) + "," + DblStr(a6) + "," + DblStr(a7) + ")"
#define SHORTNAME8(x, a1, a2, a3, a4, a5, a6, a7, a8) x "(" + DblStr(a1) + "," + DblStr(a2) + "," + DblStr(a3) + "," + DblStr(a4) + "," + DblStr(a5) + "," + DblStr(a6) + "," + DblStr(a7) + "," + DblStr(a8) + ")"

typedef Vector<byte> CoreData;

class Core;
class ScriptCore;

struct BatchPartStatus : Moveable<BatchPartStatus> {
	BatchPartStatus() {slot = NULL; begin = Time(1970,1,1); end = begin; sym_id = -1; tf_id = -1; actual = 0; total = 1; complete = false; batch_slot = 0;}
	Core* slot;
	Time begin, end;
	int sym_id, tf_id, actual, total;
	byte batch_slot;
	bool complete;
	
	void Serialize(Stream& s) {
		s % begin % end % sym_id % tf_id % actual % total % batch_slot % complete;
	}
};

template <class T>
String HexVector(const Vector<T>& vec) {
	String s;
	int byts = sizeof(T);
	int chrs = sizeof(T) * 2;
	typedef const T ConstT;
	ConstT* o = vec.Begin();
	for(int i = 0; i < vec.GetCount(); i++) {
		T mask = 0xFF << ((byts-1) * 8);
		for(int j = 0; j < byts; j++) {
			byte b = (mask & *o) >> ((byts-1-j) * 8);
			int d0 = b >> 4;
			int d1 = b & 0xF;
			s.Cat( d0 < 10 ? '0' + d0 : 'A' + d0);
			s.Cat( d1 < 10 ? '0' + d1 : 'A' + d1);
			mask >>= 8;
		}
		o++;
	}
	return s;
}

inline Color Silver() {return Color(192, 192, 192);}
inline Color Wheat() {return Color(245, 222, 179);}
inline Color LightSeaGreen() {return Color(32, 178, 170);}
inline Color YellowGreen() {return Color(154, 205, 50);}
inline Color Lime() {return Color(0, 255, 0);}
inline Color DodgerBlue() {return Color(30, 144, 255);}
inline Color SaddleBrown() {return Color(139, 69, 19);}
inline Color Pink() {return Color(255, 192, 203);}
inline Color RainbowColor(double progress) {
    int div = (int)(progress * 6);
    int ascending = (int) (progress * 255);
    int descending = 255 - ascending;

    switch (div)
    {
        case 0:
            return Color(255, ascending, 0);
        case 1:
            return Color(descending, 255, 0);
        case 2:
            return Color(0, 255, ascending);
        case 3:
            return Color(0, descending, 255);
        case 4:
            return Color(ascending, 0, 255);
        default: // case 5:
            return Color(255, 0, descending);
    }
}

inline int IncreaseMonthTS(int ts) {
	Time t(1970,1,1);
	int64 epoch = t.Get();
	t += ts;
	int year = t.year;
	int month = t.month;
	month++;
	if (month == 13) {year++; month=1;}
	return (int)(Time(year,month,1).Get() - epoch);
}

class CoreIO;

typedef const double ConstDouble;


// Class for default visual settings for a single visible line of an indicator
//
// Runtime memory streaming (2026-12-21) + viewport windowing (same day, Seppo
// directive: "Graph should require only the data it needs, not the full
// timeline. Scroll in graph requires different part of data."). The value
// storage is lazy-resident at CHUNK granularity. A cache-backed buffer
// (cache_file set by CoreIO::Get at load time) lives in one of three modes:
//   ModeFull    -- value holds the ENTIRE logical row range [0, GetCount());
//                  legacy behavior, what Begin()/End()/Serialize expect.
//   ModeWindow  -- value is a dense SPAN over absolute rows
//                  [win_base, win_base + value.GetCount()) -- just what some
//                  consumer asked for (viewport paints ~100-300 candles, live
//                  tail appends). Indexed access outside the span pages in an
//                  aligned chunk on demand; scrolling moves the span.
//   ModeEvicted -- storage released; metadata (cached_rows/cache_file) survives.
// Residency transitions serialize through one process-wide spinlock (see
// CacheBudget.cpp); accounting is deferred until after the unlock. Full-history
// consumers (bulk persistence I/O via Begin/End, Serialize, indicator sweeps
// that dirty far-apart rows) PROMOTE to ModeFull -- degrading to pre-windowing
// behavior rather than breaking. Every GUI read path is element-wise through
// Get/GetUnsafe (consumer audit 2026-12-21), so no caller needed rewiring.
class Buffer : public Moveable<Buffer> {

public:
	enum ResidencyMode { ModeEvicted = 0, ModeFull = 1, ModeWindow = 2 };

	mutable Vector<double> value;   // FULL: whole timeline; WINDOW: dense span starting at win_base
	String label;
	Color clr;
	int style, line_style, line_width, chr, begin, shift, earliest_write;
	bool visible;

	// ---- cache context (set by CoreIO::Get; survives eviction) ----
	mutable String cache_file;    // absolute <output>-<buffer>-<subcore>.bin path; empty => not cache-backed
	mutable int cached_rows = -1; // logical row count (the truth while not ModeFull)
	mutable int mode = ModeFull;  // residency state; ModeFull keeps the legacy "loaded" meaning
	mutable int win_base = 0;     // absolute index of value[0] when ModeWindow
	mutable int evicted_at = 0;   // epoch secs of the last eviction -- anti-thrash cooldown input

	void EnsureLoaded() const;                   // promote to ModeFull (merges dirty span rows)
	void EnsureRange(int lo, int hi) const;      // make rows [lo..hi] resident (chunk page-in / span move)
	void SetCount(int i);                        // out-of-line: tail-extend/shrink windows, else promote
	void Add(double d);                          // out-of-line: tail append under window semantics
	void ResizeGeometry(int reserve, int count); // Core::Refresh re-size without clobbering history
	void ClearRuntime();                         // wipe content + metadata bookkeeping (ClearContent)
	void ReleaseForEviction();                   // free value storage, keep metadata (CacheBudget sweep)
	bool IsLoaded() const {return mode != ModeEvicted;}
	bool IsFull() const {return mode == ModeFull;}
	bool HasUnsavedWrites() const {return earliest_write != INT_MAX;}
	// Pointer to an absolute row INSIDE the resident span -- valid only directly
	// after an EnsureRange(lo,hi) covering abs (persistence bulk writes use it).
	const double* DataAt(int abs) const {return value.Begin() + (abs - win_base);}

public:
	Buffer() : clr(Black()), style(0), line_width(1), chr('^'), begin(0), shift(0), line_style(0), visible(true), earliest_write(INT_MAX) {}
	void Serialize(Stream& s) {EnsureLoaded(); s % value % label % clr % style % line_style % line_width % chr % begin % shift % visible;}
	// Reserve is a capacity hint only; skipping it while windowed changes nothing
	// observable (page-ins allocate as needed), and forcing residency for a hint
	// would defeat the whole mechanism.
	void Reserve(int n) {if (mode == ModeFull) value.Reserve(n);}

	int GetResetEarliestWrite() {int i = earliest_write; earliest_write = INT_MAX; return i;}
	// Metadata-first: reports the truth without triggering a load, so range
	// logic stays cheap even for evicted or windowed buffers.
	int GetCount() const {return mode == ModeFull ? (int)value.GetCount() : (cached_rows > 0 ? cached_rows : 0);}
	bool IsEmpty() const {return GetCount() == 0;}
	double GetUnsafe(int i) const {EnsureRange(i, i); return value[i - win_base];}
	double Top() const {int n = GetCount(); if (n <= 0) return 0.0; EnsureRange(n - 1, n - 1); return value[(n - 1) - win_base];}

	ConstDouble* Begin() const {EnsureLoaded(); return value.Begin();}
	ConstDouble* End()   const {EnsureLoaded(); return value.End();}
	double* Begin() {EnsureLoaded(); return value.Begin();}
	double* End()   {EnsureLoaded(); return value.End();}

	// Some utility functions for checking that indicator values are strictly L-R
	#ifdef flagDEBUG
	CoreIO* check_cio = NULL;
	void SafetyInspect(CoreIO* io) {check_cio = io;}
	double Get(int i) const;
	void Set(int i, double value);
	void Inc(int i, double value);
	#else
	// In FULL mode win_base == 0, so these reduce to the legacy forms exactly.
	double Get(int i) const {EnsureRange(i, i); return value[i - win_base];}
	void Set(int i, double value) {EnsureRange(i, i); this->value[i - win_base] = value; if (i < earliest_write) earliest_write = i;}
	// Inc dirty-marks like Set/Add: unmarked increments could be swept away
	// before Put persisted them (latent gap found in the 2026-12-21 write-path audit).
	void Inc(int i, double value) {EnsureRange(i, i); this->value[i - win_base] += value; if (i < earliest_write) earliest_write = i;}
	#endif


};


class CompatBuffer {
	const Buffer* b;
	int pos, shift;
	
public:
	CompatBuffer(const Buffer& b, int pos, int shift=0) {
		this->b = &b;
		this->pos = pos;
		this->shift = shift;
	}
	
	double operator[] (int i) const {int j = pos - i + shift; ASSERT(j <= pos); return b->Get(j);}
};


typedef const uint64 ConstU64;

class VectorBool : Moveable<VectorBool> {
	Vector<uint64> data;
	int count = 0;
	
public:
	VectorBool() {}
	VectorBool(const VectorBool& src) {*this = src;}
	void operator=(const VectorBool& src);
	
	int GetCount() const;
	int PopCount() const;
	VectorBool& SetCount(int i, bool b=false);
	VectorBool& Reserve(int i);
	VectorBool& Zero();
	VectorBool& One();
	VectorBool& SetInverse(const VectorBool& b);
	VectorBool& InverseAnd(const VectorBool& b);
	VectorBool& And(const VectorBool& b);
	VectorBool& Or(const VectorBool& b);
	double GetOverlapFactor(const VectorBool& b) const;
	int Hamming(const VectorBool& b) const;
	int PopCountAnd(const VectorBool& b) const;
	int PopCountNotAnd(const VectorBool& b) const;
	bool IsEqual(const VectorBool& b) const;
	bool IsEmpty() const {return count == 0;}
	
	bool Top() const {return Get(GetCount()-1);}
	bool Get(int64 i) const;
	void Set(int64 i, bool b);
	void LimitLeft(int i);
	void LimitRight(int i);
	bool operator[](int i) const {return Get(i);}
	
	ConstU64* Begin() const;
	ConstU64* End() const;
	uint64*   Begin();
	uint64*   End();
	
	void Serialize(Stream& s) {s % data % count;}
};

typedef const VectorBool	ConstVectorBool;
typedef const Buffer		ConstBuffer;

struct Output : Moveable<Output> {
	Output() {}
	Vector<Buffer> buffers;
	int phase = 0, type = 0, visible = 0;
};

struct LabelSignal : Moveable<LabelSignal> {
	VectorBool signal, enabled;
	void Serialize(Stream& s) {s % signal % enabled;}
	
	void And(const LabelSignal& src);
};

struct Label : Moveable<Label> {
	Label() {}
	Vector<LabelSignal> buffers;
	void Serialize(Stream& s) {s % buffers;}
};

typedef const LabelSignal ConstLabelSignal;
typedef const Label ConstLabel;

class Core;
class System;
class CoreItem;

// Runtime memory streaming budget manager (implementation: CacheBudget.cpp).
// Whitelist model: only cores explicitly Acquire-d by an owning component
// (a chart window today; batch scopes later) are tracked -- everything else
// stays invisible and is never evicted. Enforce() caps the event-maintained
// resident-bytes total at Config::mem_budget_mb by releasing the value storage
// of least-recently-released candidates. Buffer objects and their cache
// contexts survive eviction; first access reloads from the .bin file.
// Safety guards before any release: candidate must have zero acquiring refs,
// no job pass in flight (IsBusy), and no unsaved writes (earliest_write dirty
// guard protects live tick accumulation that has not reached StoreCache yet).
// Registry holds RAW Core* pointers on purpose: cores live in System::data for
// the program lifetime, and a raw-pointer registry keeps the static-destruction
// zone free of new destructors (see the 2026-12-21 shutdown-hang post-mortem).
class CacheBudget {
	Mutex lock;

	// Storage-v2 P6 (#30, §7): eviction-priority bands. Visible charts hold the
	// reserved top band (whitelist Acquire default); task-declared priorities
	// clamp into [kEvictTaskPrioMin..kEvictTaskPrioMax] so automation can never
	// reach the chart band. Higher number = harder to evict; equal priorities
	// fall back to LRU (oldest idle stamp first). Priority orders victims ONLY
	// AFTER the guard set (refs==0 / !IsBusy / dirty / cooldown) has filtered --
	// it never rescues a busy or dirty core.
	enum { kEvictChartPriority = 100, kEvictTaskPrioMin = 0, kEvictTaskPrioMax = 99 };

	struct Entry {
		Core* core = NULL;   // kept alive by System::data; never dereferenced once released away
		int refs = 0;        // acquiring components; > 0 => ineligible for eviction
		int64 last_seq = 0;  // monotonic stamp recorded when refs hit 0 (candidate ordering)
		int priority = kEvictChartPriority;  // P6 #30: eviction hardness; chart band by default
	};
	Vector<Entry> entries;
	int64 seq = 0;             // monotonic event counter (no wall-clock dependency)
	int64 resident_bytes = 0;  // event-maintained sum of materialized buffer bytes
	int64 reloads = 0, misses = 0, evictions = 0, freed_bytes = 0;
	int sweeps = 0;
	bool enabled = true;

	static void CollectBuffers(CoreIO& io, Vector<Buffer*>& out);
	static int64 CoreResidentBytes(Core& core);
	static bool CoreEvictable(Core& core);

public:
	// Pure band clamp for task-declared priorities (§7): confined to the task
	// band; the reserved chart priority is unreachable from declarations BY
	// CONSTRUCTION (harness-proven in -winpolicy goldens).
	static int ClampTaskPriority(int p) {
		return p < kEvictTaskPrioMin ? kEvictTaskPrioMin : (p > kEvictTaskPrioMax ? kEvictTaskPrioMax : p);
	}

	// Storage-v2 P6 (#30): pure victim-ordering policy -- no Core dereference,
	// harness-testable. out_order receives view indices in EVICT-FIRST order:
	// lowest priority first, ties broken oldest-stamp-first. Guard filtering
	// happens BEFORE ranking in both production (Enforce builds the candidate
	// list from refs==0 entries) and tests (candidate-list construction).
	struct EvictOrderView {
		int     priority;
		int64 last_seq;
	};
	static void RankEvictOrder(const Vector<EvictOrderView>& views, Array<int>& out_order);

	static CacheBudget& Get();

	void SetEnabled(bool on) {enabled = on;}
	bool IsEnabled() const {return enabled;}

	void Acquire(Core* core);               // whitelist default: reserved chart band
	void Acquire(Core* core, int priority); // P6 #30: task-scoped load stamps declared priority
	void Release(Core* core);  // decrement; hitting zero makes the core an LRU eviction candidate

	void Enforce();            // sweep between job passes; called from System::ProcessJobs

	// Event hooks (called from Buffer::EnsureLoaded / EnsureRange / ReleaseForEviction paths)
	// Windowing made residency deltas signed: a promotion replaces a smaller
	// span with the whole file (+), a vanished-file reset drops storage (-).
	void NoteReload(int64 bytes) {reloads++; resident_bytes += bytes;}
	void NoteResident(int64 delta) {resident_bytes += delta;}
	void NoteMiss() {misses++;}
	void NoteEvicted(int64 bytes) {evictions++; freed_bytes += bytes; resident_bytes -= bytes;}
};

class Source : Moveable<Source> {
	
public:
	Source() {}
	Source(CoreIO* c, Output* out, int s, int t) : core(c), output(out), sym(s), tf(t) {}
	Source(const Source& src) {*this = src;}
	void operator=(const Source& src) {
		core = src.core;
		output = src.output;
		sym = src.sym;
		tf = src.tf;
	}
	
	CoreIO* core = NULL;
	Output* output = NULL;
	int sym = -1, tf = -1;
};

class SourceDef : Moveable<SourceDef> {
	
public:
	SourceDef() {}
	SourceDef(CoreItem* ci, int out, int s, int t) : coreitem(ci), output(out), sym(s), tf(t) {}
	SourceDef(const Source& src) {*this = src;}
	void operator=(const SourceDef& src) {
		coreitem = src.coreitem;
		output = src.output;
		sym = src.sym;
		tf = src.tf;
	}
	
	CoreItem* coreitem = NULL;
	int output = -1, sym = -1, tf = -1;
};

typedef VectorMap<int, Source>		Input;
typedef VectorMap<int, SourceDef>	InputDef;
typedef Tuple2<int, int>			FactoryHash;

class CoreItem : Moveable<CoreItem>, public Pte<CoreItem> {
	
public:
	One<Core> core;
	int sym, tf, priority, factory, hash;
	Vector<VectorMap<int, SourceDef> > inputs;
	Vector<int> args;
	Vector<Vector<FactoryHash> > input_hashes;
	
public:
	typedef CoreItem CLASSNAME;
	CoreItem() {sym = -1; tf = -1; priority = INT_MAX; factory = -1; hash = -1;}
	~CoreItem() {}
	void operator=(const CoreItem& ci) {Panic("TODO");}
	void SetInput(int input_id, int sym_id, int tf_id, CoreItem& src, int output_id);
	
};

class ScriptCoreItem : Moveable<ScriptCoreItem>, public Pte<ScriptCoreItem> {
	
public:
	One<ScriptCore> core;
	int factory;
	
public:
	typedef CoreItem CLASSNAME;
	ScriptCoreItem() { factory = -1;}
	~ScriptCoreItem() {}
	
};











struct Downloader {
	HttpRequest http;
	int64       loaded, prev_loaded;
	String      url;
	FileOut     out;
	String      path;
	
	typedef Downloader CLASSNAME;
	
	
	Downloader()
	{
		prev_loaded = 0;
		http.UserAgent("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/58.0.3029.110 Safari/537.36");
		http.MaxContentSize(INT_MAX);
		http.WhenContent = THISBACK(Content);
		http.WhenWait = http.WhenDo = THISBACK(ShowProgress);
		http.WhenStart = THISBACK(Start);
	}
	
	void Start()
	{
		if(out.IsOpen()) {
			out.Close();
			DeleteFile(path);
		}
		loaded = 0;
	}
	
	void Perform()
	{
		http.New();
		http.Url(url).Execute();
		if(out.IsOpen())
			out.Close();
		if(!http.IsSuccess()) {
			DeleteFile(path);
			LOG("Download has failed.&\1" +
			            (http.IsError() ? http.GetErrorDesc()
			                            : AsString(http.GetStatusCode()) + ' ' + http.GetReasonPhrase()));
		}
	}
	
	void Content(const void *ptr, int size)
	{
		loaded += size;
		if(!out.IsOpen()) {
			RealizePath(path);
			out.Open(path);
		}
		out.Put(ptr, size);
	}
	
	void ShowProgress() {
		if (loaded > prev_loaded + 1000000) {
			LOG("Downloading " << (int)loaded << "/" << (int)http.GetContentLength());
			prev_loaded = loaded;
		}
	}

};

inline int GetUsedCpuCores() {
	static int cores;
	if (!cores) cores = CPU_Cores();
	
	return Upp::max(1, cores - 2); // Leave a little for the system
}

inline unsigned int root(unsigned int x) {
	unsigned int a, b;
	b     = x;
	a = x = 0x3f;
	x     = b / x;
	a = x = (x + a) >> 1;
	x     = b / x;
	a = x = (x + a) >> 1;
	x     = b / x;
	x     = (x + a) >> 1;
	return x;
}

inline int StrPut(TcpSocket& out, void* data, int count) {
	void* mem = MemoryAlloc(count);
	byte* buf = (byte*)data;
	byte* tmp = (byte*)mem;
	buf += count-1;
	for(int i = 0; i < count; i++) {
		*tmp = *buf;
		buf--; tmp++;
	}
	int res = out.Put(mem, count);
	MemoryFree(mem);
	return res;
}
inline int StrGet(TcpSocket& in, void* data, int count) {
	void* mem = MemoryAlloc(count);
	byte* buf = (byte*)data;
	byte* tmp = (byte*)mem;
	int res = in.Get(mem, count);
	buf += res-1;
	for(int i = 0; i < res; i++) {
		*buf = *tmp;
		buf--; tmp++;
	}
	MemoryFree(mem);
	return res;
}
inline int StrPut(Stream& out, void* data, int count) {
	void* mem = MemoryAlloc(count);
	byte* buf = (byte*)data;
	byte* tmp = (byte*)mem;
	buf += count-1;
	for(int i = 0; i < count; i++) {
		*tmp = *buf;
		buf--; tmp++;
	}
	out.Put(mem, count);
	MemoryFree(mem);
	return 0;
}
inline int StrGet(Stream& in, void* data, int count) {
	void* mem = MemoryAlloc(count);
	byte* buf = (byte*)data;
	byte* tmp = (byte*)mem;
	in.Get(mem, count);
	buf += count-1;
	for(int i = 0; i < count; i++) {
		*buf = *tmp;
		buf--; tmp++;
	}
	MemoryFree(mem);
	return 0;
}

inline Time TimeFromTimestamp(int64 seconds) {
	return Time(1970, 1, 1) + seconds;
}

inline int PopCount64(uint64 i) {
	#ifdef flagMSC
	#if CPU_64
	return __popcnt64(i);
	#elif CPU_32
	return __popcnt(i) + __popcnt(i >> 32);
	#endif
	#else
	return __builtin_popcountll(i);
	#endif
}


// Reduce complexity: e.g. for zigzag

struct ExtremumCache {
	Vector<double> max, min;
	double max_value = -DBL_MAX, min_value = DBL_MAX;
	int pos = -1, size = 0, max_left = 0, min_left = 0;
	
	ExtremumCache(int size=0) {
		SetSize(size);
	}
	
	void SetSize(int size) {
		this->size = size;
		max.SetCount(size, -DBL_MAX);
		min.SetCount(size, DBL_MAX);
	}
	
	void Serialize(Stream& s) {
		s % max % min % max_value % min_value % pos % size % max_left % min_left;
	}
	
	void Add(double low, double high) {
		pos++;
		int write_pos = pos % size;
		
		max_left--;
		max[write_pos] = high;
		if (max_left <= 0) {
			max_value = -DBL_MAX;
			for(int i = 0; i < size; i++) {
				double d = max[i];
				if (d > max_value) {
					if (i <= write_pos)	max_left = size - (write_pos - i);
					else				max_left = i - write_pos;
					max_value = d;
				}
			}
		}
		else if (high >= max_value) {
			max_left = size;
			max_value = high;
		}
		
		min_left--;
		min[write_pos] = low;
		if (min_left <= 0) {
			min_value = DBL_MAX;
			for(int i = 0; i < size; i++) {
				double d = min[i];
				if (d < min_value) {
					if (i <= write_pos)	min_left = size - (write_pos - i);
					else				min_left = i - write_pos;
					min_value = d;
				}
			}
		}
		else if (low <= min_value) {
			min_left = size;
			min_value = low;
		}
	}
	
	int GetHighest() {
		return pos - (size - max_left);
	}
	
	int GetLowest() {
		return pos - (size - min_left);
	}
};

void TestExtremumCache();


#ifdef flagGUI
struct ArrayCtrlPrinter {
	ArrayCtrl* list = NULL;
	int i = 0;

	ArrayCtrlPrinter(ArrayCtrl& list) : list(&list) {}

	template <class K, class T>
	void Add(K key, T value) {
		list->Set(i, 0, AsString(key));
		list->Set(i, 1, AsString(value));
		i++;
	}

	void Title(String key) {
		list->Set(i, 0, "");  list->Set(i, 1, ""); i++;
		list->Set(i, 0, key); list->Set(i, 1, ""); i++;
	}
};


// Many Ctrl classes don't have hook for right click context menu, which is added here.
// The situation is confusing...
// TODO: find a supported way
template <class T>
class CtrlCallbacks : public T {
	bool visible = false;
public:

    virtual void LeftDown(Point pt, dword v) {T::LeftDown(pt, v); WhenLeftDown(pt, v);}
    virtual void RightDown(Point pt, dword v) {T::RightDown(pt, v); WhenRightDown(pt, v);}
	virtual void Layout() {bool v = Ctrl::IsVisible(); if (v == true && visible == false) WhenVisible(); visible = v; T::Layout();}

    Callback2<Point, dword> WhenRightDown, WhenLeftDown;
    Callback WhenVisible;
};
#endif // flagGUI


typedef void (*ArgsFn)(int input, FactoryDeclaration& decl, const Vector<int>& args);


#ifdef flagGUI
void DrawVectorPoints(Draw& d, Size sz, const Vector<double>& pts);
void DrawVectorPolyline(Draw& d, Size sz, const Vector<double>& pts, Vector<Point>& cache, int max_count=0, double zero_line=0.0);
#endif // flagGUI



inline int HashSymTf(int sym, int tf) {return sym * 1000 + tf;}

#define LOCK(x) for(int i_l_ = 0; ([&]()->bool {if (!i_l_) x.Enter(); else x.Leave(); return false;})() || i_l_ < 1; i_l_++)
#define READLOCK(x) for(int i_l_ = 0; ([&]()->bool {if (!i_l_) x.EnterRead(); else x.LeaveRead(); return false;})() || i_l_ < 1; i_l_++)
#define WRITELOCK(x) for(int i_l_ = 0; ([&]()->bool {if (!i_l_) x.EnterWrite(); else x.LeaveWrite(); return false;})() || i_l_ < 1; i_l_++)
#define TRYLOCK(x) for(int i_l_ = 0; ([&]()->bool {if (!i_l_) {if (!x.TryEnter()) i_l_++;} else x.Leave(); return false;})() || i_l_ < 1; i_l_++)
void TestLockMacro();


#define INSPECT(x, msg) if (!(x)) {GetSystem().InspectionFailed(__FILE__, __LINE__, GetSymbol(), GetTf(), msg);}





struct ConstBufferSource {
	Vector<ConstBuffer*> bufs;
	int serial_depth = 0;
	bool serial_mode = false;
	
public:
	ConstBufferSource();
	
	void SetDepth(int i) {bufs.SetCount(i, NULL);}
	void SetSource(int i, ConstBuffer& buf) {ASSERT(&buf); bufs[i] = &buf;}
	void SetSerialDepth(int i) {serial_mode = true; serial_depth = i; bufs.SetCount(1, NULL);}
	int GetCount() const;
	int GetDepth() const;
	
	double Get(int pos, int depth) const;
	
};

class ConstBufferSourceIter {
	typedef const ConstBufferSource ConstConstBufferSource;
	ConstConstBufferSource* src;
	ConstInt* cursor_ptr = NULL;
public:
	ConstBufferSourceIter(const ConstBufferSource& src, ConstInt* cursor_ptr);
	
	double operator[](int i) const;
	
	const ConstBufferSource& GetSource() const {return *src;}
	int GetCursor() const {return *cursor_ptr;}
	
};


int log2_64 (uint64 value);


#ifdef flagGUI
struct JobProgressDislay : public Display {
	virtual void Paint(Draw& w, const Rect& r, const Value& q, Color ink, Color paper, dword style) const {
		w.DrawRect(r, paper);
		Rect g = r;
		g.top += 1;
		g.bottom -= 1;
		int perc = q;
		g.right -= g.Width() * (100 - perc) / 100;
		Color clr = Color(72, 213, 119);
		w.DrawRect(g, clr);
		Font fnt = SansSerif(g.Height()-1);
		String perc_str = ((perc >= 0 && perc <= 100) ? IntStr(perc) : String("0")) + "%";
		Size str_sz = GetTextSize(perc_str, fnt);
		Point pt = r.CenterPos(str_sz);
		w.DrawText(pt.x, pt.y, perc_str, fnt, Black());
		w.DrawText(pt.x+1, pt.y+1, perc_str, fnt, GrayColor(128+64));
	}
};
#endif // flagGUI


inline void ReleaseLog(String s) {LOG(s); FileAppend fout(GetOverlookFile("release.log")); fout << s; fout.PutEol(); LOG(s);}


template <class K, class V, class Sort=StdGreater<V> >
class SortedLimitedVectorMap {
	VectorMap<K, V> map;
	int max = 10;
	bool no_dup = false;
	Sort cmp;
	
public:
	SortedLimitedVectorMap() {}
	SortedLimitedVectorMap(const SortedLimitedVectorMap& s) {*this = s;}
	void operator=(const SortedLimitedVectorMap& s) {
		map <<= s.map;
		max = s.max;
	}
	
	void Clear() {map.Clear();}
	void SetMax(int i) {max = i;}
	void SetNoDuplicates(bool b=true) {no_dup = b;}
	
	void Add(const K& key, const V& value) {
		for(int i = 0; i < map.GetCount(); i++) {
			if (cmp(value, map[i])) {
				if (no_dup && i-1 >= 0) {
					// Require, that previous value is different
					if (!cmp(map[i-1], value)) {
						return;
					}
				}
				map.Insert(i, key, value);
				while (map.GetCount() > max) map.Remove(max);
				return;
			}
		}
		if (map.GetCount() < max)
			map.Add(key, value);
	}
	
	int GetCount() const {return map.GetCount();}
	K GetKey(int i) {return map.GetKey(i);}
	V& operator[](int i) {return map[i];}
	const V& operator[](int i) const {return map[i];}
	void Serialize(Stream& s) {s % map % max % no_dup;}
	
};





// ============================================================================
// G5a chart-object model v2 (design: repo tmp/27-g5-graph-objects-design.md,
// Seppo ruling 2026-12-25 "proceed with recommendations": shared ownership per
// symbol+tf, fibo-first tier 2, no .chr import). Replaces the dormant v1 stub
// (bar-index anchors, five types, two of which never painted). Anchors are
// TIME+PRICE pairs per MT4 semantics; the screen mapping is synthetic until
// the storage layer exposes real per-bar timestamps -- see ChartObjects.h for
// the conversion helpers and their provenance caveat. Colors are packed
// 0xRRGGBB ints (-1 = unset -> theme default) to match MQL's ARGB color ints
// and dodge Color-validity questions entirely.
//
// Container note: stays Array<>-resident (Chart::objects was already an Array;
// reference-stable, accepts these plain members). Do NOT move into Vector<>.
// ============================================================================
enum {
	OBJ_VLINE = 0,
	OBJ_HLINE = 1,
	OBJ_TREND = 2,          // v1 slots preserved numerically (courtesy compat)
	OBJ_RAY,                // anchor + direction, extended to the right edge
	OBJ_SEGMENT,            // bounded a0..a1
	OBJ_RECTANGLE,          // bounding box a0..a1 (+bg fill when set)
	OBJ_TRIANGLE,           // corners a0, a1, a2
	OBJ_ELLIPSE,            // bounding box from anchor extremes
	OBJ_TEXT,               // caption at a0 (no menu leaf captured in the model
	                        // -- reachable via the facade / future MQL only)
	OBJ_ARROW_UP,
	OBJ_ARROW_DOWN,
	OBJ_MARK_THUMBS_UP,
	OBJ_MARK_THUMBS_DOWN,
	OBJ_MARK_STOP,
	OBJ_MARK_CHECK,
	OBJ_PRICE_LABEL_LEFT,
	OBJ_PRICE_LABEL_RIGHT,
	// Tier 2 (derived families) start here in G5c. Derived geometry is computed
	// at paint time from the base anchors -- only the base anchors persist.
	OBJ_FIBO_RETRACE,      // MT4-standard retracement levels over an a0..a1 swing
	// G5c channels group (one value per Insert>Channels leaf -- the design's
	// shared OBJ_REGRESSION_CHANNEL split into its two menu modes because this
	// fork's ChartObject carries NO generic props bag (no Map<>), so mode must
	// be visible in the type itself for persistence + properties dialog):
	OBJ_FIBO_CHANNEL,          // Channels>Fibonacci: trend base + parallel copies
	                            // offset by the swing height (judgment; see tmp/27 6e)
	OBJ_REGRESSION_CHANNEL,    // Channels>Linear Regression: least-squares fit line
	                            // over the anchor span, guard-disciplined data reads
	OBJ_EQUIDISTANT_CHANNEL,   // Channels>Equidistant: midline a0..a1 + two parallels
	                            // offset by a2's deviation from the midline
	OBJ_STDDEV_CHANNEL,     // Channels>Standard Deviation: regression +/- 1 sigma
	                        // bands (single-band pair; level count is a judgment)
	// G5c Gann group -- pixel-space angle geometry (MT4-faithful: Gann angles
	// are chart-pixel constructs there too, not price/time derivatives):
	OBJ_GANN_LINE,          // 45-degree line through the pivot anchor
	OBJ_GANN_FAN,           // the 9 classic Gann slopes radiating from the pivot
	OBJ_GANN_GRID,          // H/V lattice + diagonals anchored at the pivot
	// G5c remaining Fibonacci leaves -- geometry interpretations below are
	// flagged judgments (design tmp/27 S7); none matches a captured MT4 spec:
	OBJ_FIBO_EXPANSION,     // three anchors: levels r*(a1-a0) projected from a2
	OBJ_FIBO_FAN,           // pivot + reference swing; ratio-scaled slope rays
	OBJ_FIBO_ARC,           // concentric quarter-arcs around the pivot anchor
	OBJ_TIME_ZONES          // recurring duration bands repeated from a1 forward
};
// Legacy aliases: v1 declared OBJ_ARROW_BUY/OBJ_ARROW_SELL; those slots never
// carried data (AddObject was never called pre-G5a), aliases kept so any
// hypothetical old constant still compiles.
enum { OBJ_ARROW_BUY = OBJ_ARROW_UP, OBJ_ARROW_SELL = OBJ_ARROW_DOWN };

struct ObjAnchor {
	int64 time = 0;         // epoch seconds (bar-open convention)
	double price = 0;
};

struct ChartObject {
	String name;            // unique per store; the facade/MQL lookup key
	int type = OBJ_VLINE;
	ObjAnchor a0, a1, a2;   // a2 unused by most types
	int clr = -1;           // packed 0xRRGGBB stroke/marks color; -1 = theme default
	int bg = -1;            // packed 0xRRGGBB fill; -1 = no fill
	int style = 0;          // 0 solid, 1 dot, 2 dash
	int width = 2;          // pen width px
	bool show = true;       // visibility toggle without deletion
	bool selectable = true; // MT4 per-object lock (selection UI lands in G5b)
	String text;            // captions: text objects, price labels, mark notes
};






class Common {
	
	
public:
	Common() {}
	
	virtual void Init() = 0;
	virtual void Start() = 0;
	virtual void Deinit() {};
	
};




#ifdef flagGUI
class CommonCtrl : public ParentCtrl {


public:
	CommonCtrl() {}

	virtual void Data() = 0;

};


typedef ::PushNotification::PushNotification Notification;
typedef ::PushNotification::NotificationQueue NotificationQueue;

inline Notification& GetNotification() {return Single<Notification>();}
inline NotificationQueue& GetNotificationQueue() {return Single<NotificationQueue>();}
#endif // flagGUI



#ifdef flagGUI
struct PercentDisplay : Display {
	virtual void Paint(Draw& w, const Rect& r, const Value& q,
		               Color ink, Color paper, dword style) const
	{
		w.DrawRect(r, paper);
		Size sz = r.GetSize();
		int v = q;
		int W = sz.cx * v / 100;
		w.DrawRect(r.left, r.top, W, r.GetHeight(), Blue());
	}
};


struct CalendarTimeDisplay : Display {
	virtual void Paint(Draw& w, const Rect& r, const Value& q,
		               Color ink, Color paper, dword style) const
	{
		Time t = q;
		String str = Format("%", t);
		w.DrawRect(r, paper);
		Point pt = r.TopLeft();
		Font fnt = StdFont();
		if (t >= GetUtcTime()) fnt.Bold();
		w.DrawText(pt.x, pt.y+1, str, fnt, ink);
	}
};


struct CalendarCurrencyDisplay : Display {
	virtual void Paint(Draw& w, const Rect& r, const Value& q,
		               Color ink, Color paper, dword style) const
	{
		String cur = q;
		if (cur == "GBP") paper = Color(240, 216, 255);
		else if (cur == "EUR") paper = Color(200, 202, 255);
		else if (cur == "USD") paper = Color(208, 255, 219);
		else if (cur == "JPY") paper = Color(255, 208, 205);
		else if (cur == "AUD") paper = Color(255, 255, 188);
		else if (cur == "CAD") paper = Color(255, 212, 187);
		else if (cur == "CHF") paper = Color(205, 188, 216);
		else if (cur == "NZD") paper = Color(205, 255, 255);
		w.DrawRect(r, paper);
		Point pt = r.TopLeft();
		Font fnt = StdFont();
		w.DrawText(pt.x, pt.y+1, cur, fnt, Black());
	}
};


struct CalendarImpactDisplay : Display {
	virtual void Paint(Draw& w, const Rect& r, const Value& q,
		               Color ink, Color paper, dword style) const
	{
		String imp = q;
		if (imp == "Low") paper = Color(132, 255, 94);
		else if (imp == "Medium") paper = Color(255, 255, 117);
		else if (imp == "High") paper = Color(255, 115, 102);
		w.DrawRect(r, paper);
		Point pt = r.TopLeft();
		Font fnt = StdFont();
		w.DrawText(pt.x, pt.y+1, imp, fnt, Black());
	}
};
#endif // flagGUI


inline double NormalizeDouble(double d, int digits) {
	int64 mul = 1;
	for(int i = 0; i < digits; i++)
		mul *= 10;
	int64 i = d * mul;
	return i / (double)mul;
}


void PlayAlarm(int i=0);



class ThreadSignal {
	bool running = false, stopped = true;
	
public:
	
	// Thread starter calls this before starting the thread
	void Start() {
		running = true;
		stopped = false;
	}
	
	// Thread starter calls this when thread must be stopped
	void Stop() {
		running = false;
		while (!stopped) Sleep(100);
	}
	
	// Thread calls this between iterations
	bool IsRunning() const {return running;}
	
	// Thread calls this at the end of the main function
	void SetStopped() {
		running = false;
		stopped = true;
	}
	
	
};


const VectorMap<String, int>& CommonSpreads();



inline Time SyncTime(int tf, Time t) {
	switch (tf) {
		case 0:
			t.second = 0;
			break;
		case 1:
			t.second = 0;
			t.minute -= t.minute % 5;
			break;
		case 2:
			t.second = 0;
			t.minute -= t.minute % 15;
			break;
		case 3:
			t.second = 0;
			t.minute -= t.minute % 30;
			break;
		case 4:
			t.second = 0;
			t.minute = 0;
			break;
		case 5:
			t.second = 0;
			t.minute = 0;
			t.hour -= t.hour % 4;
			break;
		case 6:
			t.second = 0;
			t.minute = 0;
			t.hour = 0;
			break;
		case 7:
			t.second = 0;
			t.minute = 0;
			t.hour = 0;
			while (DayOfWeek(t) != 0)
				t -= 24*60*60;
			break;
		case 8:
			break;
	}
	return t;
}
}

#endif
