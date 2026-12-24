#ifndef _OverlookCore_BatchEngine_h_
#define _OverlookCore_BatchEngine_h_

// Shared batch/CLI engine -- extracted 2026-12-24 from src/Overlook/main.cpp so
// BOTH entry binaries run one codepath: the GUI app (src/OverlookApp -> Overlook
// pkg -> here) and the console CLI (src/OverlookCli, CONSOLE_APP_MAIN). Holds
// every headless mode dispatcher, the boot/batch-phase sequence the GUI loader
// thread used to inline, and the new price-dump verbs (dump/stats/cap).
// NOTE: keep the word "l-i-n-k" OUT of .upp manifests -- umk reads everything
// after it there as extra linker inputs.

#include <Core/Core.h>

namespace Overlook {

// TEMP(diag)-origin helpers (moved verbatim from main.cpp; ChartDiagRun in the
// GUI pkg still consumes them through this header).
String DiagUpper(String s);
bool   DiagIsInt(const String& s, int& out);

// Parsed command line for the legacy flag surface. Field-for-field mirror of
// the locals ScanBatchArgs used to own inside StartOverlook().
struct BatchArgs {
	String dl_symbols;      // -dlsymbol subset for the histdata.com downloader
	String diag_spec;       // -diag "SYM,TF,OUTPUT_FILE" (GUI-pkg consumer)
	String hst_dir;         // [-hstinfo <dir>] scan MT4 terminal .hst files
	bool   hstinfo = false;
	bool   venuesmode = false;        Vector<String> venues_tokens;
	bool   codecbenchemode = false;   Vector<String> codec_bench_tokens;
	bool   l1benchemode = false;      Vector<String> l1_bench_tokens;
	bool   v2rtmode = false;          Vector<String> v2rt_tokens;
	bool   v2auditmode = false;       Vector<String> v2audit_tokens;
	bool   l1wiremode = false;        Vector<String> l1wire_tokens;
	bool   subm1benchmode = false;    Vector<String> subm1bench_tokens;
	bool   s1recmode = false;         Vector<String> s1rec_tokens;
	bool   s1derivemode = false;      Vector<String> s1derive_tokens;
	bool   seedsubm1mode = false;     Vector<String> seedsubm1_tokens;
	bool   ondemandmode = false;      Vector<String> ondemand_tokens;
	bool   winpolicymode = false;     Vector<String> winpolicy_tokens;
	bool   scratchbenchmode = false;  Vector<String> scratchbench_tokens;
	bool   indcachemode = false;      Vector<String> indcache_tokens;
	bool   orderroutemode = false;    Vector<String> orderroute_tokens;
	bool   viewboundmode = false;     Vector<String> viewbound_tokens;
	bool   mergereceiptmode = false;  Vector<String> mergereceipt_tokens;
	String merge_dir;                 // [-merge <dir>] overlay server .hst M1 history
	bool   mergemode = false;
	int    merge_sym = -1;            // [-mergesym <id>] restrict the sweep
	bool   extremumtest = false;      // -extremumtest
};

// Two-pass scanner identical to the old StartOverlook loops: bare-flag pre-pass
// (position-parity immune) + pair walk for valued flags. Side effects on Config
// (-addr/-port/-internetdata/-waitmt4/-import) are preserved verbatim.
void ScanBatchArgs(const Vector<String>& args, BatchArgs& ba);

// Early headless modes: pure file/compute work, no System init required.
// Returns true when a mode ran (caller may return immediately). Priority order
// matches the historical dispatch chain.
bool RunHeadlessModes(const BatchArgs& ba);

// Runtime memory streaming switch for batch/CLI shapes (byte-identical rule set
// to the pre-extraction condition in StartOverlook).
void DisableCachingForBatch(const BatchArgs& ba);

// Boot sequence shared by the GUI loader worker thread and the console CLI:
// optional MT4 connect-wait -> System::Init -> optional batch phases
// (histdata download / -import / -merge / download-only). Returns "" on the
// happy path; a named error message on failure (caller decides PromptOK vs
// Cerr). The -import phase performs its historical forced exit exactly where
// the GUI worker did (teardown-stall workaround), so callers past that point
// only see merge/download-only completions.
String BootAndRunPhases(bool run_phases, const BatchArgs& ba);

// Resolve SYMBOL/TF names (broker symbols or numeric ids; period names like
// M5/H1 accepted) against the initialized System. Both < 0 on failure.
bool ResolveSymTf(const String& sym_s, const String& tf_s, int& sym, int& tf);

// New price-data verbs (require an initialized System; CapRun is pure IO):
//   dump SYM TF [--from EPOCH] [--to EPOCH] [--last N] [--cols t,o,h,l,c,v]
//   stats SYM TF            -- occupancy/shape census (ChartDiag census block)
//   cap [file] [SYMBOL]     -- pretty-print raw askbid.bin quote records
int DumpRun(const Vector<String>& tokens, int64 from_t, int64 to_t, int last_n, const String& cols);
int CensusRun(const Vector<String>& tokens);
int CapRun(const Vector<String>& tokens);

// One-shot verb dispatch shared by the CLI one-shot mode and the REPL slash
// commands (/dump etc.): verbs run with whatever System state the caller has
// established; dump/stats self-boot System once on first need. Legacy mode
// names pass through to RunHeadlessModes. Returns 0 on success, 1 on usage
// error or refused operation.
int ExecuteVerb(const Vector<String>& tokens, int64 from_t, int64 to_t, int last_n, const String& cols);

// True when a verb booted ::Overlook::System this process lifetime (dump/stats
// self-boot). Console callers MUST run TeardownBootedSystem() before exiting
// or the process hangs in at-exit thread joins (known shutdown-zone stall).
bool SystemWasBooted();
void TeardownBootedSystem();

}

#endif