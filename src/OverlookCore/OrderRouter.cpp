#include "Overlook.h"        // required FIRST: establishes Upp/UPP namespaces (house rule)
#include "OrderRouter.h"

namespace Overlook {

// ---------------------------------------------------------------------------
// P8 #33 order-routing policy. Pure computation -- no IO, no System, no broker
// touches. Fork discipline trivially satisfied (no containers-with-elements
// subtleties beyond Array<VenueOffer> reads; manual comparisons throughout).
//
// Unit contracts (documented loudly because A1 makes them load-bearing):
//   * Raw price deltas exist ONLY inside a venue's own price units and convert
//     to pips via ToPips(raw, venue-local spec). Cross-venue comparison of raw
//     numbers is a contract violation the harness proves produces wrong verdicts.
//   * CostEnvelope.budget_total and VenueOffer.commission share ONE unit: the
//     envelope's pip-equivalent cost unit. Callers convert commissions through
//     their venue-local knowledge BEFORE assembling offers; the router never
//     invents account-currency math.
// ---------------------------------------------------------------------------

const double OrderRouter::kRouteEps = 1e-9;

double OrderRouter::ToPips(double raw_delta, const InstrumentSpec& spec) {
	// Universal FX convention: a pip is 10 quote points regardless of digit
	// count (5-digit: 0.0001; 3-digit JPY: 0.01) -- so pip_size = 10 * point.
	// Contract-violation inputs (non-positive scale) return the raw delta
	// UNCHANGED rather than hiding corrections (named-domain honesty; callers
	// must not assemble such specs -- EvaluateVenue refuses identity-less offers
	// separately, this path just refuses to guess).
	if (spec.point_scale <= 0.0)
		return raw_delta;
	return raw_delta / (spec.point_scale * 10.0);
}

static String OfferId(const OrderRouter::VenueOffer& o) {
	return o.venue_name.IsEmpty() ? o.venue_hash : o.venue_hash + " (" + o.venue_name + ")";
}

OrderRouter::Decision OrderRouter::EvaluateVenue(const Intent& intent, const VenueOffer& offer,
                                                 const InstrumentSpec& spec) {
	Decision d;
	if (offer.venue_hash.IsEmpty()) {
		d.kind = RD_REFUSED;
		d.why = "refuse: offer without venue identity (hash empty) -- nothing to evaluate";
		return d;
	}
	String tag = "route evaluate " + OfferId(offer);

	// Structural guards first -- bounded-failure doctrine: availability and
	// freshness reject BEFORE any cost math runs.
	if (!offer.available) {
		d.kind = RD_REFUSED;
		d.why = tag + " REFUSE unavailable: venue not reachable/live -- quote rejected before cost math";
		ReleaseLog(d.why);
		return d;
	}
	int64 stale_cap = intent.envelope.staleness_ms_max;
	if (stale_cap > 0 && offer.staleness_ms > stale_cap) {
		d.kind = RD_REFUSED;
		d.why = tag + " REFUSE stale: quote age " + IntStr64(offer.staleness_ms) +
		        " ms exceeds envelope max " + IntStr64(stale_cap) + " ms";
		ReleaseLog(d.why);
		return d;
	}

	// Advice-never-upgrades guard (structural, mirrored again in Route()).
	if (intent.iclass == IK_SUGGESTION && intent.wants_execution) {
		d.kind = RD_REFUSED;
		d.why = tag + " REFUSE upgrade attempt: suggestion-class intent cannot carry execution authority";
		ReleaseLog(d.why);
		return d;
	}

	double spread_pips = ToPips(offer.spread_raw, spec);
	double expected = spread_pips + offer.commission;   // shared envelope unit (header contract)

	// Spread restriction at eligibility (§10/D12): inclusive against kRouteEps.
	if (intent.envelope.spread_pips_max > 0.0 &&
	    spread_pips > intent.envelope.spread_pips_max + kRouteEps) {
		d.kind = RD_REFUSED;
		d.spread_pips = spread_pips;
		d.expected_cost = expected;
		d.why = tag + " REFUSE spread: " + Format("%.5f", spread_pips) +
		        " pips exceeds envelope max " + Format("%.5f", intent.envelope.spread_pips_max) +
		        " pips (inclusive +eps)";
		ReleaseLog(d.why);
		return d;
	}
	if (intent.envelope.budget_total > 0.0 && expected > intent.envelope.budget_total + kRouteEps) {
		d.kind = RD_REFUSED;
		d.spread_pips = spread_pips;
		d.expected_cost = expected;
		d.why = tag + " REFUSE budget: expected cost " + Format("%.5f", expected) +
		        " exceeds envelope total " + Format("%.5f", intent.envelope.budget_total) +
		        " (inclusive +eps)";
		ReleaseLog(d.why);
		return d;
	}

	// Eligible. Authority depends on class + caller ask.
	d.spread_pips = spread_pips;
	d.expected_cost = expected;
	d.venue_hash = offer.venue_hash;
	d.venue_name = offer.venue_name;
	if (intent.iclass == IK_ACCEPTABLE && intent.wants_execution) {
		d.kind = RD_EXECUTE;
		d.why = "eligible: spread " + Format("%.5f", spread_pips) + " pips, expected cost " +
		        Format("%.5f", expected) + " within envelope";
	}
	else {
		d.kind = RD_LOG_ONLY;
		d.why = "eligible (logged only -- advice never upgrades): spread " +
		        Format("%.5f", spread_pips) + " pips, expected cost " + Format("%.5f", expected);
	}
	return d;
}

OrderRouter::Decision OrderRouter::Route(const Intent& intent, const Array<VenueOffer>& offers,
                                         const InstrumentSpec& spec) {
	Decision d;

	// Advice-never-upgrades at the routing layer itself (structural guarantee #1).
	if (intent.iclass == IK_SUGGESTION && intent.wants_execution) {
		d.kind = RD_REFUSED;
		d.why = "route REFUSE upgrade attempt: suggestion-class intent for '" + intent.symbol +
		        "' cannot carry execution authority -- verdicts feed analysis/UI/logging only";
		ReleaseLog(d.why);
		return d;
	}

	if (offers.IsEmpty()) {
		d.kind = RD_REFUSED;
		d.why = "route REFUSE '" + intent.symbol + "': no venue offers supplied (nothing to route; no fallback substitutes exist)";
		ReleaseLog(d.why);
		return d;
	}

	// Explicit user choice (incl. the D12 right-click default): THAT venue ONLY.
	// Other eligible offers stay untouched -- the no-fallback doctrine made
	// structural (guarantee #2): this branch never looks past the match.
	if (!intent.requested_venue.IsEmpty()) {
		bool found = false;
		for (int i = 0; i < offers.GetCount(); i++) {
			if (offers[i].venue_hash == intent.requested_venue) {
				found = true;
				d = EvaluateVenue(intent, offers[i], spec);
				break;
			}
		}
		if (!found) {
			d.kind = RD_REFUSED;
			d.why = "route REFUSE '" + intent.symbol + "': requested venue '" + intent.requested_venue +
			        "' not present in offers -- no fallback: will not substitute another broker";
			ReleaseLog(d.why);
		}
		return d;
	}

	// Envelope-scoped selection among ELIGIBLE venues (deterministic: min
	// (expected_cost, venue_hash) -- guarantee #3, no default-preference tiebreaks).
	bool have_best = false;
	Decision best;
	String refusals;
	for (int i = 0; i < offers.GetCount(); i++) {
		Decision ev = EvaluateVenue(intent, offers[i], spec);
		if (ev.kind == RD_REFUSED) {
			if (!refusals.IsEmpty())
				refusals += "; ";
			refusals += ev.why;
			continue;
		}
		if (!have_best || ev.expected_cost < best.expected_cost ||
		    (ev.expected_cost == best.expected_cost && ev.venue_hash < best.venue_hash)) {
			best = ev;
			have_best = true;
		}
	}
	if (!have_best) {
		d.kind = RD_REFUSED;
		d.why = "route REFUSE '" + intent.symbol + "': no eligible venue within envelope -- " + refusals;
		ReleaseLog(d.why);
		return d;
	}
	d = best;
	d.why = "selected deterministically among eligible: " + d.why +
	        " (globally-cheapest-ineligible skips are irrelevant if ineligible)";
	return d;
}

OrderRouter::BasketDecision OrderRouter::RouteBasket(const Array<LegIntent>& legs,
                                                     const Array<VenueOffer>& offers,
                                                     const InstrumentSpec& spec) {
	BasketDecision bd;
	if (legs.IsEmpty()) {
		bd.kind = RD_REFUSED;
		bd.why = "basket REFUSE: empty leg list -- nothing to route";
		return bd;
	}
	// Per-leg linear loop (<=3 today, <=6 ceiling): sequential through the same
	// rules; the FIRST refusal kills the whole basket AT DECISION TIME (no
	// partial fills exist at this layer; execution-phase retry/hold/orphan-guard
	// semantics belong to the live-wiring increment).
	for (int i = 0; i < legs.GetCount(); i++) {
		Decision d = Route(legs[i].intent, offers, spec);
		bd.legs.Add(d);
		if (d.kind == RD_REFUSED) {
			bd.kind = RD_REFUSED;
			bd.failed_leg = i;
			bd.why = "basket REFUSE at leg " + IntStr(i) + " ('" + legs[i].symbol + "'): " + d.why +
			        " -- whole basket refused, no partial fill at decision time";
			ReleaseLog(bd.why);
			return bd;
		}
	}
	// All legs passed: authority is basket-wide only when EVERY leg carried it.
	bool all_execute = true;
	for (int i = 0; i < bd.legs.GetCount(); i++)
		if (bd.legs[i].kind != RD_EXECUTE)
			all_execute = false;
	bd.kind = all_execute ? RD_EXECUTE : RD_LOG_ONLY;
	bd.why = "basket routed: " + IntStr(bd.legs.GetCount()) + " legs " +
	         (all_execute ? "all executable" : "logged-only (advice legs never upgrade)") +
	         " within envelopes";
	return bd;
}

String OrderRouter::DescribePolicy() {
	return "order-router policy: eps=" + Format("%g", kRouteEps) +
	       " (float-noise absorber only); inclusivity cost<=limit+eps; pips=raw/(point_scale*10);" +
	       " classes suggestion<acceptable; no-fallback structural; selection min(cost,hash)";
}

// Thin internal-linkage wrappers so the harness below reads with bare names
// (MSVC rejects using-declarations of class statics outside the class).
static OrderRouter::Decision Route(const OrderRouter::Intent& i,
                                   const Array<OrderRouter::VenueOffer>& o,
                                   const OrderRouter::InstrumentSpec& s) { return OrderRouter::Route(i, o, s); }
static OrderRouter::Decision EvaluateVenue(const OrderRouter::Intent& i,
                                           const OrderRouter::VenueOffer& o,
                                           const OrderRouter::InstrumentSpec& s) { return OrderRouter::EvaluateVenue(i, o, s); }
static OrderRouter::BasketDecision RouteBasket(const Array<OrderRouter::LegIntent>& l,
                                               const Array<OrderRouter::VenueOffer>& o,
                                               const OrderRouter::InstrumentSpec& s) { return OrderRouter::RouteBasket(l, o, s); }
static double ToPips(double raw, const OrderRouter::InstrumentSpec& s) { return OrderRouter::ToPips(raw, s); }
static String DescribePolicy() { return OrderRouter::DescribePolicy(); }

// ===========================================================================
// P8 #33 harness: -orderroute
// ===========================================================================

#define OR_CHECK(cond, text) \
	{ checks++; if (!(cond)) { fails++; audit << "FAIL: " << text << "\n"; } }

static OrderRouter::VenueOffer MkOffer(const char* hash, const char* name, bool avail,
                                       int64 stale, double spread_raw, double comm) {
	OrderRouter::VenueOffer o;
	o.venue_hash = hash;
	o.venue_name = name;
	o.available = avail;
	o.staleness_ms = stale;
	o.spread_raw = spread_raw;
	o.commission = comm;
	return o;
}

void OrderRouteRun(const Vector<String>& tokens) {
	FileOut audit(GetOverlookFile("orderroute.txt"));
	int checks = 0, fails = 0;
	audit << "# ORDERROUTE entry tokens=" << IntStr(tokens.GetCount()) << "\n";
	audit.Flush();

	// Class-scope aliases keep the golden scenarios readable (OrderRouter is a
	// class, not a namespace -- no `using namespace` exists for it).
	typedef OrderRouter::InstrumentSpec InstrumentSpec;
	typedef OrderRouter::VenueOffer VenueOffer;
	typedef OrderRouter::Intent Intent;
	typedef OrderRouter::Decision Decision;
	typedef OrderRouter::BasketDecision BasketDecision;
	typedef OrderRouter::LegIntent LegIntent;
	const OrderRouter::IntentClass IK_SUGGESTION = OrderRouter::IK_SUGGESTION;
	const OrderRouter::IntentClass IK_ACCEPTABLE = OrderRouter::IK_ACCEPTABLE;
	const OrderRouter::DecisionKind RD_EXECUTE = OrderRouter::RD_EXECUTE;
	const OrderRouter::DecisionKind RD_LOG_ONLY = OrderRouter::RD_LOG_ONLY;
	const OrderRouter::DecisionKind RD_REFUSED = OrderRouter::RD_REFUSED;
	// (MSVC rejects using-declarations of class statics at non-class scope --
	// thin file-scope wrappers keep the golden scenarios' bare-name readability.)
	InstrumentSpec fx5, jpy3;
	fx5.digits = 5; fx5.point_scale = 0.00001;   // pip = 0.0001 (1.0 raw = 10000 pips)
	jpy3.digits = 3; jpy3.point_scale = 0.001;   // pip = 0.01

	Intent base;
	base.iclass = IK_ACCEPTABLE;
	base.symbol = "EURUSD";
	base.wants_execution = true;
	base.envelope.spread_pips_max = 2.0;
	base.envelope.budget_total = 10.0;
	base.envelope.staleness_ms_max = 5000;

	// R1: advice never upgrades -- STRUCTURAL refusal even with a perfect offer.
	{
		Array<VenueOffer> offers;
		offers.Add(MkOffer("aaaa", "GoodBank", true, 100, 0.0001, 0.5));  // 1 pip, cheap
		Intent s = base;
		s.iclass = IK_SUGGESTION;
		s.wants_execution = true;
		Decision d = Route(s, offers, fx5);
		OR_CHECK(d.kind == RD_REFUSED && d.why.Find("upgrade") >= 0,
		         "R1 suggestion execution attempt refused by name");
		// Same intent, evaluation-only: eligibility data still flows, log-only.
		s.wants_execution = false;
		d = Route(s, offers, fx5);
		OR_CHECK(d.kind == RD_LOG_ONLY && d.spread_pips > 0.9 && d.spread_pips < 1.1,
		         "R1 suggestion evaluates to LOG_ONLY with costs attached");
	}

	// R2: requested-venue isolation (no-fallback made structural): an
	// ineligible requested venue refuses BY NAME even though an eligible
	// alternative sits right there in the list -- and the refusal never names it.
	{
		Array<VenueOffer> offers;
		offers.Add(MkOffer("bbbb", "BlownSpread", true, 100, 0.0005, 0.0));   // 5 pips > 2 cap
		offers.Add(MkOffer("cccc", "FineBank", true, 100, 0.0001, 0.5));      // eligible
		Intent want_bad = base;
		want_bad.requested_venue = "bbbb";
		Decision d = Route(want_bad, offers, fx5);
		OR_CHECK(d.kind == RD_REFUSED && d.why.Find("bbbb") >= 0 && d.why.Find("spread") >= 0,
		         "R2 requested-venue spread refusal names the venue + bound");
		OR_CHECK(d.venue_hash.IsEmpty() && d.why.Find("cccc") < 0,
		         "R2 eligible alternative NEVER consulted nor named");
		Intent want_good = base;
		want_good.requested_venue = "cccc";
		d = Route(want_good, offers, fx5);
		OR_CHECK(d.kind == RD_EXECUTE && d.venue_hash == "cccc",
		         "R2 requested eligible venue executes");
		Intent want_missing = base;
		want_missing.requested_venue = "zzzz";
		d = Route(want_missing, offers, fx5);
		OR_CHECK(d.kind == RD_REFUSED && d.why.Find("not present") >= 0 &&
		         d.why.Find("no fallback") >= 0,
		         "R2 missing requested venue refuses naming the no-fallback doctrine");
	}

	// R3: envelope-scoped deterministic selection -- globally-cheapest-INELIGIBLE
	// is skipped; among eligible pick min (cost, hash); ties break by hash.
	{
		Array<VenueOffer> offers;
		offers.Add(MkOffer("dd00", "DownVenue", false, 100, 0.00001, 0.0));  // cheapest raw, DOWN
		offers.Add(MkOffer("ee11", "MidVenue", true, 100, 0.0003, 0.0));     // 3 pips -- over cap
		offers.Add(MkOffer("ff22", "OkVenue", true, 100, 0.0001, 2.0));      // 1 pip + 2 = cost 3
		offers.Add(MkOffer("gg33", "AlsoOk", true, 100, 0.0001, 2.0));       // SAME cost as ff22
		Decision d = Route(base, offers, fx5);
		OR_CHECK(d.kind == RD_EXECUTE && d.venue_hash == "ff22",
		         "R3 tie on cost breaks lexicographically by hash (ff22 < gg33)");
		OR_CHECK(d.why.Find("ineligible") >= 0,
		         "R3 refusal aggregation explains skipped venues");
		// Remove the tie -> unique winner regardless of scan order.
		Array<VenueOffer> two;
		two.Add(offers[3]);   // gg33 scanned FIRST
		two.Add(offers[2]);   // ff22 second
		d = Route(base, two, fx5);
		OR_CHECK(d.kind == RD_EXECUTE && d.venue_hash == "ff22",
		         "R3 selection independent of scan order (min-cost, hash tiebreak)");
		// All ineligible -> aggregated named refusal.
		Intent tight = base;
		tight.envelope.spread_pips_max = 0.00001;   // nothing passes
		d = Route(tight, offers, fx5);
		OR_CHECK(d.kind == RD_REFUSED && d.why.Find("no eligible venue") >= 0,
		         "R3 zero-eligible aggregates every named refusal");
	}

	// R4: inclusivity + epsilon band (A1): exact equality PASSES; one noise-scale
	// margin above passes; genuinely-over fails.
	{
		Intent eq = base;
		eq.envelope.spread_pips_max = 1.0;
		eq.envelope.budget_total = 1.0;             // spread exactly 1 pip == budget
		VenueOffer o = MkOffer("hh44", "ExactFit", true, 100, 0.0001, 0.0);
		Decision d = EvaluateVenue(eq, o, fx5);
		OR_CHECK(d.kind == RD_EXECUTE,
		         "R4 inclusive equality (spread pips == cap, cost == budget) passes");
		o.spread_raw = 0.0001 + 1e-13;              // noise-scale overshoot (~1e-9 pips), inside eps band
		d = EvaluateVenue(eq, o, fx5);
		OR_CHECK(d.kind == RD_EXECUTE,
		         "R4 float-representation noise inside eps band absorbed");
		o.spread_raw = 0.0002;                      // 2 pips vs 1.0 cap: genuinely over
		d = EvaluateVenue(eq, o, fx5);
		OR_CHECK(d.kind == RD_REFUSED && d.why.Find("spread") >= 0,
		         "R4 genuinely-over spread refuses by name");
	}

	// R5: staleness + availability refusals fire BEFORE cost math.
	{
		VenueOffer stale_o = MkOffer("ii55", "StaleQuote", true, 6000, 0.00001, 0.0);
		Decision d = EvaluateVenue(base, stale_o, fx5);
		OR_CHECK(d.kind == RD_REFUSED && d.why.Find("stale") >= 0 && d.why.Find("6000") >= 0,
		         "R5 stale quote refuses naming actual vs limit");
		stale_o.staleness_ms = 5000;                // boundary: == max passes (inclusive)
		d = EvaluateVenue(base, stale_o, fx5);
		OR_CHECK(d.kind == RD_EXECUTE,
		         "R5 staleness at exactly the cap passes");
		VenueOffer down_o = MkOffer("jj66", "DarkVenue", false, 0, 9.9, 9.9);   // absurd costs too
		d = EvaluateVenue(base, down_o, fx5);
		OR_CHECK(d.kind == RD_REFUSED && d.why.Find("unavailable") >= 0 &&
		         d.why.Find("spread") < 0 && d.why.Find("budget") < 0,
		         "R5 unavailability refuses BEFORE cost math (no spread/budget mention)");
		VenueOffer identityless = MkOffer("", "NoHash", true, 0, 0.0001, 0.0);
		d = EvaluateVenue(base, identityless, fx5);
		OR_CHECK(d.kind == RD_REFUSED && d.why.Find("identity") >= 0,
		         "R5 identity-less offer refuses by name");
	}

	// R6: InstrumentSpec conversion proof -- the SAME raw spread yields opposite
	// verdicts under different venue-local specs (raw cross-comparison would err).
	{
		VenueOffer o = MkOffer("kk77", "CrossUnit", true, 0, 0.0002, 0.0);
		Intent tight = base;
		tight.envelope.spread_pips_max = 1.5;
		Decision fx = EvaluateVenue(tight, o, fx5);    // 0.0002 raw = 2 pips -> over
		Decision jp = EvaluateVenue(tight, o, jpy3);   // 0.0002 raw = 0.02 pips -> fits
		OR_CHECK(fx.kind == RD_REFUSED && jp.kind == RD_EXECUTE,
		         "R6 same raw spread, opposite verdicts per venue-local spec");
		OR_CHECK(jp.spread_pips > 0.019 && jp.spread_pips < 0.021,
		         "R6 jpy3 conversion: 0.0002 raw -> 0.02 pips");
		InstrumentSpec broken;
		broken.point_scale = 0.0;
		OR_CHECK(ToPips(0.5, broken) == 0.5,
		         "R6 degenerate spec returns raw delta unchanged (no hidden corrections)");
	}

	// R7: baskets -- first bad leg refuses the WHOLE basket at decision time;
	// full-success authority is all-or-log per leg class. NOTE: legs are COPIED
	// into the basket vector on Add -- every scenario below builds its own fresh
	// leg array rather than mutating a previously-added entry.
	{
		Array<VenueOffer> offers;
		offers.Add(MkOffer("ll88", "BasketBank", true, 100, 0.0001, 0.5));

		// Case 1: second leg requests an absent venue -> whole-basket refusal.
		LegIntent leg0, leg_bad;
		leg0.symbol = "EURUSD"; leg0.intent = base; leg0.intent.requested_venue = "ll88";
		leg_bad.symbol = "GBPUSD"; leg_bad.intent = base; leg_bad.intent.requested_venue = "nowhere";
		Array<LegIntent> legs;
		legs.Add(leg0);
		legs.Add(leg_bad);
		BasketDecision bd = RouteBasket(legs, offers, fx5);
		OR_CHECK(bd.kind == RD_REFUSED && bd.failed_leg == 1,
		         "R7 first-bad-leg refuses whole basket, failed_leg named");
		OR_CHECK(bd.why.Find("GBPUSD") >= 0 && bd.legs.GetCount() == 2,
		         "R7 refusal names the leg symbol; audit legs preserved");

		// Case 2: all legs executable -> basket-wide RD_EXECUTE.
		LegIntent legA1;
		legA1.symbol = "GBPUSD"; legA1.intent = base; legA1.intent.requested_venue = "ll88";
		Array<LegIntent> legsA;
		legsA.Add(leg0);
		legsA.Add(legA1);
		bd = RouteBasket(legsA, offers, fx5);
		OR_CHECK(bd.kind == RD_EXECUTE && bd.legs.GetCount() == 2 &&
		         bd.legs[0].kind == RD_EXECUTE && bd.legs[1].kind == RD_EXECUTE,
		         "R7 all-executable basket routes every leg");

		// Case 3: one evaluation-only advice leg demotes the whole basket.
		LegIntent advice_leg;
		advice_leg.symbol = "EURUSD";
		advice_leg.intent = base;
		advice_leg.intent.iclass = IK_SUGGESTION;
		advice_leg.intent.wants_execution = false;   // evaluation-only: advice evaluates, never upgrades
		advice_leg.intent.requested_venue = "ll88";
		Array<LegIntent> legsM;
		legsM.Add(leg0);
		legsM.Add(advice_leg);
		bd = RouteBasket(legsM, offers, fx5);
		OR_CHECK(bd.kind == RD_LOG_ONLY && bd.legs[1].kind == RD_LOG_ONLY,
		         "R7 mixed basket demotes to LOG_ONLY (one advice leg suffices)");

		Array<LegIntent> none;
		bd = RouteBasket(none, offers, fx5);
		OR_CHECK(bd.kind == RD_REFUSED && bd.why.Find("empty") >= 0,
		         "R7 empty basket refuses by name");
	}

	// R8: empty-offer routing + policy snapshot line.
	{
		Array<VenueOffer> none;
		Decision d = Route(base, none, fx5);
		OR_CHECK(d.kind == RD_REFUSED && d.why.Find("no venue offers") >= 0,
		         "R8 empty offer list refuses by name");
		audit << "# R8 describe: " << DescribePolicy() << "\n";
		audit.Flush();
		OR_CHECK(DescribePolicy().Find("1e-09") >= 0 || DescribePolicy().Find("eps") >= 0,
		         "R8 policy snapshot self-describes the epsilon");
	}

	audit << "# orderroute phases done (checks=" << IntStr(checks) << " fails=" << IntStr(fails) << ")\n";
	audit.Flush();
	String verdict = "ORDERROUTE Final: checks=" + IntStr(checks) + " fails=" + IntStr(fails) +
	                 (fails == 0 ? " -> PASS" : " -> FAIL");
	audit << "# " << verdict << "\n";
	audit.Flush();
	Cout() << verdict << "\n";
}

} // namespace Overlook