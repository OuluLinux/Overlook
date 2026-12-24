#ifndef _Overlook_OrderRouter_h_
#define _Overlook_OrderRouter_h_

#include <OverlookCore/Common.h>

namespace Overlook {

// ============================================================================
// Storage-v2 P8 task #33 (§10 + EA-brief contract): the order-routing POLICY --
// two-tier intents, cost-envelope eligibility, and the no-fallback doctrine as
// structural guarantees. Doc: tmp/08-storage-architecture.md §10; decisions
// D-P8-33-1..6 in tmp/18-p8-worklog.md. Binding inputs: A1 (doubles at the
// boundary convert ONLY through venue-local InstrumentSpec; eligibility is
// inclusive with a documented epsilon) and Seppo's 2026-12-22 confirmation that
// cross-broker fallback routing is REMOVED from scope.
//
// Everything here is pure policy: offers are caller-supplied, decisions are
// records with String why populated on EVERY branch (IndCache convention), and
// nothing touches System/MetaTrader/SimBroker. The live execution seam
// (ActiveSession's Brokerage ternary) stays untouched this increment.
//
// Doctrine encoded structurally (not by convention):
//   1. Advice never upgrades: IK_SUGGESTION verdicts feed analysis/UI/logging
//      only; an execution request carrying a suggestion is refused BY NAME.
//   2. No fallback: an explicitly requested venue checks THAT venue only --
//      other eligible venues in the offer list are never consulted when it
//      fails; the refusal names the requested venue and the unmet bound.
//   3. Envelope-scoped selection is deterministic: among ELIGIBLE venues pick
//      min (expected_cost, venue_hash) lexicographic; the globally-best venue
//      is irrelevant if ineligible; ties break by hash -- no default-preference
//      tiebreaks (A1's single-consumer simplification).
//   4. Baskets are per-leg linear loops (<=3 legs today, <=6 ceiling): first
//      ineligible leg refuses the WHOLE basket naming that leg. Execution-phase
//      leg-risk semantics (IBBasketCoordinator retry/hold/orphan-guard) belong
//      to the live-wiring increment, not to these decision records.
// ============================================================================

class OrderRouter {
public:
	// Two-tier intent classes (EA brief; load-bearing separation).
	enum IntentClass {
		IK_SUGGESTION,   // analysis/UI/logging only -- NEVER carries execution authority
		IK_ACCEPTABLE    // may execute within its CostEnvelope
	};

	enum DecisionKind {
		RD_NONE,          // internal init value; never returned to callers
		RD_LOG_ONLY,      // suggestion verdict: costs + eligibility attached for reporting
		RD_EXECUTE,       // acceptable intent routed to exactly one venue
		RD_REFUSED        // named-reason refusal (whoever requested, whatever stage)
	};

	// Venue-local unit conversion (A1): raw price deltas are meaningless across
	// venues (digit counts / contract variants differ); pips go through THIS.
	struct InstrumentSpec {
		int    digits = 5;         // quote digits (5-digit FX convention)
		double point_scale = 1.0;  // raw point size per whole price unit (e.g. 0.00001)
	};

	// One venue's current offer. Caller assembles (per-venue spread columns or
	// the default-venue weekday-hour curve -- see worklog boundary honesty).
	struct VenueOffer {
		String venue_hash;         // VenueRegistry terminal id (32 hex by convention)
		String venue_name;         // confirmed display name ("" allowed; hash identifies)
		bool   available = false;  // venue up/reachable -- checked BEFORE cost math
		int64  staleness_ms = 0;   // quote age per ITickSource audit field
		double spread_raw = 0.0;   // raw ask-bid delta in venue price units
		double commission = 0.0;   // expected commission in envelope units (USD-ish)
	};

