// OverlookCli -- standalone console binary over the SAME data-path code as the
// GUI app. No CtrlLib, no Draw: links OverlookCore (+ BatchEngine) and Core/Ext
// only, entry via CONSOLE_APP_MAIN (Core/App.h).
//
// Shapes:
//   OverlookCli [options] VERB OPERANDS...     one-shot verb
//   OverlookCli -i                             interactive REPL (ReplSession)
//
// Options (parsed with Core/Ext CommandLineArguments; options must PRECEDE the
// verb -- once the first bare operand appears every later token is verbatim):
//   --from EPOCH   start bound for dump (epoch seconds)
//   --to EPOCH     end bound for dump
//   --last N       keep only the newest N matching rows (dump)
//   --cols LIST    column selection for dump, e.g. t,o,h,l,c,v
//   -i             interactive REPL mode instead of one-shot
//   --help         print usage
//
// Verbs: dump/stats/cap price-data verbs PLUS every legacy headless mode name
// (venues, hstinfo, codecbench, l1bench, v2rt, v2audit, l1wire, subm1bench,
// s1rec, s1derive, winpolicy, scratchbench, indcache, orderroute, viewbound,
// mergereceipt) -- all routed through Overlook::ExecuteVerb so this binary and
// the GUI drive one identical engine (src/OverlookCore/BatchEngine.cpp).

#include <Core/Core.h>     // pulls App.h (CONSOLE_APP_MAIN) in the right context
#include <Core/Ext/CmdArgs.h>
#include <Core/Ext/Repl.h>

#include <OverlookCore/Common.h>      // GetOverlookFile / ini plumbing
#include <OverlookCore/BatchEngine.h> // shared engine: ExecuteVerb + teardown API

using namespace Upp;
using namespace Overlook;

static void CliPrintUsage() {
	Cout() << "usage: OverlookCli [--from EPOCH] [--to EPOCH] [--last N]\n"
	          "                   [--cols t,o,h,l,c,v] [-i] VERB OPERANDS...\n"
	      << "\n"
	      << "verbs:  dump SYM TF        print OHLCV rows (filters above apply)\n"
	      << "        stats SYM TF       occupancy/shape census\n"
	      << "        names              broker symbol table (id<TAB>name)\n"
	      << "        cap [file] [SYM]   pretty-print raw askbid.bin quotes\n"
	      << "        calexport [--in DIR] [--out FILE] [--source STR] [--min-impact N]\n"
	      << "                        export Calendar.bin -> econ-feed JSONL bridge file\n"
	      << "        venues | hstinfo [dir] | codecbench | l1bench | v2rt |\n"
	      << "        v2audit | l1wire | subm1bench | s1rec | s1derive |\n"
	      << "        winpolicy | scratchbench | indcache | orderroute |\n"
	      << "        viewbound | mergereceipt   (legacy headless modes)\n"
	      << "\n"
	      << "        -i                 interactive REPL; type '/help' inside\n";
}

// Robust epoch parser (MSVC long is 32-bit here -- never route epochs through
// ScanInt/long). Returns false on garbage.
static bool CliToI64(const String& s, int64& out) {
	if (s.IsEmpty())
		return false;
	const char* p = s;
	char* end = 0;
#ifdef PLATFORM_WIN32
	long long v = _strtoi64(p, &end, 10);
#else
	long long v = strtoll(p, &end, 10);   // task 044: POSIX equivalent
#endif
	if (!end || *end != 0)
		return false;
	out = v;
	return true;
}

// Shared operand handling for both REPL entry paths: strip inline filter
// flags (--from/--to/--last/--cols=LIST) anywhere in the line, keep the rest
// as verb tokens, run ExecuteVerb.
// const-ref param (task 044): the body only iterates -- MSVC's legacy permissive
// mode used to accept the temporary from CliSplitWords, clang refuses.
static void CliRunLineTokens(const Vector<String>& toks_in) {
	int64 from_t = 0, to_t = 0;
	int   last_n = 0;
	String cols;
	Vector<String> clean;
	for (int k = 0; k < toks_in.GetCount(); k++) {
		const String& t = toks_in[k];
		if (t == "--from" && k + 1 < toks_in.GetCount()) { CliToI64(toks_in[++k], from_t); continue; }
		if (t == "--to"   && k + 1 < toks_in.GetCount()) { CliToI64(toks_in[++k], to_t);   continue; }
		if (t == "--last" && k + 1 < toks_in.GetCount()) { last_n = ScanInt(toks_in[++k]); continue; }
		if (t.StartsWith("--cols="))                    { cols = t.Mid(7);                continue; }
		clean.Add(t);
	}
	if (clean.IsEmpty()) {
		Cerr() << "missing verb operands\n";
		return;
	}
	ExecuteVerb(clean, from_t, to_t, last_n, cols);
}

