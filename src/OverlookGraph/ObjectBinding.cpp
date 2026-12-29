#include "ObjectBinding.h"
#include "ChartObjects.h"
#include <OverlookCore/BatchEngine.h>   // ResolveSymTf -- the CLI's own name/id resolver

namespace Upp {

// Property key table: script-facing spelling -> facade Prop. Both the short
// names and MT4's ENUM_OBJECT_PROPERTY_* stems are accepted (see header for
// the folding rules); one table keeps every route in agreement.
struct PropKey { const char *key; Overlook::ChartObjects::Prop prop; };

static const PropKey kPropKeys[] = {
	{ "time1",      Overlook::ChartObjects::PROP_TIME1   },
	{ "price1",     Overlook::ChartObjects::PROP_PRICE1  },
	{ "time2",      Overlook::ChartObjects::PROP_TIME2   },
	{ "price2",     Overlook::ChartObjects::PROP_PRICE2  },
	{ "time3",      Overlook::ChartObjects::PROP_TIME3   },
	{ "price3",     Overlook::ChartObjects::PROP_PRICE3  },
	{ "color",      Overlook::ChartObjects::PROP_COLOR      },   // OBJPROP_COLOR
	{ "colorbg",    Overlook::ChartObjects::PROP_COLOR_BG } ,    // fill (no exact MQL twin; MT4-adjacent)
	{ "style",      Overlook::ChartObjects::PROP_STYLE      },   // OBJPROP_STYLE
	{ "width",      Overlook::ChartObjects::PROP_WIDTH      },   // OBJPROP_WIDTH
	{ "text",       Overlook::ChartObjects::PROP_TEXT       },   // OBJPROP_TEXT
	{ "name",       Overlook::ChartObjects::PROP_NAME       },   // rename target key
	{ "type",       Overlook::ChartObjects::PROP_TYPE       },   // OBJPROP_TYPE
	{ "show",       Overlook::ChartObjects::PROP_SHOW       },
	{ "selectable", Overlook::ChartObjects::PROP_SELECTABLE },
};

// Case-fold helper per the verified UTF-8-safe rule: String -> WString ->
// free ToLower() (Core/CharSet.h) -> back. Per-byte loops would corrupt
// multibyte sequences.
static String LowerStr(const String& s) {
	return ToLower(s.ToWString()).ToString();
}

// Strict numeric operand parser: whole-string doubles only (trailing junk or
// garbage rejected), because silently accepting "12abc" as 12 would let
// scripts believe a property stuck when it did not. Uses ScanDouble's
// endptr -- this fork has Atof(const char*) WITHOUT any fail-flag overload.
static double OpDouble(const String& s, bool& ok) {
	ok = false;
	const char *p = s;
	const char *end = NULL;
	double d = ScanDouble(p, &end);
	if (end && *end == 0 && !s.IsEmpty())
		ok = true;
	return d;
}

// Normalize a property operand: lowercase, drop the OBJPROP_ prefix, and
// strip remaining underscores -- so "OBJPROP_COLOR_BG", "color_bg" and
// "colorbg" all fold onto ONE table entry. (Underscore folding lives HERE,
// not as extra table rows: appending alias rows would shift the numeric
// prop indices that older scripts may already use -- extend-stable rule.)
static String PropNormalize(const String& s) {
	String r = LowerStr(s);
	if (r.StartsWith("objprop_"))
		r = r.Mid(8);
	String out;
	for (int i = 0; i < r.GetCount(); i++)
		if (r[i] != '_')          // fork String operator[] yields an int byte value
			out << (char)r[i];    // stream-append: no operator+= / int-ctor on this fork
	return out;
}

static bool PropLookup(const String& raw, Overlook::ChartObjects::Prop& out) {
	// Numeric route first: the enum index is stable within a build and older
	// external scripts may already use it.
	int n;
	if (Overlook::DiagIsInt(raw, n)) {
		if (n < 0 || n >= (int)(sizeof(kPropKeys) / sizeof(kPropKeys[0])))
			return false;
		out = kPropKeys[n].prop;
		return true;
	}
	String key = PropNormalize(raw);
	for (int i = 0; i < (int)(sizeof(kPropKeys) / sizeof(kPropKeys[0])); i++)
		if (key == kPropKeys[i].key) {
			out = kPropKeys[i].prop;
			return true;
		}
	return false;
}

// The time/price class follows SetDouble on the facade (int64 epochs survive
// to 2^53 through the double route); everything non-text goes integer.
static bool IsDoubleRoute(Overlook::ChartObjects::Prop p) {
	switch (p) {
	case Overlook::ChartObjects::PROP_TIME1: case Overlook::ChartObjects::PROP_PRICE1:
	case Overlook::ChartObjects::PROP_TIME2: case Overlook::ChartObjects::PROP_PRICE2:
	case Overlook::ChartObjects::PROP_TIME3: case Overlook::ChartObjects::PROP_PRICE3:
		return true;
	default: return false;
	}
}

bool ObjScriptRun(const Vector<String>& op, Vector<String>& result) {
	if (!op.GetCount())
		return false;
	String cmd = LowerStr(op[0]);

	// ---- help (self-describing; no operands needed) --------------------------
	if (cmd == "help") {
		result.Add(ObjScriptOps());
		return true;
	}

	// Every object-scoped op starts with SYM TF ... after the command word.
	if (op.GetCount() < 3)
		return false;
	int sym = -1, tf = -1;
	if (!Overlook::ResolveSymTf(op[1], op[2], sym, tf))
		return false;

	if (cmd == "total") {
		if (op.GetCount() != 3) return false;
		result.Add(AsString(Overlook::ChartObjects::Total(sym, tf)));
		return true;
	}
	if (cmd == "deleteall") {
		if (op.GetCount() != 3) return false;
		result.Add(AsString(Overlook::ChartObjects::DeleteAll(sym, tf)));
		return true;
	}
	if (op.GetCount() < 4)
		return false;
	// Bind AFTER the count gate: 3-token ops (total/deleteall) must not touch
	// op[3] -- release MSVC tolerated the OOB read silently, debug U++ asserts
	// (task 044 native bring-up finding).
	const String& name = op[3];

	if (cmd == "name") {
		if (op.GetCount() != 4) return false;
		int idx;
		if (!Overlook::DiagIsInt(name, idx)) return false;
		result.Add(Overlook::ChartObjects::GetName(sym, tf, idx));
		return true;
	}
	if (cmd == "create") {
		// create SYM TF NAME TYPE [T1 P1 [T2 P2]]
		if (op.GetCount() < 5 || op.GetCount() > 9) return false;
		int type;
		if (!Overlook::DiagIsInt(op[4], type)) return false;
		int64 t1 = 0, t2 = 0; double p1 = 0, p2 = 0;
		bool okn;
		if (op.GetCount() > 5) {
			// Anchors are mandatory-pair operands once present: T1 without P1
			// (or T2 without P2) is a malformed script, refuse rather than
			// guess the missing half.
			if (op.GetCount() == 6 || op.GetCount() == 7) return false;
			t1 = (int64)OpDouble(op[5], okn);
			p1 = OpDouble(op[6], okn);
			if (!okn) return false;
			if (op.GetCount() > 7) {
				t2 = (int64)OpDouble(op[7], okn);
				p2 = OpDouble(op[8], okn);
				if (!okn) return false;
			}
		}
		int idx = Overlook::ChartObjects::Create(sym, tf, name, type, t1, p1, t2, p2);
		if (idx < 0) return false;
		result.Add(AsString(idx));
		return true;
	}
	if (cmd == "delete") {
		if (op.GetCount() != 4) return false;
		if (!Overlook::ChartObjects::Delete(sym, tf, name)) return false;
		result.Add("OK");
		return true;
	}
	if (cmd == "set") {
		// set SYM TF NAME PROP VALUE  (six vector elements incl. the op word)
		if (op.GetCount() != 6) return false;
		// Layout reminder: [0]=op [1]=SYM [2]=TF [3]=NAME [4]=PROP [5]=VALUE.
		Overlook::ChartObjects::Prop prop;
		if (!PropLookup(op[4], prop)) return false;
		bool ok, okn;
		if (prop == Overlook::ChartObjects::PROP_TEXT || prop == Overlook::ChartObjects::PROP_NAME) {
			ok = Overlook::ChartObjects::SetString(sym, tf, name, prop, op[5]);
		}
		else if (IsDoubleRoute(prop)) {
			double d = OpDouble(op[5], okn);
			ok = okn && Overlook::ChartObjects::SetDouble(sym, tf, name, prop, d);
		}
		else {
			double d = OpDouble(op[5], okn);
			ok = okn && Overlook::ChartObjects::SetInteger(sym, tf, name, prop, (int)d);
		}
		if (!ok) return false;
		result.Add("OK");
		return true;
	}
	if (cmd == "get") {
		// get SYM TF NAME PROP -- [4] is the prop key ([3] is the name).
		if (op.GetCount() != 5) return false;
		Overlook::ChartObjects::Prop prop;
		if (!PropLookup(op[4], prop)) return false;
		String out;
		if (!Overlook::ChartObjects::GetString(sym, tf, name, prop, out))
			return false;
		result.Add(out);
		return true;
	}
	return false;   // unknown operation name
}

String ObjScriptOps() {
	String s;
	s << "ops: create delete deleteall total name set get help\n";
	s << "props: time1 price1 time2 price2 time3 price3 color colorbg style width text name type show selectable\n";
	s << "(property keys also accept OBJPROP_-prefixed MT4 spellings, case-folded)\n";
	return s;
}

}