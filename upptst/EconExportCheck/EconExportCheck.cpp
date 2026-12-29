// Black-box checks of the calexport verb: build a Calendar.bin store through
// CalendarCommon's own serialization, run ExecuteVerb("calexport ..."), and
// assert the JSONL bridge file matches the sink-side contract that
// SuperIntelligence SweAgent EconFeedTool consumes (one object per line:
// ts/kind/title/currency/impact/forecast/previous/actual/source).
// Unity-build rule honored: every file-scope name is EF_-prefixed.

#include <Core/Core.h>
#include <OverlookCore/Common.h>      // opens namespace Overlook + using namespace Upp
#include <OverlookCore/BatchEngine.h>
#include <OverlookCore/Calendar.h>

using namespace Upp;
using namespace Overlook;

static int g_pass = 0, g_fail = 0;

static void EF_Check(bool cond, const char* name) {
	if (cond) { g_pass++; printf("PASS %s\n", name); }
	else      { g_fail++; printf("FAIL %s\n", name); }
	fflush(stdout);
}

static bool EF_Has(const String& hay, const String& needle) {
	return hay.Find(needle) >= 0;
}

static String EF_TmpDir() {
	String d = AppendFileName("/tmp", "econ-export-check-tmp");
	RealizeDirectory(d);
	return d;
}

// Build a store with four events spanning impacts and one future row.
static String EF_MakeStore(const String& dir) {
	CalendarCommon cal;
	auto mk = [](const char* title, const char* cur, int impact,
	             Time t, const char* fc, const char* prev, const char* act) {
		CalEvent e;
		e.timestamp = t; e.title = title; e.currency = cur; e.impact = impact;
		e.forecast = fc; e.previous = prev; e.actual = act;
		return e;
	};
	CalEvent a = mk("BoE rate decision", "GBP", 3, Time(2026, 12, 17, 13, 0), "0.25%", "4.25%", "0.25%");
	CalEvent b = mk("ECB rate decision", "EUR", 3, Time(2026, 12, 18, 9, 30), "4.00%", "4.00%", "");
	CalEvent c = mk("US CPI y/y", "USD", 2, Time(2026, 12, 19, 13, 30), "2.7%", "2.6%", "");
	CalEvent d = mk("低impact jobless claims \"quoted\"", "USD", 1, Time(2026, 12, 20, 13, 30), "", "0.2%", "");
	cal.SetEvent(a); cal.SetEvent(b); cal.SetEvent(c); cal.SetEvent(d);
	String bin = AppendFileName(dir, "Calendar.bin");
	StoreToFile(cal, bin);
	return bin;
}

static int EF_RunCalexport(const Vector<String>& args) {
	Vector<String> tokens;
	tokens.Add("calexport");
	for (int i = 0; i < args.GetCount(); i++)
		tokens.Add(args[i]);
	return ExecuteVerb(tokens, 0, 0, 0, "");
}

int main() {
	String dir = EF_TmpDir();
	String bin = EF_MakeStore(dir);
	EF_Check(FileExists(bin), "E1 store-file-written");

	String out = AppendFileName(dir, "feed.jsonl");
	Vector<String> args;
	args.Add("--in"); args.Add(dir);
	args.Add("--out"); args.Add(out);
	args.Add("--source"); args.Add("check-src");
	EF_Check(EF_RunCalexport(args) == 0, "E2 verb-exit-zero");
	EF_Check(FileExists(out), "E3 output-written");

	String txt = LoadFile(out);
	EF_Check(EF_Has(txt, "# calexport") && EF_Has(txt, "source=check-src"), "E4 header-comments");
	EF_Check(EF_Has(txt, "\"kind\":\"calendar\"") && EF_Has(txt, "\"source\":\"check-src\""),
	          "E5 contract-fields-present");
	EF_Check(EF_Has(txt, "BoE rate decision") && EF_Has(txt, "\"currency\":\"GBP\"")
	          && EF_Has(txt, "\"impact\":3")
	          && EF_Has(txt, "\"forecast\":\"0.25%\"") && EF_Has(txt, "\"previous\":\"4.25%\"")
	          && EF_Has(txt, "\"actual\":\"0.25%\""),
	          "E6 value-fields-round-trip");
	EF_Check(EF_Has(txt, "\\\"quoted\\\""), "E7 json-escaping");

	// ordering: BoE (12-17) must precede ECB (12-18) which precedes US CPI (12-19)
	int ia = txt.Find("BoE rate decision"), ib = txt.Find("ECB rate decision"), ic = txt.Find("US CPI y/y");
	EF_Check(ia >= 0 && ia < ib && ib < ic, "E8 ts-ascending-order");

	// round-trip each data line through ParseJSON like the sink loader does
	int lines_ok = 0, data_lines = 0;
	for (int pos = 0; ; ) {
		int nl = txt.Find('\n', pos);
		String line = nl < 0 ? txt.Mid(pos) : txt.Mid(pos, nl - pos);
		bool last = (nl < 0);
		if (!line.IsEmpty() && line[0] != '#') {
			data_lines++;
			Value v = ParseJSON(line);
			if (IsValueMap(v)) {
				ValueMap m(v);
				Value ts = m["ts"];
				if ((ts.Is<double>() || ts.Is<int>()) && (int)ts > 0
				    && AsString(m["title"]) != "" )
					lines_ok++;
			}
		}
		if (last)
			break;
		pos = nl + 1;
	}
	EF_Check(data_lines == 4 && lines_ok == 4, "E9 all-lines-parseable-with-positive-ts");

	// min-impact filter: only impact>=2 rows survive (BoE, ECB, US CPI)
	String out2 = AppendFileName(dir, "feed-hi.jsonl");
	Vector<String> args2;
	args2.Add("--in"); args2.Add(dir);
	args2.Add("--out"); args2.Add(out2);
	args2.Add("--min-impact"); args2.Add("2");
	EF_Check(EF_RunCalexport(args2) == 0, "E10 min-impact-run-zero");
	String txt2 = LoadFile(out2);
	EF_Check(EF_Has(txt2, "BoE rate decision") && EF_Has(txt2, "US CPI y/y")
	          && !EF_Has(txt2, "jobless claims"), "E11 min-impact-filtering");

	// missing store -> loud failure, no silent empty feed
	String empty_dir = AppendFileName("/tmp", "econ-export-check-empty-missing");
	RealizeDirectory(empty_dir);
	String out3 = AppendFileName(dir, "never.jsonl");
	Vector<String> args3;
	args3.Add("--in"); args3.Add(empty_dir);
	args3.Add("--out"); args3.Add(out3);
	EF_Check(EF_RunCalexport(args3) == 1 && !FileExists(out3), "E12 missing-store-fails-loud");

	printf("\n%d/%d checks passed\n", g_pass, g_pass + g_fail);
	return g_fail == 0 ? 0 : 1;
}