static Vector<String> CliSplitWords(const String& line) {
	Vector<String> raw = Split(TrimBoth(line), ' ');   // fork: free-function form
	Vector<String> out;
	for (int i = 0; i < raw.GetCount(); i++)
		if (!raw[i].IsEmpty())
			out.Add(raw[i]);
	return out;
}

// Fork Vector<> lost Insert()/AddAll() -- prepend helper builds a fresh vector.
static void CliPrepend(Vector<String>& dst, const String& head) {
	Vector<String> out;
	out.Add(head);
	for (int i = 0; i < dst.GetCount(); i++)
		out.Add(dst[i]);
	dst.Clear();
	for (int i = 0; i < out.GetCount(); i++)
		dst.Add(out[i]);
}

static int CliRunRepl() {
	ReplSession repl;
	repl.Prompt("overlook> ");
	repl.MultilinePrompt("...> ");

	String hist_path = GetOverlookFile("tmp/cli-history.txt");
	repl.LoadHistory(hist_path);

	// One slash command per engine verb: the callback receives the ARGS ONLY
	// (ReplSession strips "/name"), so re-prepend the verb word and hand the
	// whole thing to the shared dispatcher. Inline filters work too:
	//   /dump EURUSD M1 --last 20 --cols=t,o,h,l,c
	struct VerbReg { const char* name; const char* help; };
	static const VerbReg kVerbs[] = {
		{ "dump",         "dump SYM TF [--last N] [--cols=t,o,h,l,c,v]" },
		{ "stats",        "stats SYM TF -- occupancy/shape census" },
		{ "names",        "names -- broker symbol table id<TAB>name" },
		{ "cap",          "cap [file] [SYMBOL] -- raw askbid.bin quotes" },
		{ "calexport",    "export Calendar.bin -> econ-feed JSONL [--in DIR] [--out FILE]" },
		{ "venues",       "headless venue scan" },
		{ "hstinfo",      "[dir] MT4 .hst inventory" },
		{ "codecbench",   "codec A/B benchmark" },
		{ "l1bench",      "L1 window-cache verification" },
		{ "v2rt",         "compressed-cache round-trip" },
		{ "v2audit",      "corecache census probe" },
		{ "l1wire",       "L1 wiring harness" },
		{ "subm1bench",   "class-B store verification" },
		{ "s1rec",        "S1 recorder fold/persist" },
		{ "s1derive",     "derived-granularity verification" },
		{ "winpolicy",    "eviction-ordering goldens" },
		{ "scratchbench", "disk scratch store verification" },
		{ "indcache",     "indicator-validity semantics" },
		{ "orderroute",   "order-routing policy goldens" },
		{ "viewbound",    "rendering-boundary goldens" },
		{ "mergereceipt", "merge receipt builder goldens" },
		{ "merge",        "merge [dir] [--sym id] [--offset secs] -- overlay server .hst history onto caches" },
	};
	for (int i = 0; i < sizeof(kVerbs) / sizeof(kVerbs[0]); i++) {   // no ArrayCount in this fork
		String name(kVerbs[i].name);
		String desc(kVerbs[i].help);
		repl.AddSlashCommand(name, desc, [=](const String& args_line) {
			Vector<String> toks = CliSplitWords(args_line);
			CliPrepend(toks, name);   // slash name is the verb again
			CliRunLineTokens(toks);
		});
	}

	// Bare input lines: same path minus the slash prefix; exit/quit stop.
	repl.WhenCommand = [&](const String& line) {   // fork Event uses plain '=' assign
		String t = TrimBoth(line);
		if (t.IsEmpty())
			return;
		if (t[0] == '/')
			return;   // slash lines were consumed by ProcessSlashCommand
		if (ToLower(t) == "exit" || ToLower(t) == "quit") {
			repl.Stop();
			return;
		}
		CliRunLineTokens(CliSplitWords(t));
	};

	repl.Run();
	repl.SaveHistory(hist_path);
	return 0;
}

