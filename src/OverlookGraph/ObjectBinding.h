#ifndef _OverlookGraph_ObjectBinding_h_
#define _OverlookGraph_ObjectBinding_h_

#include <Core/Core.h>
#include <Overlook/PluginReg.h>   // keep the plugin seam reachable from this pkg

namespace Upp {

// ============================================================================
// G5d -- MQL-facing binding phase (design tmp/27-g5-graph-objects-design.md
// S5 "MQL hook -- the facade contract"; Seppo ruling 2026-12-26 lifted the
// runtime-vehicle gate and directed G5d to start).
//
// WHAT THIS IS: the string-keyed dispatch surface that lets a SCRIPT-driven
// client (today: the headless exercise in GraphDump; tomorrow: an MT4-side
// DLL shim whose MQL intrinsics marshal into these exact strings) drive the
// whole chart-object facade WITHOUT linking Overlook internals. It is the
// design doc's vehicle #1 ("a native script host calling the facade directly")
// -- given a stable text protocol instead of a binary one, because every future
// vehicle (native host, MQ4-dialect compiler spike, third-party MQL source
// compat) can emit these same operation vectors cheaply.
//
// RULES OF THE PROTOCOL (stable contract -- renaming an op or a property key
// here breaks external scripts; extend, never mutate):
//   - One call = one Vector<String>. Element [0] is the operation name,
//     case-insensitive; following elements are positional operands, also
//     case-insensitive for names/properties.
//   - Results come back as a second Vector<String> (one line per produced
//     value); the bool return means plain success/failure -- every distinct
//     reason (unknown op, bad operand count, unresolvable symbol/tf, missing
//     or duplicate object, malformed numeric operand) collapses to false so
//     callers cannot depend on finer codes existing. Script hosts that need
//     diagnostics re-run with 'help' + their own validation; keeping the
//     surface boolean was a deliberate contract decision (G5d).
//   - Symbol/timeframe operands resolve by broker NAME or numeric id through
//     the same ResolveSymTf helper the CLI verbs use -- scripts never need to
//     know internal ids ahead of time.
//   - Property keys accept BOTH the short facade names (time1, price2, color,
//     style, width, text, name, type, show, selectable) AND MT4's
//     ENUM_OBJECT_PROPERTY_* spellings with any OBJPROP_/OBJPROP_TYPE prefix
//     casing folded away (objprop_time1 == time1). Unknown key = error -2.
//
// OPERATIONS (operand lists after the op name):
//   create    SYM TF NAME TYPE [T1 P1 [T2 P2]]      -> result "<index>"
//             (anchor pairs are all-or-nothing: T1 without P1 is refused)
//   delete    SYM TF NAME
//   deleteall SYM TF                                -> result "OK <removed>"
//   total     SYM TF                                -> result "OK <count>"
//   name      SYM TF INDEX                          -> result "<object name>"
//   set       SYM TF NAME PROP VALUE                (typed routing below)
//   get       SYM TF NAME PROP                      -> result "<value text>"
//   help                                                  -> op inventory
//
// TYPED SETTING ROUTE for 'set': value parses as double ALWAYS; props in the
// time/price class go through SetDouble (int64 epochs survive to 2^53);
// text/name props take the RAW operand as string (no numeric round-trip);
// everything else goes through SetInteger on the truncated integral value.
// This mirrors the facade's own setter split exactly -- the dispatcher adds
// no semantics of its own, which is the point.
// ============================================================================

bool ObjScriptRun(const Vector<String>& op, Vector<String>& result);

// One-line-per-op inventory (used by the headless exercise report + docs).
String ObjScriptOps();

}

#endif