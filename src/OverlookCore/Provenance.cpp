// This tree's Common.h embeds the image-library machinery (IMAGECLASS +
// Draw/iml_header.h), which only compiles after Overlook.h has laid down the
// UPP/Draw declarations -- repo convention: every TU starts with Overlook.h.
#include "Overlook.h"
#include "Provenance.h"

namespace Overlook {

// v1 sidecar contract -- see Provenance.h header comment for the full layout.
static const uint32 PROV_MAGIC   = 0x564F5250; // 'PROV' little-endian on x86
static const uint32 PROV_VERSION = 1;

const char* ProvCodeName(int code) {
	switch (code) {
	case PROV_EMPTY:                  return "EMPTY";
	case PROV_IMPORT_REAL_M1:         return "IMPORT_REAL_M1";
	case PROV_SERVER_REAL_M1:         return "SERVER_REAL_M1";
	case PROV_SYNTH_STAIRCASE:        return "SYNTH_STAIRCASE";
	case PROV_AGG_FROM_REAL_M1:       return "AGG_FROM_REAL_M1";
	case PROV_AGG_MIXED:              return "AGG_MIXED";
	case PROV_SERVER_REAL_NATIVE_TF:  return "SERVER_REAL_NATIVE_TF";
	case PROV_S1_REAL_TICK:           return "S1_REAL_TICK";
	case PROV_S1_SIMULATED:           return "S1_SIMULATED";
	default:                          return "UNKNOWN";
	}
}

namespace Prov {

void Writer::Add(int code) {
	if (!runs.IsEmpty() && runs.Top().code == code) {
		runs.Top().count++;
		return;
	}
	Run r;
	r.count = 1;
	r.code = (byte)code;
	runs.Add();
	runs.Top() = r;
}

int Writer::Rows() const {
	int n = 0;
	for (int i = 0; i < runs.GetCount(); i++)
		n += runs[i].count;
	return n;
}

bool Writer::Save(const String& cache_dir) const {
	FileOut out(AppendFileName(cache_dir, "prov.bin"));
	if (!out.IsOpen())
		return false;

	uint32 hdr[4];
	hdr[0] = PROV_MAGIC;
	hdr[1] = PROV_VERSION;
	hdr[2] = (uint32)Rows();
	hdr[3] = (uint32)runs.GetCount();
	out.Put(hdr, sizeof(hdr));

	for (int i = 0; i < runs.GetCount(); i++) {
		uint32 cnt = (uint32)runs[i].count;
		out.Put(&cnt, sizeof(cnt));
		out.Put(&runs[i].code, 1);
	}
	return true;
}

String Writer::Census() const {
	int totals[kProvCodeBuckets] = {0}; // dense codes + slack (bump together)
	long long grand = 0;
	for (int i = 0; i < runs.GetCount(); i++) {
		int c = runs[i].code;
		if (c >= 0 && c < kProvCodeBuckets)
			totals[c] += runs[i].count;
		grand += runs[i].count;
	}
	String s;
	for (int c = 0; c < kProvCodeBuckets; c++) {
		if (!totals[c])
			continue;
		if (!s.IsEmpty())
			s += " ";
		s += String(ProvCodeName(c)) + "=" + IntStr(totals[c]);
	}
	if (s.IsEmpty())
		s = "(none) rows=" + IntStr((int)grand);
	return s;
}

bool Load(const String& cache_dir, Vector<Run>& out, int& n_rows, String& census_out) {
	out.Clear();
	n_rows = 0;
	census_out.Clear();

	FileIn in(AppendFileName(cache_dir, "prov.bin"));
	if (!in.IsOpen())
		return false;

	uint32 hdr[4];
	if (in.GetSize() < sizeof(hdr) || in.Get(hdr, sizeof(hdr)) != sizeof(hdr))
		return false;
	if (hdr[0] != PROV_MAGIC || hdr[1] != PROV_VERSION)
		return false;
	if (hdr[3] > 0x1000000u) // sanity cap: a legit .hst-era buffer needs few
		return false;        // thousand runs; anything bigger is corruption

	Vector<Run>& runs = out; // fill the caller's vector directly (no SwapWith in this fork)
	int sum = 0;
	for (uint32 i = 0; i < hdr[3]; i++) {
		uint32 cnt;
		byte code;
		if (in.Get(&cnt, sizeof(cnt)) != sizeof(cnt))
			return false;
		if (in.Get(&code, 1) != 1)
			return false;
		if (cnt == 0 || cnt > 0x40000000u)
			return false;
		sum += cnt;
		runs.Add();
		runs.Top().count = (int)cnt;
		runs.Top().code = code;
	}
	if ((int)sum != (int)hdr[2]) // declared total must equal run-length sum
		return false;

	n_rows = (int)hdr[2];

	// Rebuild the census from the loaded runs (same string form as Writer).
	int totals[kProvCodeBuckets] = {0};
	for (int i = 0; i < out.GetCount(); i++) {
		int c = out[i].code;
		if (c >= 0 && c < kProvCodeBuckets)
			totals[c] += out[i].count;
	}
	bool any = false;
	for (int c = 0; c < kProvCodeBuckets; c++) {
		if (!totals[c])
			continue;
		if (any)
			census_out += " ";
		census_out += String(ProvCodeName(c)) + "=" + IntStr(totals[c]);
		any = true;
	}
	if (!any)
		census_out = "(none)";
	return true;
}

} // namespace Prov
} // namespace Overlook