	// The budget an acceptable intent must stay inside. Every bound is checked
	// inclusively: cost <= limit + kRouteEps (see below).
	struct CostEnvelope {
		double spread_pips_max = 0.0;   // hard spread restriction at eligibility (§10/D12)
		double budget_total = 0.0;      // all-in expected cost cap (spread+commission units)
		int64  staleness_ms_max = 0;    // quotes older than this refuse by name
	};

	// Float-noise absorber for the inclusive comparisons (A1). 1e-9 exists ONLY
	// to swallow representation error from unit conversion -- it is never
	// economically meaningful and must never be widened to relax a real bound.
	static const double kRouteEps;

	// Raw venue-unit delta -> pips under a venue-local spec. Pure arithmetic;
	// non-positive scale/point inputs are the caller's contract violation and
	// yield the raw delta unchanged (documented, no hidden corrections).
	static double ToPips(double raw_delta, const InstrumentSpec& spec);

	struct Intent {
		IntentClass iclass = IK_SUGGESTION;
		String symbol;             // shared-grid symbol key (caller-resolved)
		CostEnvelope envelope;     // meaningful for IK_ACCEPTABLE; suggestions carry it for reports
		bool wants_execution = false; // true => caller asks the router to EXECUTE (routing),
		                          // false => evaluation-only (verdict for logging/analysis)
		// Empty requested_venue => envelope-scoped selection among eligible venues.
		// Non-empty => explicit user choice (incl. the D12 right-click default):
		// THAT venue only, never rerouted (no-fallback doctrine).
		String requested_venue;
	};

	struct Decision {
		DecisionKind kind = RD_NONE;
		String venue_hash;         // RD_EXECUTE: the chosen venue; else ""
		String venue_name;
		double expected_cost = 0.0; // all-in cost of the evaluated/chosen route
		double spread_pips = 0.0;   // converted-through-spec figure (reporting)
		String why;                 // ALWAYS populated: the named reason either way
	};

	// Evaluate ONE offer against an intent's envelope. Returns RD_LOG_ONLY for
	// suggestion-class offers-with-why, RD_EXECUTE candidate data via out fields
	// on success, RD_REFUSED otherwise. Never considers other venues.
	static Decision EvaluateVenue(const Intent& intent, const VenueOffer& offer,
	                              const InstrumentSpec& spec);

	// Full routing decision over an offer list. Requested-venue path consults
	// ONLY that entry (RD_REFUSED names it when ineligible; RD_REFUSED names the
	// absence when missing). Envelope-scoped path selects deterministically
	// among eligible entries: min (expected_cost, venue_hash). Suggestions with
	// wants_execution are refused BY NAME (advice never upgrades -- structural).
	static Decision Route(const Intent& intent, const Array<VenueOffer>& offers,
	                      const InstrumentSpec& spec);

	// Basket: legs routed sequentially through the same per-leg rules; the FIRST
	// ineligible leg refuses the whole basket naming that leg index + venue.
	// All legs share one spec map keyed by leg symbol. Decision.legs mirrors the
	// per-leg decisions on full success (decision-time all-or-nothing; NO partial
	// fills exist at this layer).
	struct LegIntent {
		String symbol;
		Intent intent;             // per-leg envelope/class/requested venue
	};
	struct BasketDecision {
		DecisionKind kind = RD_NONE;
		Array<Decision> legs;     // per-leg decisions (full success == all RD_EXECUTE)
		int failed_leg = -1;       // index of the refusing leg on RD_REFUSED
		String why;                // always populated
	};
	static BasketDecision RouteBasket(const Array<LegIntent>& legs,
	                                  const Array<VenueOffer>& offers,
	                                  const InstrumentSpec& spec);

	static String DescribePolicy();   // audit snapshot of the constants above
};

// P8 headless verification harness (main.cpp dispatch; head-right-away slot).
// -orderroute: golden scenarios for the policy above. Audit tmp\orderroute.txt.
// Optional tokens accepted, currently unused.
void OrderRouteRun(const Vector<String>& tokens);

} // namespace Overlook

#endif // _Overlook_OrderRouter_h_