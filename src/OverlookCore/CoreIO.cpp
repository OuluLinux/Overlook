#include "Overlook.h"
#include "Core.h"
#include "CacheV2.h"      // storage-v2 P3 #23: HasV2Index guard in Put()

namespace Overlook {


void CoreItem::SetInput(int input_id, int sym_id, int tf_id, CoreItem& core, int output_id) {
	InputDef& in = inputs[input_id];
	in.Add(HashSymTf(sym_id, tf_id), SourceDef(&core, output_id, sym_id, tf_id));
}









CoreIO::CoreIO() {
	serialized = true;
	sym_id = -1;
	tf_id = -1;
	factory = -1;
	hash = -1;
	#if defined flagDEBUG && defined flagSAFETYLIMITS
	read_safety_limit = 0;
	#endif
}

CoreIO::~CoreIO() {
	
}

void CoreIO::IO(const ValueBase& base) {
	if (base.data_type == ValueBase::IN_) {
		inputs.Add();
	}
	else if (base.data_type == ValueBase::INOPT_) {
		inputs.Add();
	}
	else if (base.data_type == ValueBase::OUT_) {
		Output& out = outputs.Add();
		out.buffers.SetCount(base.count);
		out.visible = base.visible;
		for(int i = 0; i < out.buffers.GetCount(); i++)
			buffers.Add(&out.buffers[i]);
	}
	else if (base.data_type == ValueBase::LBL_) {
		Label& lbl = labels.Add();
		lbl.buffers.SetCount(base.count);
	}
	else if (base.data_type == ValueBase::PERS_) {
		persistents.Add(dynamic_cast<const Persistent&>(base));
	}
	else if (base.data_type == ValueBase::INT_) {
		ArgPtr& aptr = arg_ptrs.Add();
		aptr.ptr = (int*)base.data;
		aptr.min = base.min;
		aptr.max = base.max;
	}
}

void CoreIO::RefreshBuffers() {
	buffers.SetCount(0);
	for(int j = 0; j < outputs.GetCount(); j++)
		for(int i = 0; i < outputs[j].buffers.GetCount(); i++)
			buffers.Add(&outputs[j].buffers[i]);
}

void CoreIO::SetInput(int input_id, int sym_id, int tf_id, CoreIO& core, int output_id) {
	Input& in = inputs[input_id];
	if (core.GetOutputCount()) {
		in.Add(HashSymTf(sym_id, tf_id), Source(&core, &core.GetOutput(output_id), sym_id, tf_id));
	} else {
		in.Add(HashSymTf(sym_id, tf_id), Source(&core, NULL, sym_id, tf_id));
	}
}

// Resolve an input slot to the Source that should actually serve it.
//
// Exact-key lookup (HashSymTf(sym, tf)) fails whenever the caller's identity
// differs from the key the producer was registered under -- most notably when
// a higher-timeframe core consumes the M1 DataBridge source: the source is
// stored under HashSymTf(sym, 0), while shorthand lookups computed from the
// consumer's own symbol/timeframe ask for HashSymTf(sym, H). VectorMap::Get
// would then index value[-1] (Find returns -1 on miss): Vcont.h bounds assert
// in debug builds, out-of-bounds read in release -- the crashing/empty graph
// sub-windows. When exactly one source is connected to the input, its intent
// is unambiguous regardless of which key it was stored under, so fall back to
// it instead of dereferencing garbage.
static const Source& ResolveInputSource(const Input& in, int key, int input_no) {
	int i = in.Find(key);
	if (i < 0)
		i = in.GetCount() == 1 ? 0 : -1;
	if (i < 0)
		Panic(Format("CoreIO: input %d has no source for key %d (%d connected)", input_no, key, in.GetCount()));
	return in[i];
}

ConstBuffer& CoreIO::GetInputBuffer(int input, int sym, int tf, int buffer) const {
	ASSERT(input >= 0 && input < inputs.GetCount());
	const Source& src = ResolveInputSource(inputs[input], HashSymTf(sym, tf), input);
	Output* out = src.output;
	if (!out)
		Panic(Format("CoreIO::GetInputBuffer: source on input %d has no output", input));
	if (buffer < 0) buffer += out->buffers.GetCount();
	return SafetyBuffer(out->buffers[buffer]);
}

ConstLabelSignal& CoreIO::GetInputLabel(int input, int sym, int tf, int buf) const {
	return ResolveInputSource(inputs[input], HashSymTf(sym, tf), input).core->labels[0].buffers[buf];
}

CoreIO* CoreIO::GetInputCore(int input, int sym, int tf) const {
	return ResolveInputSource(inputs[input], HashSymTf(sym, tf), input).core;
}

CoreIO* CoreIO::GetInputCore(int input) const {
	return ResolveInputSource(inputs[input], HashSymTf(this->sym_id, this->tf_id), input).core;
}

const CoreIO& CoreIO::GetInput(int input, int sym, int tf) const {
	return *ResolveInputSource(inputs[input], HashSymTf(sym, tf), input).core;
}

String CoreIO::GetCacheDirectory() {
	if (!cache_dir.IsEmpty())
		return cache_dir;
	ASSERT(factory != -1);
	int64 arghash = 0;
	Core* core = dynamic_cast<Core*>(this);
	if (core) {
		ArgChanger arg;
		arg.SetLoading();
		core->IO(arg);
		if (!arg.args.IsEmpty()) {
			CombineHash ch;
			for(int i = 0; i < arg.args.GetCount(); i++)
				ch << (int)arg.args[i] << 1;
			arghash = ch;
		}
	}
	
	String coredir = Format("%d-%d-%d-%d-", factory, sym_id, tf_id, hash) + IntStr64(arghash);
	cache_dir = AppendFileName(GetOverlookFile("corecache"), coredir);
	RealizeDirectory(cache_dir);
	return cache_dir;
}

void CoreIO::StoreCache() {
	if (!is_init) {
		LOG("warning: CoreIO::StoreCache not storing without init");
		return;
	}
	
	if (!serialized)
		return;
	
	
	{
		refresh_lock.Enter();
		
		{
			serialization_lock.Enter();
			
			try {
				String dir = GetCacheDirectory();
				String file = AppendFileName(dir, "core.bin");
				FileOut out(file);
				if (out.IsOpen()) {
					Put(out, dir, 0);
					Core* c = dynamic_cast<Core*>(this);
					if (c) {
						for(int i = 0; i < c->subcores.GetCount(); i++)
							c->subcores[i].Put(out, dir, 1+i);
					}
				}
			}
			catch(...) {
				LOG("Serialization error");
			}
			
			serialization_lock.Leave();
		}
		
		refresh_lock.Leave();
	}
}

void CoreIO::Put(Stream& out, const String& dir, int subcore_id) {
	int output_count = outputs.GetCount();
	int persistent_count = persistents.GetCount();
	int job_count = jobs.GetCount();
	
	out % output_count % persistent_count % counted % bars % labels;
	
	out % job_count;
	for(int i = 0; i < jobs.GetCount(); i++)
		out % jobs[i];
	
	for(int i = 0; i < persistents.GetCount(); i++) {
		Persistent& p = persistents[i];
		p.Serialize(out);
	}
	
	for(int i = 0; i < outputs.GetCount(); i++) {
		Output& output = outputs[i];
		out % output.phase % output.type % output.visible;
		
		for(int j = 0; j < output.buffers.GetCount(); j++) {
			Buffer& buf = output.buffers[j];

			String file = AppendFileName(dir, Format("%d-%d-%d.bin", i, j, subcore_id));

			// Storage-v2 task #23 (named refusal, D12 discipline): runtime dirty-row
			// persistence writes fixed-width f64 spans via Seek(begin*8); compressed
			// stores are variable-length blobs behind a sidecar index. Writing raw
			// spans there would corrupt the store, so refuse BY NAME and keep rows
			// RAM-resident. Proper v2 dirty-write support lands with the P3 #24
			// migration work; v2 stores do not exist on disk yet (compress_v2 gate),
			// so this guard is inert today.
			if (HasV2Index(file)) {
				ReleaseLog("COREPUT refuse v2-compressed buffer file=" + file +
				           " -- dirty persistence unsupported; rows stay RAM-resident");
				continue;
			}

			FileAppend out(file);
			if (!out.IsOpen())
				continue;

			int begin = buf.GetResetEarliestWrite();
			if (begin == INT_MAX)
				continue; // clean -- nothing to persist. (Pre-windowing this
			             // path materialized EVERY buffer on every store pass;
			             // that defeated windowed residency wholesale.)

			// Store values incrementally -- window-aware: make only the dirty
			// extent resident instead of promoting the whole buffer. Huge dirty
			// extents promote inside EnsureRange by design (they must be written
			// from RAM anyway).
			int n = buf.GetCount();
			buf.EnsureRange(begin, n > 0 ? n - 1 : begin);

			int64 add = n - begin;
			if (add > 0) {
				out.Seek((int64)begin * sizeof(double));
				out.Put(buf.DataAt(begin), (int)(add * sizeof(double)));
			}
		}
	}
	
}

void CoreIO::LoadCache() {
	if (!serialized)
		return;
	
	String dir = GetCacheDirectory();
	
	String file = AppendFileName(dir, "core.bin");
	FileIn in(file);
	if (!in.IsOpen())
		return;
	
	
	{
		refresh_lock.Enter();
		
		{
			serialization_lock.Enter();
			
			Get(in, dir, 0);
			Core* c = dynamic_cast<Core*>(this);
			if (c) {
				for(int i = 0; i < c->subcores.GetCount(); i++)
					c->subcores[i].Get(in, dir, 1+i);
			}
			
			serialization_lock.Leave();
		}
		
		refresh_lock.Leave();
	}
	
}

void CoreIO::Get(Stream& in, const String& dir, int subcore_id) {
	int output_count = 0;
	in % output_count;
	if (output_count != outputs.GetCount()) {
		LOG("CoreIO::LoadCache: error: output count mismatch");
		return;
	}

	int persistent_count = 0;
	in % persistent_count;
	if (persistent_count != persistents.GetCount()) {
		LOG("CoreIO::LoadCache: error: persistent variable count mismatch");
		return;
	}

	int counted, bars;
	in % counted % bars % labels;

	int job_count;
	in % job_count;
	if (job_count != jobs.GetCount()) {
		LOG("CoreIO::LoadCache: error: job count mismatch");
		return;
	}
	for(int i = 0; i < jobs.GetCount(); i++)
		in % jobs[i];
	
	for(int i = 0; i < persistents.GetCount(); i++) {
		Persistent& p = persistents[i];
		p.Serialize(in);
	}
	
	for(int i = 0; i < outputs.GetCount(); i++) {
		int phase, type, visible;
		in % phase % type % visible;
		
		Output& output = outputs[i];
		
		if (output.phase != phase || output.type != type || output.visible != visible) {
			LOG("CoreIO::LoadCache: error: output type mismatch");
			return;
		}

		for(int j = 0; j < output.buffers.GetCount(); j++) {
			Buffer& buf = output.buffers[j];

			// Runtime memory streaming + viewport windowing (2026-12-21): attach
			// the cache context and DEFER materialization. The row count comes
			// from a cheap file size probe (metadata truth for GetCount while
			// evicted); rows page in on first access -- whole-buffer via
			// EnsureLoaded (Begin/End/Serialize/promote paths) or span-wise via
			// EnsureRange (element-wise paint/read paths). This is what caps
			// startup residency: LoadCache reads headers only.
			String file = AppendFileName(dir, Format("%d-%d-%d.bin", i, j, subcore_id));
			buf.cache_file = file;
			FileIn probe(file);
			int count = probe.IsOpen() ? (int)(probe.GetSize() / sizeof(double)) : 0;
			// Storage-v2 task 037 ROOT CAUSE FIX (Seppo 2026-12-26): V2 stores
			// are COMPRESSED variable-length blobs -- file_size/8 there is pure
			// fiction, yet it was stamped as the metadata truth of every evicted
			// buffer ("metadata truth for GetCount while evicted" above). Observed
			// on an imported EURUSD M15 core: all five V2 columns hold 24996 rows
			// on disk (sidecar + ZCOD header agree) while the stale formula claimed
			// 3730/3635/3639/391/396 from byte sizes -- exactly filesize/8 each.
			// Consumers reading the ragged totals indexed past short buffers, hit
			// page-in refusals and painted stale/uninit doubles as wild wicks.
			// Take the authoritative sidecar total instead; on an unreadable
			// sidecar keep ZERO (an absent truth beats a fictional one). Fixed-width
			// legacy files keep the size/8 derivation -- there it IS the row count.
			if (HasV2Index(file)) {
				int64 scale;
				Vector<V2IdxEntry> entries;
				if (LoadV2Index(V2IndexPathOf(file), scale, entries)) {
					long long t = V2IndexTotalRows(entries);
					count = (t > 0 && t < INT_MAX) ? (int)t : 0;
				}
				else {
					count = 0;
					ReleaseLog("CORELOAD refuse-fictional-count sidecar unreadable file=" + file);
				}
			}
			buf.cached_rows = count;
			buf.win_base = 0;
			buf.mode = Buffer::ModeEvicted;
		}
	}
	
	this->counted = counted;
	this->bars = bars;
}


}