CONSOLE_APP_MAIN {
	SetIniFile(GetOverlookFile("overlook.ini"));

	const Vector<String>& argv = CommandLine();   // fork: Vector copy ctor is deleted -- bind by ref

	CommandLineArguments cla;
	cla.AddArg("from",        'f', "start epoch bound for dump", true, "EPOCH");
	cla.AddArg("to",          't', "end epoch bound for dump",   true, "EPOCH");
	cla.AddArg("last",        'n', "keep newest N rows (dump)",  true, "N");
	cla.AddArg("cols",        'c', "dump columns t,o,h,l,c,v",   true, "LIST");
	cla.AddArg("interactive", 'i', "interactive REPL",           false);
	cla.AddArg("help",        'h', "print this usage",           false);
	cla.SetDescription("Overlook console client -- one engine with the GUI app.");

	// One positional slot (the VERB) + SetStopOnPositional: Parse() halts at
	// the first bare token so GetRest() keeps operand lists verbatim -- legacy
	// modes like "s1rec replay <file>" carry arbitrary trailing operands that
	// must NOT be option-parsed. Without any positional declared Parse() would
	// swallow every bare token instead and GetRest() would come back empty.
	// Default matters: this fork's Parse() returns FALSE when a positional is
	// missing and its default IsVoid() -- which would reject option-only
	// invocations like "-i" before we ever see them. A non-void empty default
	// lets flag-only runs through; the empty-verb guard below prints usage.
	cla.AddPositional("VERB OPERANDS...", "", UNKNOWN_V, Value(String()));
	cla.SetStopOnPositional(true);

	// Normalize legacy dashed spellings ("-venues", "-diag" ...) that CmdArgs
	// would reject as unknown options: strip the leading '-' ONLY on tokens
	// that are not registered options, turning them into bare verbs/operands.
	// ExecuteVerb strips a leading '-' again anyway, so both spellings work.
	Vector<String> norm;
	// NOTE: this fork's CommandLine() EXCLUDES the exe name -- iterate from 0.
	for (int i = 0; i < argv.GetCount(); i++) {
		String t = argv[i];
		if (t.GetCount() > 1 && t[0] == '-') {
			if (t[1] == '-') {
				// This fork's Parse() has no "--name=value" form: split it so
				// valued options still work with '=' spelling.
				int eq = t.Find('=');
				if (eq > 2) {
					norm.Add(t.Mid(0, eq));
					norm.Add(t.Mid(eq + 1));
					continue;
				}
			}
			bool registered = false;
			if (t[1] == '-') {
				String name = t.Mid(2);
				static const char* kKnown[] = { "from","to","last","cols","interactive","help" };
				for (int k = 0; k < sizeof(kKnown) / sizeof(kKnown[0]); k++)
					if (name == kKnown[k]) { registered = true; break; }
			}
			else {
				// NB: cla.IsArg() queries the PARSED inputs, which are empty
				// before Parse() -- compare against the registered short keys
				// statically instead (they mirror the AddArg calls above).
				static const char kKeys[] = "ftncih";
				for (int k = 0; kKeys[k]; k++)
					if (t[1] == kKeys[k]) { registered = true; break; }
			}
			if (!registered) {
				// Only SINGLE-dash legacy spellings get de-dashed. Unregistered
				// "--name" tokens pass through verbatim: stop_on_positional means
				// Parse() never inspects anything past the verb positional, so
				// verb-level options like "merge --offset -25200" survive intact
				// (de-dashing them would also eat the sign of negative values).
				if (t[1] != '-' && !IsDigit(t[1]))
					t = t.Mid(1);   // "-venues" -> "venues"; ExecuteVerb re-strips harmlessly.
				                 // Digit-following dashes are NEGATIVE NUMBERS ("--offset -25200")
				                 // -- de-dashing would silently flip their sign.
			}
		}
		norm.Add(t);
	}

	if (!cla.Parse(norm)) {
		cla.PrintHelp();
		SetExitCode(1);
		return;
	}

	if (cla.IsArg("help")) {
		CliPrintUsage();
		return;
	}
	if (cla.IsArg("interactive")) {
		int rc_repl = CliRunRepl();
		TeardownBootedSystem();
		SetExitCode(rc_repl);
		return;
	}

	// One-shot: the halted-at positional IS the verb (stop_on_positional), so
	// rebuild the token list as [verb] + everything GetRest() kept verbatim.
	// A bare single-verb invocation ("venues") has an empty rest -- still a
	// valid ExecuteVerb input.
	Vector<String> rest = cla.GetRest();
	if (cla.GetPositionalCount() > 0) {
		String verb = (String)cla.GetPositional(0);
		CliPrepend(rest, verb);
	}
	if (rest.IsEmpty() || rest[0].IsEmpty()) {
		CliPrintUsage();
		SetExitCode(1);
		return;
	}
	int64 from_t = 0, to_t = 0;
	String f_arg = cla.GetArg("from");
	String t_arg = cla.GetArg("to");
	if (!f_arg.IsEmpty() && !CliToI64(f_arg, from_t)) {
		Cerr() << "--from expects an integer epoch: " << f_arg << "\n";
		SetExitCode(1);
		return;
	}
	if (!t_arg.IsEmpty() && !CliToI64(t_arg, to_t)) {
		Cerr() << "--to expects an integer epoch: " << t_arg << "\n";
		SetExitCode(1);
		return;
	}
	int   last_n = cla.IsArg("last") ? ScanInt(cla.GetArg("last")) : 0;
	String cols  = cla.GetArg("cols");

	int rc = -999;
	try {
		rc = ExecuteVerb(rest, from_t, to_t, last_n, cols);
	}
	catch (::Overlook::UserExc e) { Cerr() << "error: " << String(e) << "\n"; rc = 1; }
	catch (ConfExc e)            { Cerr() << "error: " << String(e) << "\n"; rc = 1; }
	catch (Exc e)                { Cerr() << "error: " << String(e) << "\n"; rc = 1; }
	catch (...)                  { Cerr() << "error: unknown exception\n"; rc = 1; }
	TeardownBootedSystem();
	SetExitCode(rc);
}