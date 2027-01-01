#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_MSC_VER) || defined(__MINGW32__)
#include <malloc.h>
#endif
#if defined(__linux__) || defined(__linux) || defined(__sun__) || defined(__EMSCRIPTEN__) || defined(__NEWLIB__)
#include <alloca.h>
#endif
#define STB_VORBIS_NO_EXTERN_C
namespace hxminiaudio_vorbis
{
#include "stb_vorbis.c"
}
using namespace hxminiaudio_vorbis;
#undef L
#undef C
#undef R
#undef CHECK
#undef DECODE
#undef DECODE_RAW
#undef DECODE_VQ
#undef EOP
#undef USE_MEMORY
#undef TRUE
#undef FALSE
#define MINIAUDIO_IMPLEMENTATION
#define MA_API static
#define ma_atomic_global_lock hxminiaudio_ma_atomic_global_lock
#define ma_ios_notification_handler hxminiaudio_ios_notification_handler
#if defined(__APPLE__)
#define MA_NO_RUNTIME_LINKING
#endif
#include "miniaudio.h"
#include "hxminiaudio.h"

#include <algorithm>
#include <chrono>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "native_resampler.inl"
#include "native_codecs.inl"
#include "native_performance.inl"
#include "native_flac.inl"

namespace
{
	const int INDEX_BITS = 16;
	const int INDEX_MASK = (1 << INDEX_BITS) - 1;
	const int GENERATION_MASK = 0x7FFF;

	const ma_uint32 SCOPE_SIZE = 4096;
	const int SPECTRUM_SIZE = 2048;

	struct Tap
	{
		float scope[SCOPE_SIZE];
		std::atomic<ma_uint32> scopeWrite;
		float* ring;
		size_t ringCapacity;
		std::atomic<size_t> ringHead;
		std::atomic<size_t> ringTail;
		std::atomic<bool> recording;
		std::atomic<ma_uint64> dropped;
	};

	const ma_uint32 JOIN_FRAMES = 128;
	const ma_uint32 JOIN_CHANNELS = 2;

	struct MeterNode
	{
		ma_node_base base;
		std::atomic<float> peak;
		std::atomic<float> rms;
		Tap* tap;
		std::atomic<int> joins;
		int joinsDone;
		ma_uint32 joined;
		float last[JOIN_CHANNELS];
		float from[JOIN_CHANNELS];
	};

	std::atomic<bool> smoothSounds(true);
	std::atomic<float> leftover[JOIN_CHANNELS];
	float leftoverNow[JOIN_CHANNELS] = {0.0f, 0.0f};

	void joinFrames(MeterNode* self, float* frames, ma_uint32 count, ma_uint32 channels)
	{
		const int joins = self->joins.load(std::memory_order_acquire);
		if (joins != self->joinsDone)
		{
			self->joinsDone = joins;
			self->joined = 0;
			for (ma_uint32 c = 0; c < channels; c++) self->from[c] = self->last[c];
		}
		for (ma_uint32 i = 0; i < count && self->joined < JOIN_FRAMES; i++)
		{
			const float place = (float)++self->joined / JOIN_FRAMES;
			const float weight = place * place * (3.0f - 2.0f * place);
			float* sample = frames + (size_t)i * channels;
			for (ma_uint32 c = 0; c < channels; c++) sample[c] = self->from[c] + (sample[c] - self->from[c]) * weight;
		}
		if (count > 0)
			for (ma_uint32 c = 0; c < channels; c++) self->last[c] = frames[(size_t)(count - 1) * channels + c];
	}

	void addLeftover(float* frames, ma_uint32 count, ma_uint32 channels, ma_uint32 sampleRate)
	{
		if (channels != JOIN_CHANNELS) return;
		bool any = false;
		for (ma_uint32 c = 0; c < channels; c++)
		{
			leftoverNow[c] += leftover[c].exchange(0.0f, std::memory_order_relaxed);
			any = any || leftoverNow[c] != 0.0f;
		}
		if (!any) return;
		const float decay = std::exp(-1.0f / (sampleRate * 0.0015f));
		for (ma_uint32 i = 0; i < count; i++)
			for (ma_uint32 c = 0; c < channels; c++)
			{
				float& sample = frames[(size_t)i * channels + c];
				sample += leftoverNow[c];
				if (sample > 1.0f) sample = 1.0f;
				if (sample < -1.0f) sample = -1.0f;
				leftoverNow[c] *= decay;
			}
		for (ma_uint32 c = 0; c < channels; c++)
			if (std::fabs(leftoverNow[c]) < 1e-6f) leftoverNow[c] = 0.0f;
	}

	void tapWrite(Tap* tap, const float* frames, ma_uint32 count, ma_uint32 channels)
	{
		ma_uint32 write = tap->scopeWrite.load(std::memory_order_relaxed);
		for (ma_uint32 frame = 0; frame < count; frame++)
		{
			float sum = 0.0f;
			for (ma_uint32 c = 0; c < channels; c++) sum += frames[frame * channels + c];
			tap->scope[write] = sum / channels;
			write = (write + 1) & (SCOPE_SIZE - 1);
		}
		tap->scopeWrite.store(write, std::memory_order_release);

		if (!tap->recording.load(std::memory_order_acquire) || tap->ring == NULL) return;
		size_t samples = (size_t)count * channels;
		size_t head = tap->ringHead.load(std::memory_order_relaxed);
		size_t tail = tap->ringTail.load(std::memory_order_acquire);
		if (tap->ringCapacity - (head - tail) < samples)
		{
			tap->dropped.fetch_add(count, std::memory_order_relaxed);
			return;
		}
		for (size_t i = 0; i < samples; i++) tap->ring[(head + i) % tap->ringCapacity] = frames[i];
		tap->ringHead.store(head + samples, std::memory_order_release);
	}

	void meterProcess(ma_node* node, const float** framesIn, ma_uint32* frameCountIn, float** framesOut, ma_uint32* frameCountOut)
	{
		MeterNode* self = (MeterNode*)node;
		ma_uint32 channels = ma_node_get_output_channels(node, 0);
		ma_uint32 count = *frameCountIn < *frameCountOut ? *frameCountIn : *frameCountOut;
		const float* input = framesIn[0];
		float* output = framesOut[0];
		ma_uint32 samples = count * channels;
		float peak = 0.0f;
		double sum = 0.0;
		if (output != input) memcpy(output, input, samples * sizeof(float));
		if (channels <= JOIN_CHANNELS) joinFrames(self, output, count, channels);
		for (ma_uint32 i = 0; i < samples; i++)
		{
			float value = output[i];
			float magnitude = value < 0 ? -value : value;
			if (magnitude > peak) peak = magnitude;
			sum += (double)value * value;
		}
		float previous = self->peak.load(std::memory_order_relaxed);
		float decayed = previous * 0.85f;
		self->peak.store(peak > decayed ? peak : decayed, std::memory_order_relaxed);
		self->rms.store(samples > 0 ? (float)std::sqrt(sum / samples) : 0.0f, std::memory_order_relaxed);
		if (self->tap != NULL) tapWrite(self->tap, output, count, channels);
		*frameCountIn = count;
		*frameCountOut = count;
	}

	ma_node_vtable meterVTable = {meterProcess, NULL, 1, 1, MA_NODE_FLAG_CONTINUOUS_PROCESSING};

	const ma_uint32 REVERB_COMBS = 4;
	const ma_uint32 REVERB_ALLPASSES = 2;
	const ma_uint32 REVERB_CHANNELS = 2;
	const ma_uint32 COMB_TUNING[REVERB_COMBS] = {1116, 1188, 1277, 1356};
	const ma_uint32 ALLPASS_TUNING[REVERB_ALLPASSES] = {556, 441};
	const ma_uint32 STEREO_SPREAD = 23;

	struct Reverb
	{
		float* memory;
		float* comb[REVERB_CHANNELS][REVERB_COMBS];
		ma_uint32 combLength[REVERB_CHANNELS][REVERB_COMBS];
		ma_uint32 combCursor[REVERB_CHANNELS][REVERB_COMBS];
		float combStore[REVERB_CHANNELS][REVERB_COMBS];
		float* allpass[REVERB_CHANNELS][REVERB_ALLPASSES];
		ma_uint32 allpassLength[REVERB_CHANNELS][REVERB_ALLPASSES];
		ma_uint32 allpassCursor[REVERB_CHANNELS][REVERB_ALLPASSES];
		float feedback;
		float damping;
		float wet;
	};

	Reverb* createReverb(ma_uint32 sampleRate)
	{
		double scale = sampleRate > 0 ? sampleRate / 44100.0 : 1.0;
		size_t total = 0;
		ma_uint32 lengths[REVERB_CHANNELS][REVERB_COMBS + REVERB_ALLPASSES];
		for (ma_uint32 c = 0; c < REVERB_CHANNELS; c++)
		{
			for (ma_uint32 i = 0; i < REVERB_COMBS; i++)
			{
				lengths[c][i] = (ma_uint32)((COMB_TUNING[i] + c * STEREO_SPREAD) * scale);
				if (lengths[c][i] < 1) lengths[c][i] = 1;
				total += lengths[c][i];
			}
			for (ma_uint32 i = 0; i < REVERB_ALLPASSES; i++)
			{
				lengths[c][REVERB_COMBS + i] = (ma_uint32)((ALLPASS_TUNING[i] + c * STEREO_SPREAD) * scale);
				if (lengths[c][REVERB_COMBS + i] < 1) lengths[c][REVERB_COMBS + i] = 1;
				total += lengths[c][REVERB_COMBS + i];
			}
		}
		Reverb* reverb = (Reverb*)calloc(1, sizeof(Reverb));
		if (reverb == NULL) return NULL;
		reverb->memory = (float*)calloc(total, sizeof(float));
		if (reverb->memory == NULL)
		{
			free(reverb);
			return NULL;
		}
		float* cursor = reverb->memory;
		for (ma_uint32 c = 0; c < REVERB_CHANNELS; c++)
		{
			for (ma_uint32 i = 0; i < REVERB_COMBS; i++)
			{
				reverb->comb[c][i] = cursor;
				reverb->combLength[c][i] = lengths[c][i];
				cursor += lengths[c][i];
			}
			for (ma_uint32 i = 0; i < REVERB_ALLPASSES; i++)
			{
				reverb->allpass[c][i] = cursor;
				reverb->allpassLength[c][i] = lengths[c][REVERB_COMBS + i];
				cursor += lengths[c][REVERB_COMBS + i];
			}
		}
		return reverb;
	}

	void destroyReverb(Reverb* reverb)
	{
		if (reverb == NULL) return;
		free(reverb->memory);
		free(reverb);
	}

	float reverbSample(Reverb* reverb, ma_uint32 channel, float input)
	{
		float scaled = input * 0.015f;
		float output = 0.0f;
		for (ma_uint32 i = 0; i < REVERB_COMBS; i++)
		{
			float* line = reverb->comb[channel][i];
			ma_uint32 cursor = reverb->combCursor[channel][i];
			float value = line[cursor];
			reverb->combStore[channel][i] = value * (1.0f - reverb->damping) + reverb->combStore[channel][i] * reverb->damping;
			line[cursor] = scaled + reverb->combStore[channel][i] * reverb->feedback;
			if (++cursor >= reverb->combLength[channel][i]) cursor = 0;
			reverb->combCursor[channel][i] = cursor;
			output += value;
		}
		for (ma_uint32 i = 0; i < REVERB_ALLPASSES; i++)
		{
			float* line = reverb->allpass[channel][i];
			ma_uint32 cursor = reverb->allpassCursor[channel][i];
			float buffered = line[cursor];
			line[cursor] = output + buffered * 0.5f;
			output = buffered - output;
			if (++cursor >= reverb->allpassLength[channel][i]) cursor = 0;
			reverb->allpassCursor[channel][i] = cursor;
		}
		return output * 3.0f;
	}

	class Stretcher
	{
	public:
		Stretcher(ma_uint32 channelCount, ma_uint32 sampleRate)
		{
			channels = channelCount < 1 ? 1 : channelCount;
			rate = sampleRate < 8000 ? 8000 : sampleRate;
			sequence = (int)(rate * 0.040);
			seekWindow = (int)(rate * 0.015);
			overlap = (int)(rate * 0.008);
			if (overlap < 16) overlap = 16;
			inputCapacity = (size_t)(rate * 2);
			stretchedCapacity = (size_t)(rate * 4);
			input.assign(inputCapacity * channels, 0.0f);
			stretched.assign(stretchedCapacity * channels, 0.0f);
			middle.assign((size_t)overlap * channels, 0.0f);
			middleMono.assign((size_t)overlap, 0.0f);
			factor = 1.0;
			reset();
		}

		void reset()
		{
			inputStart = 0;
			inputFrames = 0;
			stretchedStart = 0;
			stretchedFrames = 0;
			skipFraction = 0.0;
			position = 0.0;
			first = true;
			primed = false;
			std::fill(middle.begin(), middle.end(), 0.0f);
		}

		void setFactor(double value)
		{
			factor = value < 0.25 ? 0.25 : (value > 4.0 ? 4.0 : value);
		}

		double getFactor() const
		{
			return factor;
		}

		double latencyFrames() const
		{
			return (double)inputFrames + ((double)stretchedFrames - position) / factor + overlap;
		}

		void process(const float* in, float* out, ma_uint32 count)
		{
			while (count > 1024)
			{
				processChunk(in, out, 1024);
				in += (size_t)1024 * channels;
				out += (size_t)1024 * channels;
				count -= 1024;
			}
			processChunk(in, out, count);
		}

	private:
		void processChunk(const float* in, float* out, ma_uint32 count)
		{
			push(in, count);
			if (!primed)
			{
				size_t silence = (size_t)(sequence - overlap) + (size_t)std::ceil(factor * count) + 4;
				appendSilence(silence);
				primed = true;
			}
			stretch();
			resample(out, count);
		}

		ma_uint32 channels;
		ma_uint32 rate;
		int sequence;
		int seekWindow;
		int overlap;
		size_t inputCapacity;
		size_t stretchedCapacity;
		std::vector<float> input;
		std::vector<float> stretched;
		std::vector<float> middle;
		std::vector<float> middleMono;
		size_t inputStart;
		size_t inputFrames;
		size_t stretchedStart;
		size_t stretchedFrames;
		double skipFraction;
		double position;
		double factor;
		bool first;
		bool primed;

		void compactInput()
		{
			if (inputStart == 0) return;
			memmove(input.data(), input.data() + inputStart * channels, inputFrames * channels * sizeof(float));
			inputStart = 0;
		}

		void compactStretched()
		{
			if (stretchedStart == 0) return;
			memmove(stretched.data(), stretched.data() + stretchedStart * channels, stretchedFrames * channels * sizeof(float));
			stretchedStart = 0;
		}

		void push(const float* in, ma_uint32 count)
		{
			if (inputStart + inputFrames + count > inputCapacity) compactInput();
			size_t room = inputCapacity - inputStart - inputFrames;
			size_t frames = count < room ? count : room;
			memcpy(input.data() + (inputStart + inputFrames) * channels, in, frames * channels * sizeof(float));
			inputFrames += frames;
		}

		float* appendStretched(size_t frames)
		{
			if (stretchedStart + stretchedFrames + frames > stretchedCapacity) compactStretched();
			if (stretchedStart + stretchedFrames + frames > stretchedCapacity) return NULL;
			float* target = stretched.data() + (stretchedStart + stretchedFrames) * channels;
			stretchedFrames += frames;
			return target;
		}

		void appendSilence(size_t frames)
		{
			float* target = appendStretched(frames);
			if (target != NULL) memset(target, 0, frames * channels * sizeof(float));
		}

		float mono(const float* frame) const
		{
			float sum = 0.0f;
			for (ma_uint32 c = 0; c < channels; c++) sum += frame[c];
			return sum;
		}

		double correlate(const float* base, int offset) const
		{
			double cross = 0.0;
			double energy = 1e-9;
			const float* start = base + (size_t)offset * channels;
			for (int i = 0; i < overlap; i += 2)
			{
				float value = mono(start + (size_t)i * channels);
				cross += value * middleMono[i];
				energy += value * value;
			}
			return cross / std::sqrt(energy);
		}

		int bestOffset(const float* base) const
		{
			int best = 0;
			double bestScore = -1e30;
			for (int offset = 0; offset < seekWindow; offset += 4)
			{
				double score = correlate(base, offset);
				if (score > bestScore)
				{
					bestScore = score;
					best = offset;
				}
			}
			int from = best - 3 < 0 ? 0 : best - 3;
			int to = best + 3 >= seekWindow ? seekWindow - 1 : best + 3;
			for (int offset = from; offset <= to; offset++)
			{
				double score = correlate(base, offset);
				if (score > bestScore)
				{
					bestScore = score;
					best = offset;
				}
			}
			return best;
		}

		void stretch()
		{
			double tempo = 1.0 / factor;
			double nominal = tempo * (sequence - overlap);
			int required = (int)std::ceil(nominal) + overlap;
			if (required < sequence) required = sequence;
			required += seekWindow;
			while ((int)inputFrames >= required)
			{
				const float* base = input.data() + inputStart * channels;
				int offset = 0;
				if (first)
				{
					memcpy(middle.data(), base, (size_t)overlap * channels * sizeof(float));
					first = false;
				}
				else offset = bestOffset(base);

				size_t produced = (size_t)(sequence - overlap);
				float* target = appendStretched(produced);
				if (target == NULL) break;
				const float* source = base + (size_t)offset * channels;
				for (int i = 0; i < overlap; i++)
				{
					float t = (float)i / (float)overlap;
					for (ma_uint32 c = 0; c < channels; c++)
						target[(size_t)i * channels + c] = middle[(size_t)i * channels + c] * (1.0f - t) + source[(size_t)i * channels + c] * t;
				}
				size_t straight = (size_t)(sequence - 2 * overlap);
				memcpy(target + (size_t)overlap * channels, source + (size_t)overlap * channels, straight * channels * sizeof(float));
				memcpy(middle.data(), source + (size_t)(sequence - overlap) * channels, (size_t)overlap * channels * sizeof(float));
				for (int i = 0; i < overlap; i++) middleMono[i] = mono(middle.data() + (size_t)i * channels);

				skipFraction += nominal;
				int skip = (int)skipFraction;
				skipFraction -= skip;
				if ((size_t)skip > inputFrames) skip = (int)inputFrames;
				inputStart += skip;
				inputFrames -= skip;
			}
		}

		float sampleAt(size_t frame, ma_uint32 channel) const
		{
			if (frame >= stretchedFrames) frame = stretchedFrames == 0 ? 0 : stretchedFrames - 1;
			return stretched[(stretchedStart + frame) * channels + channel];
		}

		void resample(float* out, ma_uint32 count)
		{
			ma_uint32 frame = 0;
			for (; frame < count; frame++)
			{
				size_t index = (size_t)position;
				if (index + 2 >= stretchedFrames) break;
				float t = (float)(position - (double)index);
				for (ma_uint32 c = 0; c < channels; c++)
				{
					float y0 = index > 0 ? sampleAt(index - 1, c) : sampleAt(index, c);
					float y1 = sampleAt(index, c);
					float y2 = sampleAt(index + 1, c);
					float y3 = sampleAt(index + 2, c);
					float c1 = 0.5f * (y2 - y0);
					float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
					float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
					out[(size_t)frame * channels + c] = ((c3 * t + c2) * t + c1) * t + y1;
				}
				position += factor;
			}
			if (frame < count) memset(out + (size_t)frame * channels, 0, (size_t)(count - frame) * channels * sizeof(float));
			size_t consumed = (size_t)position;
			if (consumed > 1) consumed -= 1;
			else consumed = 0;
			if (consumed > stretchedFrames) consumed = stretchedFrames;
			stretchedStart += consumed;
			stretchedFrames -= consumed;
			position -= (double)consumed;
		}
	};

	const int MAX_BANDS = 8;
	const int FX_CHANNELS = 8;
	const int PHASER_STAGES = 6;

	struct Biquad
	{
		bool on;
		int type;
		float b0;
		float b1;
		float b2;
		float a1;
		float a2;
		float z1[FX_CHANNELS];
		float z2[FX_CHANNELS];
	};

	void biquadDesign(Biquad& filter, int type, double frequency, double gainDb, double q, double sampleRate)
	{
		double nyquist = sampleRate * 0.5;
		if (frequency < 10.0) frequency = 10.0;
		if (frequency > nyquist * 0.98) frequency = nyquist * 0.98;
		if (q < 0.05) q = 0.05;
		double a = std::pow(10.0, gainDb / 40.0);
		double w0 = 2.0 * MA_PI_D * frequency / sampleRate;
		double cosine = std::cos(w0);
		double alpha = std::sin(w0) / (2.0 * q);
		double root = 2.0 * std::sqrt(a) * alpha;
		double b0 = 1.0, b1 = 0.0, b2 = 0.0, a0 = 1.0, a1 = 0.0, a2 = 0.0;
		switch (type)
		{
			case 1:
				b0 = a * ((a + 1) - (a - 1) * cosine + root);
				b1 = 2 * a * ((a - 1) - (a + 1) * cosine);
				b2 = a * ((a + 1) - (a - 1) * cosine - root);
				a0 = (a + 1) + (a - 1) * cosine + root;
				a1 = -2 * ((a - 1) + (a + 1) * cosine);
				a2 = (a + 1) + (a - 1) * cosine - root;
				break;
			case 2:
				b0 = a * ((a + 1) + (a - 1) * cosine + root);
				b1 = -2 * a * ((a - 1) + (a + 1) * cosine);
				b2 = a * ((a + 1) + (a - 1) * cosine - root);
				a0 = (a + 1) - (a - 1) * cosine + root;
				a1 = 2 * ((a - 1) - (a + 1) * cosine);
				a2 = (a + 1) - (a - 1) * cosine - root;
				break;
			case 3:
				b0 = (1 - cosine) * 0.5;
				b1 = 1 - cosine;
				b2 = (1 - cosine) * 0.5;
				a0 = 1 + alpha;
				a1 = -2 * cosine;
				a2 = 1 - alpha;
				break;
			case 4:
				b0 = (1 + cosine) * 0.5;
				b1 = -(1 + cosine);
				b2 = (1 + cosine) * 0.5;
				a0 = 1 + alpha;
				a1 = -2 * cosine;
				a2 = 1 - alpha;
				break;
			case 5:
				b0 = alpha;
				b1 = 0;
				b2 = -alpha;
				a0 = 1 + alpha;
				a1 = -2 * cosine;
				a2 = 1 - alpha;
				break;
			case 6:
				b0 = 1;
				b1 = -2 * cosine;
				b2 = 1;
				a0 = 1 + alpha;
				a1 = -2 * cosine;
				a2 = 1 - alpha;
				break;
			default:
				b0 = 1 + alpha * a;
				b1 = -2 * cosine;
				b2 = 1 - alpha * a;
				a0 = 1 + alpha / a;
				a1 = -2 * cosine;
				a2 = 1 - alpha / a;
				break;
		}
		filter.type = type;
		filter.b0 = (float)(b0 / a0);
		filter.b1 = (float)(b1 / a0);
		filter.b2 = (float)(b2 / a0);
		filter.a1 = (float)(a1 / a0);
		filter.a2 = (float)(a2 / a0);
	}

	inline float biquadRun(Biquad& filter, int channel, float input)
	{
		float output = filter.b0 * input + filter.z1[channel];
		filter.z1[channel] = filter.b1 * input - filter.a1 * output + filter.z2[channel];
		filter.z2[channel] = filter.b2 * input - filter.a2 * output;
		return output;
	}

	inline float distort(int mode, float value, float amount)
	{
		switch (mode)
		{
			case 1:
			{
				float limit = 1.0f - amount * 0.9f;
				float clipped = value > limit ? limit : (value < -limit ? -limit : value);
				return clipped / limit;
			}
			case 2:
			{
				float driven = value * (1.0f + amount * 7.0f);
				float wrapped = fmodf(driven + 1.0f, 4.0f);
				if (wrapped < 0.0f) wrapped += 4.0f;
				return 1.0f - fabsf(wrapped - 2.0f);
			}
			case 3:
			{
				float driven = value * (1.0f + amount * 20.0f);
				return driven >= 0.0f ? 1.0f - expf(-driven) : -(1.0f - expf(driven * 1.6f)) * 0.8f;
			}
			case 4:
			{
				float driven = value * (1.0f + amount * 6.0f) + 0.1f * amount;
				return tanhf(driven) - tanhf(0.1f * amount);
			}
			default:
			{
				float drive = 1.0f + amount * 9.0f;
				return tanhf(value * drive) / tanhf(drive);
			}
		}
	}

	const int GRAPHIC_BANDS = 10;
	const double GRAPHIC_FREQUENCIES[GRAPHIC_BANDS] = {31.25, 62.5, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0};
	const ma_uint32 CONVOLVER_BLOCK = 256;

	struct Convolver
	{
		ma_uint32 block;
		ma_uint32 size;
		ma_uint32 bins;
		ma_uint32 partitions;
		ma_uint32 irChannels;
		ma_uint32 cursor;
		ma_uint32 fill;
		float wet;
		float dry;
		std::vector<float> irRe;
		std::vector<float> irIm;
		std::vector<float> lineRe;
		std::vector<float> lineIm;
		std::vector<float> input[2];
		std::vector<float> output[2];
		std::vector<float> workRe;
		std::vector<float> workIm;
		std::vector<float> cosTable;
		std::vector<float> sinTable;
		std::vector<ma_uint32> reversed;
	};

	void convolverTables(Convolver* c)
	{
		ma_uint32 n = c->size;
		c->cosTable.resize(n / 2);
		c->sinTable.resize(n / 2);
		for (ma_uint32 i = 0; i < n / 2; i++)
		{
			double angle = -2.0 * MA_PI_D * i / n;
			c->cosTable[i] = (float)std::cos(angle);
			c->sinTable[i] = (float)std::sin(angle);
		}
		c->reversed.resize(n);
		ma_uint32 bits = 0;
		while ((1u << bits) < n) bits++;
		for (ma_uint32 i = 0; i < n; i++)
		{
			ma_uint32 r = 0;
			for (ma_uint32 b = 0; b < bits; b++) if (i & (1u << b)) r |= 1u << (bits - 1 - b);
			c->reversed[i] = r;
		}
	}

	void convolverFft(Convolver* c, float* re, float* im, bool inverse)
	{
		ma_uint32 n = c->size;
		for (ma_uint32 i = 0; i < n; i++)
		{
			ma_uint32 j = c->reversed[i];
			if (i < j)
			{
				float t = re[i]; re[i] = re[j]; re[j] = t;
				t = im[i]; im[i] = im[j]; im[j] = t;
			}
		}
		for (ma_uint32 length = 2; length <= n; length <<= 1)
		{
			ma_uint32 half = length >> 1;
			ma_uint32 step = n / length;
			for (ma_uint32 i = 0; i < n; i += length)
			{
				for (ma_uint32 k = 0; k < half; k++)
				{
					float wr = c->cosTable[k * step];
					float wi = inverse ? -c->sinTable[k * step] : c->sinTable[k * step];
					ma_uint32 a = i + k;
					ma_uint32 b = a + half;
					float tr = re[b] * wr - im[b] * wi;
					float ti = re[b] * wi + im[b] * wr;
					re[b] = re[a] - tr;
					im[b] = im[a] - ti;
					re[a] += tr;
					im[a] += ti;
				}
			}
		}
	}

	Convolver* createConvolver(const float* ir, ma_uint64 frames, ma_uint32 channels, float wet, float dry)
	{
		if (ir == NULL || frames == 0 || channels == 0) return NULL;
		Convolver* c = new Convolver();
		c->block = CONVOLVER_BLOCK;
		c->size = CONVOLVER_BLOCK * 2;
		c->bins = c->size / 2 + 1;
		c->irChannels = channels >= 2 ? 2 : 1;
		c->partitions = (ma_uint32)((frames + c->block - 1) / c->block);
		c->cursor = 0;
		c->fill = 0;
		c->wet = wet;
		c->dry = dry;
		convolverTables(c);
		c->workRe.assign(c->size, 0.0f);
		c->workIm.assign(c->size, 0.0f);
		c->irRe.assign((size_t)c->irChannels * c->partitions * c->bins, 0.0f);
		c->irIm.assign((size_t)c->irChannels * c->partitions * c->bins, 0.0f);
		c->lineRe.assign((size_t)2 * c->partitions * c->bins, 0.0f);
		c->lineIm.assign((size_t)2 * c->partitions * c->bins, 0.0f);
		for (int k = 0; k < 2; k++)
		{
			c->input[k].assign(c->size, 0.0f);
			c->output[k].assign(c->block, 0.0f);
		}
		double energy = 0.0;
		for (ma_uint64 i = 0; i < frames * channels; i++) energy += (double)ir[i] * ir[i];
		float scale = energy > 0 ? (float)(1.0 / std::sqrt(energy / c->irChannels)) : 1.0f;
		for (ma_uint32 ch = 0; ch < c->irChannels; ch++)
		{
			for (ma_uint32 p = 0; p < c->partitions; p++)
			{
				for (ma_uint32 i = 0; i < c->size; i++)
				{
					ma_uint64 frame = (ma_uint64)p * c->block + i;
					float value = 0.0f;
					if (i < c->block && frame < frames) value = ir[frame * channels + (ch < channels ? ch : 0)] * scale;
					c->workRe[i] = value;
					c->workIm[i] = 0.0f;
				}
				convolverFft(c, c->workRe.data(), c->workIm.data(), false);
				size_t base = ((size_t)ch * c->partitions + p) * c->bins;
				for (ma_uint32 b = 0; b < c->bins; b++)
				{
					c->irRe[base + b] = c->workRe[b];
					c->irIm[base + b] = c->workIm[b];
				}
			}
		}
		return c;
	}

	void convolverBlock(Convolver* c, ma_uint32 channel)
	{
		ma_uint32 ir = channel < c->irChannels ? channel : 0;
		float* re = c->workRe.data();
		float* im = c->workIm.data();
		for (ma_uint32 i = 0; i < c->size; i++)
		{
			re[i] = c->input[channel][i];
			im[i] = 0.0f;
		}
		convolverFft(c, re, im, false);
		size_t lineBase = (size_t)channel * c->partitions * c->bins;
		size_t slot = lineBase + (size_t)c->cursor * c->bins;
		for (ma_uint32 b = 0; b < c->bins; b++)
		{
			c->lineRe[slot + b] = re[b];
			c->lineIm[slot + b] = im[b];
			re[b] = 0.0f;
			im[b] = 0.0f;
		}
		size_t irBase = (size_t)ir * c->partitions * c->bins;
		for (ma_uint32 p = 0; p < c->partitions; p++)
		{
			ma_uint32 index = (c->cursor + c->partitions - p) % c->partitions;
			const float* xr = &c->lineRe[lineBase + (size_t)index * c->bins];
			const float* xi = &c->lineIm[lineBase + (size_t)index * c->bins];
			const float* hr = &c->irRe[irBase + (size_t)p * c->bins];
			const float* hi = &c->irIm[irBase + (size_t)p * c->bins];
			for (ma_uint32 b = 0; b < c->bins; b++)
			{
				re[b] += xr[b] * hr[b] - xi[b] * hi[b];
				im[b] += xr[b] * hi[b] + xi[b] * hr[b];
			}
		}
		for (ma_uint32 b = c->bins; b < c->size; b++)
		{
			re[b] = re[c->size - b];
			im[b] = -im[c->size - b];
		}
		convolverFft(c, re, im, true);
		float inverse = 1.0f / c->size;
		for (ma_uint32 i = 0; i < c->block; i++) c->output[channel][i] = re[c->block + i] * inverse;
	}

	void convolverRun(Convolver* c, float* output, ma_uint32 count, ma_uint32 channels)
	{
		ma_uint32 used = channels < 2 ? channels : 2;
		for (ma_uint32 frame = 0; frame < count; frame++)
		{
			float* sample = output + (size_t)frame * channels;
			for (ma_uint32 ch = 0; ch < used; ch++)
			{
				float wet = c->output[ch][c->fill];
				c->input[ch][c->block + c->fill] = sample[ch];
				sample[ch] = sample[ch] * c->dry + wet * c->wet;
			}
			c->fill++;
			if (c->fill == c->block)
			{
				for (ma_uint32 ch = 0; ch < used; ch++)
				{
					convolverBlock(c, ch);
					memmove(c->input[ch].data(), c->input[ch].data() + c->block, c->block * sizeof(float));
				}
				c->cursor = (c->cursor + 1) % c->partitions;
				c->fill = 0;
			}
		}
	}

}

#include "native_output.inl"

namespace
{
	struct EffectNode
	{
		ma_node_base base;
		std::atomic_flag busy;
		ma_uint32 channels;
		ma_uint32 sampleRate;
		ma_lpf lpf;
		ma_hpf hpf;
		bool lpfReady;
		bool hpfReady;
		bool lpfOn;
		bool hpfOn;
		float* echo;
		ma_uint32 echoFrames;
		ma_uint32 echoCursor;
		float echoFeedback;
		float echoWet;
		float gain;
		ma_loshelf2 eqLow;
		ma_peak2 eqMid;
		ma_hishelf2 eqHigh;
		bool eqReady;
		bool eqOn;
		Reverb* reverb;
		float drive;
		float crushStep;
		ma_uint32 crushRate;
		ma_uint32 crushCounter;
		float crushHold[8];
		bool compOn;
		float compThreshold;
		float compRatio;
		float compKnee;
		float compMakeup;
		float compAttack;
		float compRelease;
		float compEnvelope;
		bool limitOn;
		float limitCeiling;
		float limitRelease;
		float limitGain;
		std::atomic<float> reduction;
		float* chorus;
		ma_uint32 chorusFrames;
		ma_uint32 chorusCursor;
		float chorusRate;
		float chorusDepth;
		float chorusDelay;
		float chorusFeedback;
		float chorusMix;
		double chorusPhase;
		float tremoloRate;
		float tremoloDepth;
		double tremoloPhase;
		float width;
		float centerCut;
		Biquad centerLow;
		Biquad centerHigh;
		Biquad bands[MAX_BANDS];
		bool bandsOn;
		bool gateOn;
		float gateThreshold;
		float gateFloor;
		float gateAttack;
		float gateRelease;
		ma_uint32 gateHold;
		ma_uint32 gateHoldLeft;
		float gateGain;
		int distortMode;
		float distortAmount;
		float distortMix;
		Stretcher* pitch;
		float pitchFactor;
		float panRate;
		float panDepth;
		double panPhase;
		float phaserRate;
		float phaserDepth;
		float phaserFeedback;
		float phaserMix;
		float phaserBase;
		double phaserPhase;
		float phaserZ[FX_CHANNELS][PHASER_STAGES];
		float phaserLast[FX_CHANNELS];
		float phaserCoefficient;
		ma_uint32 phaserCounter;
		Convolver* convolver;
		Biquad graphic[GRAPHIC_BANDS];
		bool graphicOn;
		LookLimiter* look;
		VirtualBass* virtualBass;
		Crossfeed* crossfeed;
		Orbit* orbit;
		bool active;
	};

	const ma_uint32 CHORUS_MAX_MILLISECONDS = 80;

	inline float decibelsToGain(float db)
	{
		return powf(10.0f, db / 20.0f);
	}

	inline float gainToDecibels(float gain)
	{
		return 20.0f * log10f(gain > 1e-9f ? gain : 1e-9f);
	}

	inline float timeCoefficient(float milliseconds, ma_uint32 sampleRate)
	{
		if (milliseconds <= 0.0f || sampleRate == 0) return 0.0f;
		return expf(-1.0f / (milliseconds * 0.001f * (float)sampleRate));
	}

	float compressorCurve(float inputDb, float threshold, float ratio, float knee)
	{
		float over = inputDb - threshold;
		if (knee > 0.0f && 2.0f * fabsf(over) <= knee)
		{
			float x = over + knee * 0.5f;
			return inputDb + (1.0f / ratio - 1.0f) * x * x / (2.0f * knee);
		}
		if (over <= 0.0f) return inputDb;
		return threshold + over / ratio;
	}

	void applyEffects(EffectNode* self, float* output, ma_uint32 count)
	{
		ma_uint32 channels = self->channels;
		ma_uint32 samples = count * channels;
		ma_uint32 fxChannels = channels < (ma_uint32)FX_CHANNELS ? channels : (ma_uint32)FX_CHANNELS;

		if (self->gateOn)
		{
			for (ma_uint32 frame = 0; frame < count; frame++)
			{
				float* sample = output + (size_t)frame * channels;
				float peak = 0.0f;
				for (ma_uint32 c = 0; c < channels; c++)
				{
					float value = fabsf(sample[c]);
					if (value > peak) peak = value;
				}
				float target;
				if (peak >= self->gateThreshold)
				{
					self->gateHoldLeft = self->gateHold;
					target = 1.0f;
				}
				else if (self->gateHoldLeft > 0)
				{
					self->gateHoldLeft--;
					target = 1.0f;
				}
				else target = self->gateFloor;
				float coefficient = target > self->gateGain ? self->gateAttack : self->gateRelease;
				self->gateGain = coefficient * self->gateGain + (1.0f - coefficient) * target;
				for (ma_uint32 c = 0; c < channels; c++)
					sample[c] *= self->gateGain;
			}
		}

		if (self->hpfOn && self->hpfReady) ma_hpf_process_pcm_frames(&self->hpf, output, output, count);
		if (self->lpfOn && self->lpfReady) ma_lpf_process_pcm_frames(&self->lpf, output, output, count);

		if (self->eqOn && self->eqReady)
		{
			ma_loshelf2_process_pcm_frames(&self->eqLow, output, output, count);
			ma_peak2_process_pcm_frames(&self->eqMid, output, output, count);
			ma_hishelf2_process_pcm_frames(&self->eqHigh, output, output, count);
		}

		if (self->graphicOn) biquadCascade(self->graphic, GRAPHIC_BANDS, output, count, channels, fxChannels);
		if (self->bandsOn) biquadCascade(self->bands, MAX_BANDS, output, count, channels, fxChannels);

		if (self->virtualBass != NULL) virtualBassRun(*self->virtualBass, output, count, channels);

		if (self->compOn)
		{
			float peakReduction = 0.0f;
			for (ma_uint32 frame = 0; frame < count; frame++)
			{
				float* sample = output + (size_t)frame * channels;
				float peak = 0.0f;
				for (ma_uint32 c = 0; c < channels; c++)
				{
					float value = fabsf(sample[c]);
					if (value > peak) peak = value;
				}
				float inputDb = quickDecibels(peak);
				float target = compressorCurve(inputDb, self->compThreshold, self->compRatio, self->compKnee) - inputDb;
				float coefficient = target < self->compEnvelope ? self->compAttack : self->compRelease;
				self->compEnvelope = coefficient * self->compEnvelope + (1.0f - coefficient) * target;
				float gain = quickGain(self->compEnvelope + self->compMakeup);
				for (ma_uint32 c = 0; c < channels; c++)
					sample[c] *= gain;
				if (self->compEnvelope < peakReduction) peakReduction = self->compEnvelope;
			}
			self->reduction.store(peakReduction, std::memory_order_relaxed);
		}

		if (self->drive > 0.0f)
		{
			float amount = 1.0f + self->drive * 9.0f;
			float normal = 1.0f / tanhf(amount);
			for (ma_uint32 i = 0; i < samples; i++)
				output[i] = tanhf(output[i] * amount) * normal;
		}

		if (self->distortAmount > 0.0f && self->distortMix > 0.0f)
		{
			int mode = self->distortMode;
			float amount = self->distortAmount;
			float mix = self->distortMix;
			for (ma_uint32 i = 0; i < samples; i++)
			{
				float dry = output[i];
				output[i] = dry + (distort(mode, dry, amount) - dry) * mix;
			}
		}

		if (self->crushStep > 0.0f || self->crushRate > 1)
		{
			ma_uint32 heldChannels = channels < 8 ? channels : 8;
			for (ma_uint32 frame = 0; frame < count; frame++)
			{
				float* sample = output + (size_t)frame * channels;
				if (self->crushCounter == 0)
				{
					for (ma_uint32 c = 0; c < heldChannels; c++)
					{
						float value = sample[c];
						if (self->crushStep > 0.0f) value = roundf(value * self->crushStep) / self->crushStep;
						self->crushHold[c] = value;
					}
				}
				for (ma_uint32 c = 0; c < heldChannels; c++)
					sample[c] = self->crushHold[c];
				self->crushCounter++;
				if (self->crushCounter >= (self->crushRate > 1 ? self->crushRate : 1)) self->crushCounter = 0;
			}
		}

		if (self->pitch != NULL && self->pitchFactor != 1.0f)
			self->pitch->process(output, output, count);

		if (self->chorus != NULL && self->chorusMix > 0.0f && self->chorusFrames > 1)
		{
			float rateStep = (float)(2.0 * MA_PI_D * self->chorusRate / (double)self->sampleRate);
			float framesPerMs = (float)self->sampleRate * 0.001f;
			for (ma_uint32 frame = 0; frame < count; frame++)
			{
				float* sample = output + (size_t)frame * channels;
				float* line = self->chorus + (size_t)self->chorusCursor * channels;
				for (ma_uint32 c = 0; c < channels; c++)
				{
					double phase = self->chorusPhase + (c % 2 == 1 ? MA_PI_D * 0.5 : 0.0);
					float modulation = 0.5f + 0.5f * (float)sin(phase);
					float delay = (self->chorusDelay + self->chorusDepth * modulation) * framesPerMs;
					if (delay < 1.0f) delay = 1.0f;
					if (delay > (float)(self->chorusFrames - 2)) delay = (float)(self->chorusFrames - 2);
					float read = (float)self->chorusCursor - delay;
					while (read < 0.0f) read += (float)self->chorusFrames;
					ma_uint32 index = (ma_uint32)read;
					float fraction = read - (float)index;
					ma_uint32 next = index + 1 >= self->chorusFrames ? 0 : index + 1;
					float delayed = self->chorus[(size_t)index * channels + c] * (1.0f - fraction) + self->chorus[(size_t)next * channels + c] * fraction;
					float input = sample[c];
					line[c] = input + delayed * self->chorusFeedback;
					sample[c] = input * (1.0f - self->chorusMix * 0.5f) + delayed * self->chorusMix;
				}
				self->chorusPhase += rateStep;
				if (self->chorusPhase > 2.0 * MA_PI_D) self->chorusPhase -= 2.0 * MA_PI_D;
				if (++self->chorusCursor >= self->chorusFrames) self->chorusCursor = 0;
			}
		}

		if (self->tremoloDepth > 0.0f && self->tremoloRate > 0.0f)
		{
			double step = 2.0 * MA_PI_D * self->tremoloRate / (double)self->sampleRate;
			for (ma_uint32 frame = 0; frame < count; frame++)
			{
				float gain = 1.0f - self->tremoloDepth * (0.5f + 0.5f * (float)sin(self->tremoloPhase));
				float* sample = output + (size_t)frame * channels;
				for (ma_uint32 c = 0; c < channels; c++)
					sample[c] *= gain;
				self->tremoloPhase += step;
				if (self->tremoloPhase > 2.0 * MA_PI_D) self->tremoloPhase -= 2.0 * MA_PI_D;
			}
		}

		if (self->phaserMix > 0.0f && self->phaserRate > 0.0f)
		{
			double step = 2.0 * MA_PI_D * self->phaserRate / (double)self->sampleRate;
			for (ma_uint32 frame = 0; frame < count; frame++)
			{
				if (self->phaserCounter == 0)
				{
					float sweep = 0.5f + 0.5f * (float)sin(self->phaserPhase);
					float frequency = self->phaserBase * powf(2.0f, sweep * self->phaserDepth * 5.0f);
					float limit = (float)self->sampleRate * 0.45f;
					if (frequency > limit) frequency = limit;
					float t = tanf((float)MA_PI_D * frequency / (float)self->sampleRate);
					self->phaserCoefficient = (t - 1.0f) / (t + 1.0f);
				}
				self->phaserCounter = (self->phaserCounter + 1) & 15;
				self->phaserPhase += step;
				if (self->phaserPhase > 2.0 * MA_PI_D) self->phaserPhase -= 2.0 * MA_PI_D;
				float a = self->phaserCoefficient;
				float* sample = output + (size_t)frame * channels;
				for (ma_uint32 c = 0; c < fxChannels; c++)
				{
					float value = sample[c] + self->phaserLast[c] * self->phaserFeedback;
					for (int stage = 0; stage < PHASER_STAGES; stage++)
					{
						float filtered = a * value + self->phaserZ[c][stage];
						self->phaserZ[c][stage] = value - a * filtered;
						value = filtered;
					}
					self->phaserLast[c] = value;
					sample[c] = sample[c] * (1.0f - self->phaserMix * 0.5f) + value * self->phaserMix * 0.5f;
				}
			}
		}

		if (self->panDepth > 0.0f && self->panRate > 0.0f && channels == 2)
		{
			double step = 2.0 * MA_PI_D * self->panRate / (double)self->sampleRate;
			for (ma_uint32 frame = 0; frame < count; frame++)
			{
				float position = (float)sin(self->panPhase) * self->panDepth;
				float angle = (position + 1.0f) * 0.25f * (float)MA_PI_D;
				float* sample = output + (size_t)frame * 2;
				sample[0] *= cosf(angle) * 1.41421356f;
				sample[1] *= sinf(angle) * 1.41421356f;
				self->panPhase += step;
				if (self->panPhase > 2.0 * MA_PI_D) self->panPhase -= 2.0 * MA_PI_D;
			}
		}

		if (self->reverb != NULL && self->reverb->wet > 0.0f)
		{
			Reverb* reverb = self->reverb;
			ma_uint32 reverbChannels = channels < REVERB_CHANNELS ? channels : REVERB_CHANNELS;
			for (ma_uint32 frame = 0; frame < count; frame++)
			{
				float* sample = output + (size_t)frame * channels;
				for (ma_uint32 c = 0; c < reverbChannels; c++)
					sample[c] += reverbSample(reverb, c, sample[c]) * reverb->wet;
			}
		}

		if (self->echo != NULL && self->echoFrames > 0)
		{
			float feedback = self->echoFeedback;
			float wet = self->echoWet;
			for (ma_uint32 frame = 0; frame < count; frame++)
			{
				float* line = self->echo + (size_t)self->echoCursor * channels;
				float* sample = output + (size_t)frame * channels;
				for (ma_uint32 c = 0; c < channels; c++)
				{
					float delayed = line[c];
					float input = sample[c];
					line[c] = input + delayed * feedback;
					sample[c] = input + delayed * wet;
				}
				self->echoCursor++;
				if (self->echoCursor >= self->echoFrames) self->echoCursor = 0;
			}
		}

		if (self->width != 1.0f && channels == 2)
		{
			for (ma_uint32 frame = 0; frame < count; frame++)
			{
				float* sample = output + (size_t)frame * 2;
				float midValue = (sample[0] + sample[1]) * 0.5f;
				float side = (sample[0] - sample[1]) * 0.5f * self->width;
				sample[0] = midValue + side;
				sample[1] = midValue - side;
			}
		}

		if (self->centerCut > 0.0f && channels == 2)
		{
			for (ma_uint32 frame = 0; frame < count; frame++)
			{
				float* sample = output + (size_t)frame * 2;
				const float center = (sample[0] + sample[1]) * 0.5f;
				const float kept = biquadRun(self->centerLow, 0, center) + biquadRun(self->centerHigh, 0, center);
				const float change = (kept - center) * self->centerCut;
				sample[0] += change;
				sample[1] += change;
			}
		}

		if (self->convolver != NULL) convolverRun(self->convolver, output, count, channels);

		if (channels == 2 && self->orbit != NULL) orbitRun(*self->orbit, output, count, self->sampleRate);
		if (channels == 2 && self->crossfeed != NULL) crossfeedRun(*self->crossfeed, output, count);

		if (self->gain != 1.0f)
			for (ma_uint32 i = 0; i < samples; i++)
				output[i] *= self->gain;

		if (self->look != NULL)
		{
			float limited = gainToDecibels(runLookLimiter(self->look, output, count));
			if (!self->compOn || limited < self->reduction.load(std::memory_order_relaxed)) self->reduction.store(limited, std::memory_order_relaxed);
		}

		if (self->limitOn)
		{
			float least = 1.0f;
			for (ma_uint32 frame = 0; frame < count; frame++)
			{
				float* sample = output + (size_t)frame * channels;
				float peak = 0.0f;
				for (ma_uint32 c = 0; c < channels; c++)
				{
					float value = fabsf(sample[c]);
					if (value > peak) peak = value;
				}
				float target = peak > self->limitCeiling ? self->limitCeiling / peak : 1.0f;
				if (target < self->limitGain) self->limitGain = target;
				else self->limitGain = self->limitRelease * self->limitGain + (1.0f - self->limitRelease) * target;
				for (ma_uint32 c = 0; c < channels; c++)
				{
					float value = sample[c] * self->limitGain;
					if (value > self->limitCeiling) value = self->limitCeiling;
					else if (value < -self->limitCeiling) value = -self->limitCeiling;
					sample[c] = value;
				}
				if (self->limitGain < least) least = self->limitGain;
			}
			float limited = gainToDecibels(least);
			if (!self->compOn || limited < self->reduction.load(std::memory_order_relaxed)) self->reduction.store(limited, std::memory_order_relaxed);
		}

	}

	void effectProcess(ma_node* node, const float** framesIn, ma_uint32* frameCountIn, float** framesOut, ma_uint32* frameCountOut)
	{
		EffectNode* self = (EffectNode*)node;
		ma_uint32 count = *frameCountIn < *frameCountOut ? *frameCountIn : *frameCountOut;
		float* output = framesOut[0];
		memcpy(output, framesIn[0], (size_t)count * self->channels * sizeof(float));
		*frameCountIn = count;
		*frameCountOut = count;

		if (self->busy.test_and_set(std::memory_order_acquire)) return;
		applyEffects(self, output, count);
		self->busy.clear(std::memory_order_release);
	}

	ma_node_vtable effectVTable = {effectProcess, NULL, 1, 1, MA_NODE_FLAG_CONTINUOUS_PROCESSING};

	struct StretchNode
	{
		ma_node_base base;
		Stretcher* stretcher;
		std::atomic<double> factor;
		std::atomic<bool> resetRequested;
		std::atomic<double> latency;
		bool bypassed;
	};

	void stretchProcess(ma_node* node, const float** framesIn, ma_uint32* frameCountIn, float** framesOut, ma_uint32* frameCountOut)
	{
		StretchNode* self = (StretchNode*)node;
		ma_uint32 channels = ma_node_get_output_channels(node, 0);
		ma_uint32 count = *frameCountIn < *frameCountOut ? *frameCountIn : *frameCountOut;
		*frameCountIn = count;
		*frameCountOut = count;
		double factor = self->factor.load(std::memory_order_relaxed);
		bool reset = self->resetRequested.exchange(false, std::memory_order_acq_rel);
		if (fabs(factor - 1.0) < 1e-4)
		{
			memcpy(framesOut[0], framesIn[0], (size_t)count * channels * sizeof(float));
			if (!self->bypassed) self->stretcher->reset();
			self->bypassed = true;
			self->latency.store(0.0, std::memory_order_relaxed);
			return;
		}
		if (reset || self->bypassed) self->stretcher->reset();
		self->bypassed = false;
		self->stretcher->setFactor(factor);
		self->stretcher->process(framesIn[0], framesOut[0], count);
		self->latency.store(self->stretcher->latencyFrames(), std::memory_order_relaxed);
	}

	ma_node_vtable stretchVTable = {stretchProcess, NULL, 1, 1, 0};

	struct PushStream
	{
		ma_data_source_base base;
		ma_pcm_rb ring;
		ma_uint32 channels;
		ma_uint32 sampleRate;
		std::atomic<ma_uint64> cursor;
		std::atomic<int> underruns;
		std::atomic<bool> clearRequested;
		bool starving;
		bool fed;
	};

	ma_result pushRead(ma_data_source* source, void* framesOut, ma_uint64 frameCount, ma_uint64* framesRead)
	{
		PushStream* self = (PushStream*)source;
		float* out = (float*)framesOut;
		ma_uint64 done = 0;
		if (self->clearRequested.exchange(false, std::memory_order_acq_rel))
		{
			ma_uint32 available = ma_pcm_rb_available_read(&self->ring);
			ma_pcm_rb_seek_read(&self->ring, available);
			self->fed = false;
		}
		while (done < frameCount)
		{
			ma_uint32 chunk = (ma_uint32)(frameCount - done > 0xFFFFFFFF ? 0xFFFFFFFF : frameCount - done);
			void* buffer = NULL;
			if (ma_pcm_rb_acquire_read(&self->ring, &chunk, &buffer) != MA_SUCCESS || chunk == 0) break;
			memcpy(out + done * self->channels, buffer, (size_t)chunk * self->channels * sizeof(float));
			ma_pcm_rb_commit_read(&self->ring, chunk);
			done += chunk;
		}
		if (done > 0)
		{
			self->starving = false;
			self->fed = true;
		}
		if (done < frameCount)
		{
			memset(out + done * self->channels, 0, (size_t)(frameCount - done) * self->channels * sizeof(float));
			if (self->fed && !self->starving) self->underruns.fetch_add(1, std::memory_order_relaxed);
			self->starving = true;
		}
		self->cursor.fetch_add(done, std::memory_order_relaxed);
		if (framesRead != NULL) *framesRead = frameCount;
		return MA_SUCCESS;
	}

	ma_result pushSeek(ma_data_source* source, ma_uint64 frameIndex)
	{
		(void)source;
		(void)frameIndex;
		return MA_NOT_IMPLEMENTED;
	}

	ma_result pushFormat(ma_data_source* source, ma_format* format, ma_uint32* channels, ma_uint32* sampleRate, ma_channel* channelMap, size_t channelMapCap)
	{
		PushStream* self = (PushStream*)source;
		if (format != NULL) *format = ma_format_f32;
		if (channels != NULL) *channels = self->channels;
		if (sampleRate != NULL) *sampleRate = self->sampleRate;
		if (channelMap != NULL) ma_channel_map_init_standard(ma_standard_channel_map_default, channelMap, channelMapCap, self->channels);
		return MA_SUCCESS;
	}

	ma_result pushCursor(ma_data_source* source, ma_uint64* cursor)
	{
		*cursor = ((PushStream*)source)->cursor.load(std::memory_order_relaxed);
		return MA_SUCCESS;
	}

	ma_result pushLength(ma_data_source* source, ma_uint64* length)
	{
		(void)source;
		*length = 0;
		return MA_NOT_IMPLEMENTED;
	}

	ma_data_source_vtable pushVTable = {pushRead, pushSeek, pushFormat, pushCursor, pushLength, NULL, 0};

	struct Group
	{
		ma_sound_group group;
		EffectNode effects;
		bool hasEffects;
		int generation;
	};

	struct Sound
	{
		ma_sound sound;
		ma_decoder decoder;
		ma_audio_buffer_ref bufferRef;
		ma_waveform waveform;
		ma_noise noise;
		MeterNode meter;
		StretchNode* stretch;
		PushStream* push;
		float userPitch;
		float speed;
		float shift;
		bool keepPitch;
		unsigned char* memory;
		size_t memorySize;
		void* pcm;
		ma_format pcmFormat;
		ma_uint64 pcmFrames;
		ma_uint32 pcmChannels;
		bool hasDecoder;
		bool hasBufferRef;
		bool hasWaveform;
		bool hasNoise;
		bool hasMeter;
		bool autoRelease;
		int parent;
		int maxVoices;
		unsigned long long order;
		int generation;
		int group;
	};

	unsigned long long playOrder = 0;

	ma_context context;
	ma_device device;
	ma_engine engine;
	MeterNode masterMeter;
	Tap masterTap;
	AudioWriter encoder;
	bool encoderActive = false;
	ma_uint64 recordedFrames = 0;
	std::vector<short> recordScratch;
	int selectedDevice = -1;
	int devicePeriod = 0;
	bool deviceLowLatency = true;
	std::atomic<int> deviceChanges(0);
	std::atomic<bool> interruptedNow(false);
	std::atomic<int> interruptionCount(0);
	std::atomic<double> routeLatency(0.0);
	EffectNode masterEffects;
	bool masterEffectsActive = false;
	bool contextActive = false;
	bool deviceActive = false;
	bool engineActive = false;
	bool masterMeterActive = false;
	bool suspended = false;
	std::atomic<bool> restartRequested(false);
	std::vector<Sound*> sounds;
	std::vector<int> soundGenerations;
	std::vector<Group*> groups;
	std::vector<int> groupGenerations;
	std::recursive_mutex lock;

	int makeHandle(int index, int generation)
	{
		return ((generation & GENERATION_MASK) << INDEX_BITS) | (index & INDEX_MASK);
	}

	Sound* findSound(int id)
	{
		if (id < 0) return NULL;
		int index = id & INDEX_MASK;
		int generation = (id >> INDEX_BITS) & GENERATION_MASK;
		if (index >= (int)sounds.size()) return NULL;
		Sound* sound = sounds[index];
		return sound != NULL && sound->generation == generation ? sound : NULL;
	}

	Group* findGroup(int id)
	{
		if (id < 0) return NULL;
		int index = id & INDEX_MASK;
		int generation = (id >> INDEX_BITS) & GENERATION_MASK;
		if (index >= (int)groups.size()) return NULL;
		Group* group = groups[index];
		return group != NULL && group->generation == generation ? group : NULL;
	}

	int storeSound(Sound* sound)
	{
		size_t index = sounds.size();
		for (size_t i = 0; i < sounds.size(); i++)
		{
			if (sounds[i] == NULL)
			{
				index = i;
				break;
			}
		}
		if (index == sounds.size())
		{
			if ((int)index > INDEX_MASK) return -1;
			sounds.push_back(NULL);
			soundGenerations.push_back(0);
		}
		soundGenerations[index] = (soundGenerations[index] + 1) & GENERATION_MASK;
		sound->generation = soundGenerations[index];
		sounds[index] = sound;
		return makeHandle((int)index, sound->generation);
	}

	int storeGroup(Group* group)
	{
		size_t index = groups.size();
		for (size_t i = 0; i < groups.size(); i++)
		{
			if (groups[i] == NULL)
			{
				index = i;
				break;
			}
		}
		if (index == groups.size())
		{
			if ((int)index > INDEX_MASK) return -1;
			groups.push_back(NULL);
			groupGenerations.push_back(0);
		}
		groupGenerations[index] = (groupGenerations[index] + 1) & GENERATION_MASK;
		group->generation = groupGenerations[index];
		groups[index] = group;
		return makeHandle((int)index, group->generation);
	}

	ma_node* rootOutput()
	{
		if (masterEffectsActive) return (ma_node*)&masterEffects;
		if (masterMeterActive) return (ma_node*)&masterMeter;
		return ma_engine_get_endpoint(&engine);
	}

	ma_node* outputFor(int groupId)
	{
		Group* group = findGroup(groupId);
		if (group != NULL) return (ma_node*)&group->group;
		return rootOutput();
	}

	void resetEffects(EffectNode* effects, ma_uint32 channels, ma_uint32 sampleRate)
	{
		effects->busy.clear();
		effects->channels = channels;
		effects->sampleRate = sampleRate;
		effects->lpfReady = false;
		effects->hpfReady = false;
		effects->lpfOn = false;
		effects->hpfOn = false;
		effects->echo = NULL;
		effects->echoFrames = 0;
		effects->echoCursor = 0;
		effects->echoFeedback = 0.0f;
		effects->echoWet = 0.0f;
		effects->gain = 1.0f;
		effects->eqReady = false;
		effects->eqOn = false;
		effects->reverb = NULL;
		effects->drive = 0.0f;
		effects->crushStep = 0.0f;
		effects->crushRate = 1;
		effects->crushCounter = 0;
		memset(effects->crushHold, 0, sizeof(effects->crushHold));
		effects->compOn = false;
		effects->compThreshold = 0.0f;
		effects->compRatio = 1.0f;
		effects->compKnee = 0.0f;
		effects->compMakeup = 0.0f;
		effects->compAttack = 0.0f;
		effects->compRelease = 0.0f;
		effects->compEnvelope = 0.0f;
		effects->limitOn = false;
		effects->limitCeiling = 1.0f;
		effects->limitRelease = 0.0f;
		effects->limitGain = 1.0f;
		effects->reduction.store(0.0f);
		effects->chorus = NULL;
		effects->chorusFrames = 0;
		effects->chorusCursor = 0;
		effects->chorusRate = 0.0f;
		effects->chorusDepth = 0.0f;
		effects->chorusDelay = 0.0f;
		effects->chorusFeedback = 0.0f;
		effects->chorusMix = 0.0f;
		effects->chorusPhase = 0.0;
		effects->tremoloRate = 0.0f;
		effects->tremoloDepth = 0.0f;
		effects->tremoloPhase = 0.0;
		effects->width = 1.0f;
		effects->centerCut = 0.0f;
		memset(&effects->centerLow, 0, sizeof(effects->centerLow));
		memset(&effects->centerHigh, 0, sizeof(effects->centerHigh));
		memset(effects->bands, 0, sizeof(effects->bands));
		effects->bandsOn = false;
		effects->gateOn = false;
		effects->gateThreshold = 0.0f;
		effects->gateFloor = 0.0f;
		effects->gateAttack = 0.0f;
		effects->gateRelease = 0.0f;
		effects->gateHold = 0;
		effects->gateHoldLeft = 0;
		effects->gateGain = 1.0f;
		effects->distortMode = 0;
		effects->distortAmount = 0.0f;
		effects->distortMix = 0.0f;
		effects->pitch = NULL;
		effects->pitchFactor = 1.0f;
		effects->convolver = NULL;
		memset(effects->graphic, 0, sizeof(effects->graphic));
		effects->graphicOn = false;
		effects->look = NULL;
		effects->virtualBass = NULL;
		effects->crossfeed = NULL;
		effects->orbit = NULL;
		effects->panRate = 0.0f;
		effects->panDepth = 0.0f;
		effects->panPhase = 0.0;
		effects->phaserRate = 0.0f;
		effects->phaserDepth = 0.0f;
		effects->phaserFeedback = 0.0f;
		effects->phaserMix = 0.0f;
		effects->phaserBase = 200.0f;
		effects->phaserPhase = 0.0;
		memset(effects->phaserZ, 0, sizeof(effects->phaserZ));
		memset(effects->phaserLast, 0, sizeof(effects->phaserLast));
		effects->phaserCoefficient = 0.0f;
		effects->phaserCounter = 0;
		effects->active = false;
	}

	bool initEffects(EffectNode* effects, ma_node* output)
	{
		ma_uint32 channels = ma_engine_get_channels(&engine);
		ma_node_config config = ma_node_config_init();
		config.vtable = &effectVTable;
		config.pInputChannels = &channels;
		config.pOutputChannels = &channels;
		resetEffects(effects, channels, ma_engine_get_sample_rate(&engine));
		if (ma_node_init(ma_engine_get_node_graph(&engine), &config, NULL, effects) != MA_SUCCESS) return false;
		ma_node_attach_output_bus(effects, 0, output, 0);
		effects->active = true;
		return true;
	}

	void lockEffects(EffectNode* effects)
	{
		while (effects->busy.test_and_set(std::memory_order_acquire)) {}
	}

	void unlockEffects(EffectNode* effects)
	{
		effects->busy.clear(std::memory_order_release);
	}

	void freeEffects(EffectNode* effects)
	{
		if (effects->lpfReady) ma_lpf_uninit(&effects->lpf, NULL);
		if (effects->hpfReady) ma_hpf_uninit(&effects->hpf, NULL);
		if (effects->echo != NULL) free(effects->echo);
		effects->echo = NULL;
		if (effects->chorus != NULL) free(effects->chorus);
		effects->chorus = NULL;
		if (effects->eqReady)
		{
			ma_loshelf2_uninit(&effects->eqLow, NULL);
			ma_peak2_uninit(&effects->eqMid, NULL);
			ma_hishelf2_uninit(&effects->eqHigh, NULL);
		}
		effects->eqReady = false;
		effects->eqOn = false;
		destroyReverb(effects->reverb);
		effects->reverb = NULL;
		delete effects->pitch;
		effects->pitch = NULL;
		delete effects->convolver;
		effects->convolver = NULL;
		delete effects->look;
		effects->look = NULL;
		delete effects->virtualBass;
		effects->virtualBass = NULL;
		delete effects->crossfeed;
		effects->crossfeed = NULL;
		delete effects->orbit;
		effects->orbit = NULL;
		effects->lpfReady = false;
		effects->hpfReady = false;
		effects->active = false;
	}

	void uninitEffects(EffectNode* effects)
	{
		if (!effects->active) return;
		ma_node_uninit(effects, NULL);
		freeEffects(effects);
	}

	EffectNode* findChainEffects(int id);

	EffectNode* findEffects(int groupId)
	{
		if (groupId < -1) return findChainEffects(groupId);
		if (groupId < 0) return masterEffectsActive ? &masterEffects : NULL;
		Group* group = findGroup(groupId);
		return group != NULL && group->hasEffects ? &group->effects : NULL;
	}

	bool initMeter(MeterNode* meter, ma_node* output)
	{
		ma_uint32 channels = ma_engine_get_channels(&engine);
		ma_node_config config = ma_node_config_init();
		config.vtable = &meterVTable;
		config.pInputChannels = &channels;
		config.pOutputChannels = &channels;
		meter->peak.store(0.0f);
		meter->rms.store(0.0f);
		meter->tap = NULL;
		meter->joins.store(0);
		meter->joinsDone = 0;
		meter->joined = JOIN_FRAMES;
		for (ma_uint32 c = 0; c < JOIN_CHANNELS; c++) meter->last[c] = meter->from[c] = 0.0f;
		if (ma_node_init(ma_engine_get_node_graph(&engine), &config, NULL, meter) != MA_SUCCESS) return false;
		ma_node_attach_output_bus(meter, 0, output, 0);
		return true;
	}

	void attachSound(Sound* sound, int group, bool meter = true)
	{
		ma_node* output = outputFor(group);
		sound->group = group;
		sound->hasMeter = meter && initMeter(&sound->meter, output);
		ma_node_attach_output_bus(&sound->sound, 0, sound->hasMeter ? (ma_node*)&sound->meter : output, 0);
		useExactRate(&sound->sound);
	}

	float groupLevel(int id)
	{
		Group* group = findGroup(id);
		return group != NULL ? ma_sound_group_get_volume(&group->group) * ma_sound_group_get_current_fade_volume(&group->group) : 1.0f;
	}

	void joinSound(Sound* sound)
	{
		if (sound->hasMeter && smoothSounds.load(std::memory_order_relaxed)) sound->meter.joins.fetch_add(1, std::memory_order_acq_rel);
	}

	void settleVolume(Sound* sound)
	{
		ma_engine_node* node = &sound->sound.engineNode;
		if (node->volumeSmoothTimeInPCMFrames > 0) node->volumeGainer.t = node->volumeGainer.config.smoothTimeInFrames;
	}

	ma_result startSound(Sound* sound)
	{
		if (ma_sound_is_playing(&sound->sound)) return ma_sound_start(&sound->sound);
		settleVolume(sound);
		ma_uint64 cursor = 0;
		if (ma_sound_get_cursor_in_pcm_frames(&sound->sound, &cursor) == MA_SUCCESS && cursor > 0 && !ma_sound_at_end(&sound->sound)) joinSound(sound);
		return ma_sound_start(&sound->sound);
	}

	ma_result stopSound(Sound* sound)
	{
		const bool playing = ma_sound_is_playing(&sound->sound) && !ma_sound_at_end(&sound->sound);
		if (playing) joinSound(sound);
		const ma_result result = ma_sound_stop(&sound->sound);
		if (playing) joinSound(sound);
		return result;
	}

	ma_node* soundTail(Sound* sound)
	{
		if (sound->hasMeter) return (ma_node*)&sound->meter;
		if (sound->stretch != NULL) return (ma_node*)sound->stretch;
		return (ma_node*)&sound->sound;
	}

	void destroySound(Sound* sound)
	{
		if (sound == NULL) return;
		if (sound->hasMeter && smoothSounds.load(std::memory_order_relaxed) && deviceActive && ma_device_is_started(&device) && ma_engine_get_channels(&engine) == JOIN_CHANNELS && !ma_sound_at_end(&sound->sound))
		{
			const float level = ma_engine_get_volume(&engine) * groupLevel(sound->group);
			for (ma_uint32 c = 0; c < JOIN_CHANNELS; c++)
			{
				float current = leftover[c].load(std::memory_order_relaxed);
				while (!leftover[c].compare_exchange_weak(current, current + sound->meter.last[c] * level, std::memory_order_relaxed)) {}
			}
		}
		ma_sound_uninit(&sound->sound);
		if (sound->stretch != NULL)
		{
			ma_node_uninit(sound->stretch, NULL);
			delete sound->stretch->stretcher;
			delete sound->stretch;
			sound->stretch = NULL;
		}
		if (sound->push != NULL)
		{
			ma_pcm_rb_uninit(&sound->push->ring);
			ma_data_source_uninit(&sound->push->base);
			delete sound->push;
			sound->push = NULL;
		}
		if (sound->hasMeter) ma_node_uninit(&sound->meter, NULL);
		if (sound->hasDecoder) ma_decoder_uninit(&sound->decoder);
		if (sound->hasBufferRef) ma_audio_buffer_ref_uninit(&sound->bufferRef);
		if (sound->hasWaveform) ma_waveform_uninit(&sound->waveform);
		if (sound->hasNoise) ma_noise_uninit(&sound->noise, NULL);
		if (sound->memory != NULL) free(sound->memory);
		if (sound->pcm != NULL && sound->parent < 0) ma_free(sound->pcm, NULL);
		delete sound;
	}

	Sound* newSound()
	{
		Sound* sound = new Sound();
		sound->stretch = NULL;
		sound->push = NULL;
		sound->userPitch = 1.0f;
		sound->speed = 1.0f;
		sound->shift = 1.0f;
		sound->keepPitch = true;
		sound->memory = NULL;
		sound->memorySize = 0;
		sound->pcm = NULL;
		sound->pcmFormat = ma_format_f32;
		sound->pcmFrames = 0;
		sound->pcmChannels = 0;
		sound->hasDecoder = false;
		sound->hasBufferRef = false;
		sound->hasWaveform = false;
		sound->hasNoise = false;
		sound->autoRelease = false;
		sound->parent = -1;
		sound->maxVoices = 8;
		sound->order = 0;
		sound->hasMeter = false;
		sound->generation = 0;
		sound->group = -1;
		return sound;
	}

	bool ensureStretch(Sound* sound)
	{
		if (sound->stretch != NULL) return true;
		StretchNode* node = new StretchNode();
		ma_uint32 channels = ma_engine_get_channels(&engine);
		node->stretcher = new Stretcher(channels, ma_engine_get_sample_rate(&engine));
		node->factor.store(1.0);
		node->resetRequested.store(true);
		node->latency.store(0.0);
		node->bypassed = true;
		ma_node_config config = ma_node_config_init();
		config.vtable = &stretchVTable;
		config.pInputChannels = &channels;
		config.pOutputChannels = &channels;
		if (ma_node_init(ma_engine_get_node_graph(&engine), &config, NULL, node) != MA_SUCCESS)
		{
			delete node->stretcher;
			delete node;
			return false;
		}
		ma_node* next = sound->hasMeter ? (ma_node*)&sound->meter : outputFor(sound->group);
		ma_node_attach_output_bus(node, 0, next, 0);
		sound->stretch = node;
		ma_node_attach_output_bus(&sound->sound, 0, node, 0);
		return true;
	}

	void applyRate(Sound* sound)
	{
		ma_sound_set_pitch(&sound->sound, sound->userPitch * sound->speed);
		double factor = (sound->keepPitch ? 1.0 / sound->speed : 1.0) * sound->shift;
		if (fabs(factor - 1.0) >= 1e-4 && !ensureStretch(sound)) return;
		if (sound->stretch != NULL) sound->stretch->factor.store(factor, std::memory_order_relaxed);
	}

	void resetStretch(Sound* sound)
	{
		if (sound->stretch != NULL) sound->stretch->resetRequested.store(true, std::memory_order_release);
	}

	double stretchLagFrames(Sound* sound, ma_uint32 sourceRate)
	{
		if (sound->stretch == NULL || sound->stretch->bypassed) return 0.0;
		double lag = sound->stretch->latency.load(std::memory_order_relaxed);
		ma_uint32 engineRate = ma_engine_get_sample_rate(&engine);
		if (engineRate == 0) return 0.0;
		return lag * sound->userPitch * sound->speed * (double)sourceRate / (double)engineRate;
	}

	double wallMilliseconds()
	{
		return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	std::atomic<double> outputWall(0.0);
	std::atomic<ma_uint64> outputFrame(0);
	std::atomic<ma_uint32> outputFrames(0);
	std::atomic<float> callbackLoad(0.0f);
	std::atomic<float> callbackLoadPeak(0.0f);
	std::atomic<double> callbackLongest(0.0);
	std::atomic<int> callbackCount(0);
	std::atomic<int> callbackOverloads(0);
	std::atomic<int> callbackLate(0);
	std::atomic<double> callbackLastStart(0.0);
	std::atomic<bool> compactMemory(false);
	std::atomic<bool> exclusiveMode(false);
	bool exclusiveActive = false;
	std::string backendPreference;
	double outputOffset = 0.0;
	double lastOutputTime = -1.0;
	ma_resource_manager resourceManager;
	bool resourceManagerActive = false;

	void dataCallback(ma_device* pDevice, void* pOutput, const void* pInput, ma_uint32 frameCount)
	{
		(void)pInput;
		const double start = wallMilliseconds();
		outputFrame.store(ma_engine_get_time_in_pcm_frames(&engine), std::memory_order_relaxed);
		outputFrames.store(frameCount, std::memory_order_relaxed);
		outputWall.store(start, std::memory_order_release);
		ma_engine_read_pcm_frames(&engine, pOutput, frameCount, NULL);
		addLeftover((float*)pOutput, frameCount, ma_engine_get_channels(&engine), ma_engine_get_sample_rate(&engine));
		const ma_uint32 rate = pDevice != NULL && pDevice->sampleRate > 0 ? pDevice->sampleRate : 48000;
		const double budget = frameCount * 1000.0 / rate;
		const double took = wallMilliseconds() - start;
		const double previous = callbackLastStart.exchange(start, std::memory_order_relaxed);
		const int glitches = deviceGlitches(pDevice);
		if (glitches > 0) callbackLate.fetch_add(glitches, std::memory_order_relaxed);
		else if (glitches < 0 && previous > 0 && start - previous > budget * 2.0 + 4.0) callbackLate.fetch_add(1, std::memory_order_relaxed);
		if (budget <= 0) return;
		hintAudioWork(budget, took);
		const float load = (float)(took / budget);
		const float average = callbackLoad.load(std::memory_order_relaxed);
		callbackLoad.store(average <= 0 ? load : average * 0.95f + load * 0.05f, std::memory_order_relaxed);
		if (load > callbackLoadPeak.load(std::memory_order_relaxed)) callbackLoadPeak.store(load, std::memory_order_relaxed);
		if (took > callbackLongest.load(std::memory_order_relaxed)) callbackLongest.store(took, std::memory_order_relaxed);
		if (took > budget) callbackOverloads.fetch_add(1, std::memory_order_relaxed);
		callbackCount.fetch_add(1, std::memory_order_relaxed);
	}

	void resetCallbackStats()
	{
		callbackLoad.store(0.0f);
		callbackLoadPeak.store(0.0f);
		callbackLongest.store(0.0);
		callbackCount.store(0);
		callbackOverloads.store(0);
		callbackLate.store(0);
		callbackLastStart.store(0.0);
	}

	ma_format decodeFormat()
	{
		return compactMemory.load() ? ma_format_s16 : ma_format_f32;
	}

	void* decodePcm(const unsigned char* data, size_t size, const char* path, ma_format format, ma_uint32 rate, ma_uint64* framesOut, ma_uint32* channelsOut, ma_uint32* rateOut)
	{
		ma_decoder_config config = codecDecoderConfig(format, 0, rate);
		ma_decoder decoder;
		ma_result result = path != NULL ? ma_decoder_init_file(path, &config, &decoder) : ma_decoder_init_memory(data, size, &config, &decoder);
		if (result != MA_SUCCESS) return NULL;
		const ma_uint32 channels = decoder.outputChannels;
		const size_t frameBytes = (size_t)ma_get_bytes_per_sample(format) * channels;
		ma_uint64 total = 0;
		if (ma_decoder_get_length_in_pcm_frames(&decoder, &total) != MA_SUCCESS) total = 0;
		size_t capacity = total > 0 ? (size_t)total + 1 : (size_t)decoder.outputSampleRate * 4;
		unsigned char* buffer = channels > 0 ? (unsigned char*)ma_malloc(capacity * frameBytes, NULL) : NULL;
		ma_uint64 frames = 0;
		while (buffer != NULL)
		{
			if (frames == capacity)
			{
				capacity *= 2;
				unsigned char* grown = (unsigned char*)ma_realloc(buffer, capacity * frameBytes, NULL);
				if (grown == NULL)
				{
					ma_free(buffer, NULL);
					buffer = NULL;
					break;
				}
				buffer = grown;
			}
			ma_uint64 read = 0;
			ma_result status = ma_decoder_read_pcm_frames(&decoder, buffer + frames * frameBytes, capacity - frames, &read);
			frames += read;
			if (status != MA_SUCCESS || read == 0) break;
		}
		const ma_uint32 decodedRate = decoder.outputSampleRate;
		ma_decoder_uninit(&decoder);
		if (buffer == NULL || frames == 0)
		{
			if (buffer != NULL) ma_free(buffer, NULL);
			return NULL;
		}
		*framesOut = frames;
		*channelsOut = channels;
		*rateOut = decodedRate;
		return buffer;
	}

	double pcmBytes(Sound* sound)
	{
		if (sound->pcm == NULL || sound->parent >= 0) return 0;
		return (double)sound->pcmFrames * sound->pcmChannels * ma_get_bytes_per_sample(sound->pcmFormat);
	}

	double dataSourceBytes(ma_data_source* source, bool streamed)
	{
		ma_format format = ma_format_unknown;
		ma_uint32 channels = 0;
		ma_uint32 rate = 0;
		if (source == NULL || ma_data_source_get_data_format(source, &format, &channels, &rate, NULL, 0) != MA_SUCCESS) return 0;
		const double frameBytes = (double)ma_get_bytes_per_sample(format) * channels;
		if (streamed) return frameBytes * rate * 2.0;
		ma_uint64 frames = 0;
		if (ma_data_source_get_length_in_pcm_frames(source, &frames) != MA_SUCCESS) return 0;
		return frameBytes * (double)frames;
	}

	double soundBytes(Sound* sound, std::vector<const void*>* seen)
	{
		double total = pcmBytes(sound) + (double)sound->memorySize;
		ma_resource_manager_data_source* managed = sound->sound.pResourceManagerDataSource;
		if (managed != NULL)
		{
			const bool streamed = (managed->flags & MA_RESOURCE_MANAGER_DATA_SOURCE_FLAG_STREAM) != 0;
			const void* key = streamed ? (const void*)managed : (const void*)managed->backend.buffer.pNode;
			bool counted = false;
			if (seen != NULL)
			{
				for (const void* item : *seen) if (item == key) counted = true;
				if (!counted) seen->push_back(key);
			}
			if (!counted) total += dataSourceBytes(managed, streamed);
		}
		if (sound->push != NULL) total += (double)ma_pcm_rb_get_subbuffer_size(&sound->push->ring) * sound->push->channels * sizeof(float);
		return total;
	}

	void notificationCallback(const ma_device_notification* notification)
	{
		if (notification == NULL) return;
		if (notification->type == ma_device_notification_type_interruption_ended || notification->type == ma_device_notification_type_rerouted)
			restartRequested.store(true);
		if (notification->type == ma_device_notification_type_rerouted) deviceChanges.fetch_add(1);
		if (notification->type == ma_device_notification_type_interruption_began)
		{
			interruptedNow.store(true);
			interruptionCount.fetch_add(1);
		}
		if (notification->type == ma_device_notification_type_interruption_ended) interruptedNow.store(false);
	}

	float sampleAt(const unsigned char* data, int bitsPerSample, int index)
	{
		switch (bitsPerSample)
		{
			case 8: return ((int)data[index] - 128) / 128.0f;
			case 16:
			{
				short value;
				memcpy(&value, data + index * 2, 2);
				return value / 32768.0f;
			}
			case 24:
			{
				const unsigned char* p = data + index * 3;
				int value = (p[0] << 8) | (p[1] << 16) | (p[2] << 24);
				return (value >> 8) / 8388608.0f;
			}
			case 32:
			{
				float value;
				memcpy(&value, data + index * 4, 4);
				return value;
			}
		}
		return 0.0f;
	}

	ma_uint32 soundRate(Sound* sound)
	{
		ma_uint32 rate = 0;
		if (ma_sound_get_data_format(&sound->sound, NULL, NULL, &rate, NULL, 0) != MA_SUCCESS || rate == 0) rate = ma_engine_get_sample_rate(&engine);
		return rate;
	}

	ma_device_config playbackConfig(ma_uint32 sampleRate, ma_uint32 channels, const ma_device_id* id)
	{
		ma_device_config deviceConfig = ma_device_config_init(ma_device_type_playback);
		deviceConfig.playback.format = ma_format_f32;
		deviceConfig.playback.channels = channels;
		deviceConfig.playback.pDeviceID = id;
		deviceConfig.playback.shareMode = exclusiveMode.load() ? ma_share_mode_exclusive : ma_share_mode_shared;
		deviceConfig.sampleRate = sampleRate;
		deviceConfig.periodSizeInMilliseconds = devicePeriod > 0 ? (ma_uint32)devicePeriod : 0;
		deviceConfig.performanceProfile = deviceLowLatency ? ma_performance_profile_low_latency : ma_performance_profile_conservative;
		deviceConfig.dataCallback = dataCallback;
		deviceConfig.notificationCallback = notificationCallback;
		deviceConfig.noPreSilencedOutputBuffer = MA_TRUE;
		deviceConfig.noClip = MA_FALSE;
		deviceConfig.wasapi.noAutoConvertSRC = MA_TRUE;
		deviceConfig.aaudio.usage = ma_aaudio_usage_game;
		deviceConfig.aaudio.contentType = ma_aaudio_content_type_music;
		deviceConfig.opensl.streamType = ma_opensl_stream_type_media;
		return deviceConfig;
	}

	void initTap()
	{
		masterTap.scopeWrite.store(0);
		for (ma_uint32 i = 0; i < SCOPE_SIZE; i++) masterTap.scope[i] = 0.0f;
		masterTap.ringCapacity = (size_t)ma_engine_get_sample_rate(&engine) * ma_engine_get_channels(&engine) * 2;
		masterTap.ring = (float*)calloc(masterTap.ringCapacity, sizeof(float));
		masterTap.ringHead.store(0);
		masterTap.ringTail.store(0);
		masterTap.recording.store(false);
		masterTap.dropped.store(0);
	}

	short toShort(float value)
	{
		const float scaled = value * 32768.0f;
		if (!(scaled < 32767.0f)) return scaled != scaled ? 0 : 32767;
		return scaled <= -32768.0f ? -32768 : (short)lrintf(scaled);
	}

	void drainRecording()
	{
		if (!encoderActive || masterTap.ring == NULL) return;
		ma_uint32 channels = ma_engine_get_channels(&engine);
		size_t head = masterTap.ringHead.load(std::memory_order_acquire);
		size_t tail = masterTap.ringTail.load(std::memory_order_relaxed);
		size_t samples = head - tail;
		samples -= samples % channels;
		if (samples == 0) return;
		if (recordScratch.size() < samples) recordScratch.resize(samples);
		for (size_t i = 0; i < samples; i++)
		{
			recordScratch[i] = toShort(masterTap.ring[(tail + i) % masterTap.ringCapacity]);
		}
		recordedFrames += encoder.write(recordScratch.data(), samples / channels);
		masterTap.ringTail.store(tail + samples, std::memory_order_release);
	}

	void fft(std::vector<float>& re, std::vector<float>& im)
	{
		size_t n = re.size();
		for (size_t i = 1, j = 0; i < n; i++)
		{
			size_t bit = n >> 1;
			for (; j & bit; bit >>= 1) j ^= bit;
			j ^= bit;
			if (i < j)
			{
				std::swap(re[i], re[j]);
				std::swap(im[i], im[j]);
			}
		}
		for (size_t length = 2; length <= n; length <<= 1)
		{
			double angle = -2.0 * MA_PI_D / length;
			float wr = (float)std::cos(angle);
			float wi = (float)std::sin(angle);
			for (size_t i = 0; i < n; i += length)
			{
				float cr = 1.0f;
				float ci = 0.0f;
				for (size_t k = 0; k < length / 2; k++)
				{
					size_t a = i + k;
					size_t b = a + length / 2;
					float tr = re[b] * cr - im[b] * ci;
					float ti = re[b] * ci + im[b] * cr;
					re[b] = re[a] - tr;
					im[b] = im[a] - ti;
					re[a] += tr;
					im[a] += ti;
					float next = cr * wr - ci * wi;
					ci = cr * wi + ci * wr;
					cr = next;
				}
			}
		}
	}

	void orderBackends(ma_backend* backends, size_t count)
	{
		if (backendPreference.empty() || count == 0) return;
		std::vector<ma_backend> ordered;
		size_t start = 0;
		while (start <= backendPreference.size())
		{
			size_t end = backendPreference.find(',', start);
			if (end == std::string::npos) end = backendPreference.size();
			std::string name = backendPreference.substr(start, end - start);
			while (!name.empty() && name[0] == ' ') name.erase(0, 1);
			while (!name.empty() && name[name.size() - 1] == ' ') name.erase(name.size() - 1);
			ma_backend wanted;
			if (!name.empty() && ma_get_backend_from_name(name.c_str(), &wanted) == MA_SUCCESS)
			{
				for (size_t i = 0; i < count; i++)
				{
					if (backends[i] != wanted) continue;
					bool present = false;
					for (ma_backend item : ordered) if (item == wanted) present = true;
					if (!present) ordered.push_back(wanted);
				}
			}
			start = end + 1;
		}
		for (size_t i = 0; i < count; i++)
		{
			bool present = false;
			for (ma_backend item : ordered) if (item == backends[i]) present = true;
			if (!present) ordered.push_back(backends[i]);
		}
		for (size_t i = 0; i < count; i++) backends[i] = ordered[i];
	}

	bool startEngine(int sampleRate, int periodMilliseconds, bool lowLatency)
	{
		devicePeriod = periodMilliseconds;
		deviceLowLatency = lowLatency;
		selectedDevice = -1;
		ma_device_config deviceConfig = playbackConfig(sampleRate > 0 ? (ma_uint32)sampleRate : 0, 2, NULL);

		ma_backend backends[ma_backend_null + 1];
		size_t backendCount = 0;
		if (ma_get_enabled_backends(backends, ma_backend_null + 1, &backendCount) != MA_SUCCESS) backendCount = 0;
		orderBackends(backends, backendCount);
		exclusiveActive = false;
		for (size_t i = 0; i < backendCount && !deviceActive; i++)
		{
			if (ma_context_init(&backends[i], 1, NULL, &context) != MA_SUCCESS) continue;
			contextActive = true;
			if (ma_device_init(&context, &deviceConfig, &device) == MA_SUCCESS)
			{
				deviceActive = true;
				exclusiveActive = deviceConfig.playback.shareMode == ma_share_mode_exclusive;
				break;
			}
			if (deviceConfig.playback.shareMode == ma_share_mode_exclusive)
			{
				ma_device_config shared = deviceConfig;
				shared.playback.shareMode = ma_share_mode_shared;
				if (ma_device_init(&context, &shared, &device) == MA_SUCCESS)
				{
					deviceActive = true;
					break;
				}
			}
			ma_context_uninit(&context);
			contextActive = false;
		}

		resetCallbackStats();
		lastOutputTime = -1.0;
		prepareResampler();
		if (!resourceManagerActive && (compactMemory.load() || deviceActive))
		{
			ma_resource_manager_config managerConfig = ma_resource_manager_config_init();
			managerConfig.decodedFormat = compactMemory.load() ? ma_format_s16 : ma_format_f32;
			managerConfig.decodedChannels = 0;
			managerConfig.decodedSampleRate = compactMemory.load() ? 0 : device.sampleRate;
			managerConfig.ppCustomDecodingBackendVTables = CODEC_BACKENDS;
			managerConfig.customDecodingBackendCount = 1;
			useBestResampler(&managerConfig.resampling);
			resourceManagerActive = ma_resource_manager_init(&managerConfig, &resourceManager) == MA_SUCCESS;
		}

		if (deviceActive)
		{
			ma_engine_config config = ma_engine_config_init();
			config.pDevice = &device;
			if (resourceManagerActive) config.pResourceManager = &resourceManager;
			useBestResampler(&config.pitchResampling);
			config.defaultVolumeSmoothTimeInPCMFrames = smoothSounds.load() ? 256 : 0;
			if (ma_engine_init(&config, &engine) == MA_SUCCESS)
			{
				engineActive = true;
				if (ma_device_start(&device) != MA_SUCCESS)
				{
					ma_engine_uninit(&engine);
					engineActive = false;
				}
			}
			if (!engineActive)
			{
				ma_device_uninit(&device);
				deviceActive = false;
			}
		}

		if (!engineActive)
		{
			ma_engine_config config = ma_engine_config_init();
			if (resourceManagerActive) config.pResourceManager = &resourceManager;
			useBestResampler(&config.resourceManagerResampling);
			useBestResampler(&config.pitchResampling);
			config.defaultVolumeSmoothTimeInPCMFrames = smoothSounds.load() ? 256 : 0;
			if (sampleRate > 0) config.sampleRate = (ma_uint32)sampleRate;
			if (periodMilliseconds > 0) config.periodSizeInMilliseconds = (ma_uint32)periodMilliseconds;
			engineActive = ma_engine_init(&config, &engine) == MA_SUCCESS;
		}

		if (!engineActive)
		{
			if (contextActive) ma_context_uninit(&context);
			contextActive = false;
			if (resourceManagerActive) ma_resource_manager_uninit(&resourceManager);
			resourceManagerActive = false;
			return false;
		}

		initTap();
		masterMeterActive = initMeter(&masterMeter, ma_engine_get_endpoint(&engine));
		if (masterMeterActive) masterMeter.tap = &masterTap;
		masterEffectsActive = initEffects(&masterEffects, masterMeterActive ? (ma_node*)&masterMeter : ma_engine_get_endpoint(&engine));
		suspended = false;
		restartRequested.store(false);
		return true;
	}
}

namespace hxminiaudio
{
	const char* version()
	{
		return ma_version_string();
	}

	const char* backendName()
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (!engineActive) return "none";
		ma_device* current = ma_engine_get_device(&engine);
		if (current == NULL || current->pContext == NULL) return "unknown";
		return ma_get_backend_name(current->pContext->backend);
	}

	const char* deviceName()
	{
		static char name[256];
		std::lock_guard<std::recursive_mutex> guard(lock);
		name[0] = '\0';
		if (!engineActive) return name;
		ma_device* current = ma_engine_get_device(&engine);
		if (current == NULL) return name;
		if (ma_device_get_name(current, ma_device_type_playback, name, sizeof(name), NULL) != MA_SUCCESS) name[0] = '\0';
		return name;
	}

	bool engineInit()
	{
		return engineInitEx(0, 0, true);
	}

	bool engineInitEx(int sampleRate, int periodMilliseconds, bool lowLatency)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (engineActive) return true;
		return startEngine(sampleRate, periodMilliseconds, lowLatency);
	}

	void engineShutdown()
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (!engineActive) return;
		recordStop();
		captureStop();
		if (deviceActive) ma_device_stop(&device);
		hintStop();
		for (size_t i = 0; i < sounds.size(); i++)
		{
			destroySound(sounds[i]);
			sounds[i] = NULL;
		}
		for (size_t i = 0; i < groups.size(); i++)
		{
			if (groups[i] == NULL) continue;
			ma_sound_group_uninit(&groups[i]->group);
			if (groups[i]->hasEffects) uninitEffects(&groups[i]->effects);
			delete groups[i];
			groups[i] = NULL;
		}
		if (masterEffectsActive) uninitEffects(&masterEffects);
		masterEffectsActive = false;
		if (masterMeterActive) ma_node_uninit(&masterMeter, NULL);
		masterMeterActive = false;
		ma_engine_uninit(&engine);
		engineActive = false;
		if (resourceManagerActive) ma_resource_manager_uninit(&resourceManager);
		resourceManagerActive = false;
		if (deviceActive) ma_device_uninit(&device);
		deviceActive = false;
		if (contextActive) ma_context_uninit(&context);
		contextActive = false;
		suspended = false;
		if (masterTap.ring != NULL) free(masterTap.ring);
		masterTap.ring = NULL;
		selectedDevice = -1;
	}

	bool engineReady()
	{
		return engineActive;
	}

	bool engineSuspend()
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (!engineActive || suspended) return engineActive;
		suspended = ma_engine_stop(&engine) == MA_SUCCESS;
		return suspended;
	}

	bool engineResume()
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (!engineActive) return false;
		if (!suspended) return true;
		suspended = ma_engine_start(&engine) != MA_SUCCESS;
		return !suspended;
	}

	bool engineSuspended()
	{
		return suspended;
	}

	void engineUpdate()
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (!engineActive) return;
		for (size_t i = 0; i < sounds.size(); i++)
		{
			Sound* sound = sounds[i];
			if (sound == NULL || !sound->autoRelease) continue;
			if (ma_sound_is_playing(&sound->sound) && !ma_sound_at_end(&sound->sound)) continue;
			sounds[i] = NULL;
			destroySound(sound);
		}
		drainRecording();
		hintUpdate();
		if (!restartRequested.exchange(false) || suspended) return;
		ma_device* current = ma_engine_get_device(&engine);
		if (current != NULL && ma_device_get_state(current) != ma_device_state_started) ma_device_start(current);
	}

	void setMasterVolume(float volume)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (engineActive) ma_engine_set_volume(&engine, volume < 0 ? 0 : volume);
	}

	float getMasterVolume()
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		return engineActive ? ma_engine_get_volume(&engine) : 0.0f;
	}

	int engineSampleRate()
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		return engineActive ? (int)ma_engine_get_sample_rate(&engine) : 0;
	}

	int engineChannels()
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		return engineActive ? (int)ma_engine_get_channels(&engine) : 0;
	}

	double engineTime()
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (!engineActive) return 0;
		ma_uint32 rate = ma_engine_get_sample_rate(&engine);
		return rate > 0 ? (double)ma_engine_get_time_in_pcm_frames(&engine) * 1000.0 / rate : 0;
	}

	float engineLatency()
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (!engineActive) return 0;
		ma_device* current = ma_engine_get_device(&engine);
		if (current == NULL || current->sampleRate == 0) return 0;
		ma_uint32 frames = current->playback.internalPeriodSizeInFrames * (current->playback.internalPeriods > 0 ? current->playback.internalPeriods : 1);
		return frames * 1000.0f / current->sampleRate;
	}

	float enginePeak()
	{
		return masterMeterActive ? masterMeter.peak.load(std::memory_order_relaxed) : 0.0f;
	}

	int groupCreate(int parent)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (!engineActive) return -1;
		Group* group = new Group();
		group->generation = 0;
		group->hasEffects = false;
		Group* parentGroup = findGroup(parent);
		if (ma_sound_group_init(&engine, 0, parentGroup != NULL ? &parentGroup->group : NULL, &group->group) != MA_SUCCESS)
		{
			delete group;
			return -1;
		}
		ma_node* target = parentGroup != NULL ? (ma_node*)&parentGroup->group : rootOutput();
		group->hasEffects = initEffects(&group->effects, target);
		ma_node_attach_output_bus(&group->group, 0, group->hasEffects ? (ma_node*)&group->effects : target, 0);
		int handle = storeGroup(group);
		if (handle < 0)
		{
			ma_sound_group_uninit(&group->group);
			if (group->hasEffects) uninitEffects(&group->effects);
			delete group;
		}
		return handle;
	}

	void groupRelease(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Group* group = findGroup(id);
		if (group == NULL) return;
		ma_node* fallback = rootOutput();
		for (size_t i = 0; i < sounds.size(); i++)
		{
			Sound* sound = sounds[i];
			if (sound == NULL || sound->group != id) continue;
			ma_node_attach_output_bus(soundTail(sound), 0, fallback, 0);
			sound->group = -1;
		}
		for (size_t i = 0; i < groups.size(); i++)
		{
			Group* child = groups[i];
			if (child == NULL || child == group) continue;
			ma_node_base* childOutput = child->hasEffects ? (ma_node_base*)&child->effects : (ma_node_base*)&child->group;
			if (childOutput->pOutputBuses[0].pInputNode == (ma_node*)&group->group) ma_node_attach_output_bus(childOutput, 0, fallback, 0);
		}
		ma_sound_group_uninit(&group->group);
		if (group->hasEffects) uninitEffects(&group->effects);
		groups[id & INDEX_MASK] = NULL;
		delete group;
	}

	void groupSetVolume(int id, float volume)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Group* group = findGroup(id);
		if (group != NULL) ma_sound_group_set_volume(&group->group, volume < 0 ? 0 : volume);
	}

	float groupGetVolume(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Group* group = findGroup(id);
		return group != NULL ? ma_sound_group_get_volume(&group->group) : 0.0f;
	}

	void groupSetPitch(int id, float pitch)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Group* group = findGroup(id);
		if (group != NULL) ma_sound_group_set_pitch(&group->group, pitch);
	}

	void groupSetPan(int id, float pan)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Group* group = findGroup(id);
		if (group != NULL) ma_sound_group_set_pan(&group->group, pan);
	}

	bool groupStart(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Group* group = findGroup(id);
		return group != NULL && ma_sound_group_start(&group->group) == MA_SUCCESS;
	}

	bool groupStop(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Group* group = findGroup(id);
		return group != NULL && ma_sound_group_stop(&group->group) == MA_SUCCESS;
	}

	int soundLoadFile(const char* path, bool stream)
	{
		return soundLoadFileEx(path, stream, -1);
	}

	int soundLoadFileEx(const char* path, bool stream, int group)
	{
		if (path == NULL || !engineInit()) return -1;
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = newSound();
		ma_uint32 flags = MA_SOUND_FLAG_NO_SPATIALIZATION | MA_SOUND_FLAG_NO_DEFAULT_ATTACHMENT;
		flags |= stream ? MA_SOUND_FLAG_STREAM : MA_SOUND_FLAG_DECODE;
		if (ma_sound_init_from_file(&engine, path, flags, NULL, NULL, &sound->sound) != MA_SUCCESS)
		{
			delete sound;
			return -1;
		}
		attachSound(sound, group);
		int handle = storeSound(sound);
		if (handle < 0) destroySound(sound);
		return handle;
	}

	int soundLoadMemory(const unsigned char* data, int size)
	{
		return soundLoadMemoryEx(data, size, -1);
	}

	int soundLoadMemoryEx(const unsigned char* data, int size, int group)
	{
		if (data == NULL || size <= 0 || !engineInit()) return -1;
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = newSound();
		sound->memory = (unsigned char*)malloc((size_t)size);
		if (sound->memory == NULL)
		{
			delete sound;
			return -1;
		}
		memcpy(sound->memory, data, (size_t)size);
		sound->memorySize = (size_t)size;
		ma_decoder_config decoderConfig = codecDecoderConfig(ma_format_f32, 0, 0);
		if (ma_decoder_init_memory(sound->memory, (size_t)size, &decoderConfig, &sound->decoder) != MA_SUCCESS)
		{
			free(sound->memory);
			delete sound;
			return -1;
		}
		sound->hasDecoder = true;
		ma_uint32 flags = MA_SOUND_FLAG_NO_SPATIALIZATION | MA_SOUND_FLAG_NO_DEFAULT_ATTACHMENT;
		if (ma_sound_init_from_data_source(&engine, &sound->decoder, flags, NULL, &sound->sound) != MA_SUCCESS)
		{
			ma_decoder_uninit(&sound->decoder);
			free(sound->memory);
			delete sound;
			return -1;
		}
		attachSound(sound, group);
		int handle = storeSound(sound);
		if (handle < 0) destroySound(sound);
		return handle;
	}

	int soundClone(int id, int group)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* source = findSound(id);
		if (source == NULL) return -1;
		if (source->memory != NULL)
		{
			size_t size = source->memorySize;
			return size > 0 ? soundLoadMemoryEx(source->memory, (int)size, group < 0 ? source->group : group) : -1;
		}
		Sound* sound = newSound();
		ma_uint32 flags = MA_SOUND_FLAG_NO_SPATIALIZATION | MA_SOUND_FLAG_NO_DEFAULT_ATTACHMENT;
		if (ma_sound_init_copy(&engine, &source->sound, flags, NULL, &sound->sound) != MA_SUCCESS)
		{
			delete sound;
			return -1;
		}
		attachSound(sound, group < 0 ? source->group : group);
		int handle = storeSound(sound);
		if (handle < 0) destroySound(sound);
		return handle;
	}

	void soundRelease(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL) return;
		for (size_t i = 0; i < sounds.size(); i++)
		{
			Sound* child = sounds[i];
			if (child == NULL || child->parent != id) continue;
			sounds[i] = NULL;
			destroySound(child);
		}
		sounds[id & INDEX_MASK] = NULL;
		destroySound(sound);
	}

	int soundLoadMemoryDecoded(const unsigned char* data, int size, int group)
	{
		if (data == NULL || size <= 0 || !engineInit()) return -1;
		std::lock_guard<std::recursive_mutex> guard(lock);
		const bool compact = compactMemory.load();
		const ma_format format = decodeFormat();
		ma_uint64 frames = 0;
		ma_uint32 channels = 0;
		ma_uint32 rate = 0;
		void* pcm = decodePcm(data, (size_t)size, NULL, format, compact ? 0 : ma_engine_get_sample_rate(&engine), &frames, &channels, &rate);
		if (pcm == NULL) return -1;
		Sound* sound = newSound();
		sound->pcm = pcm;
		sound->pcmFormat = format;
		sound->pcmFrames = frames;
		sound->pcmChannels = channels;
		if (ma_audio_buffer_ref_init(format, channels, pcm, frames, &sound->bufferRef) != MA_SUCCESS)
		{
			ma_free(pcm, NULL);
			delete sound;
			return -1;
		}
		sound->bufferRef.sampleRate = rate;
		sound->hasBufferRef = true;
		ma_uint32 flags = MA_SOUND_FLAG_NO_SPATIALIZATION | MA_SOUND_FLAG_NO_DEFAULT_ATTACHMENT;
		if (ma_sound_init_from_data_source(&engine, &sound->bufferRef, flags, NULL, &sound->sound) != MA_SUCCESS)
		{
			ma_audio_buffer_ref_uninit(&sound->bufferRef);
			ma_free(pcm, NULL);
			delete sound;
			return -1;
		}
		attachSound(sound, group);
		int handle = storeSound(sound);
		if (handle < 0) destroySound(sound);
		return handle;
	}

	void soundSetMaxVoices(int id, int voices)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound != NULL) sound->maxVoices = voices < 1 ? 1 : voices;
	}

	int soundVoices(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		int count = 0;
		for (size_t i = 0; i < sounds.size(); i++)
			if (sounds[i] != NULL && sounds[i]->parent == id) count++;
		return count;
	}

	int soundPlayOneShot(int id, float volume, float pitch, float pan, int group)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* source = findSound(id);
		if (source == NULL) return -1;

		int voices = 0;
		size_t oldestIndex = 0;
		unsigned long long oldestOrder = ~0ULL;
		for (size_t i = 0; i < sounds.size(); i++)
		{
			Sound* child = sounds[i];
			if (child == NULL || child->parent != id) continue;
			voices++;
			if (child->order < oldestOrder)
			{
				oldestOrder = child->order;
				oldestIndex = i;
			}
		}
		if (voices >= source->maxVoices && oldestOrder != ~0ULL)
		{
			Sound* oldest = sounds[oldestIndex];
			sounds[oldestIndex] = NULL;
			destroySound(oldest);
		}

		int targetGroup = group >= 0 ? group : source->group;
		Sound* sound = newSound();
		sound->parent = id;
		sound->autoRelease = true;
		ma_uint32 flags = MA_SOUND_FLAG_NO_SPATIALIZATION | MA_SOUND_FLAG_NO_DEFAULT_ATTACHMENT;

		if (source->pcm != NULL)
		{
			sound->pcm = source->pcm;
			sound->pcmFormat = source->pcmFormat;
			sound->pcmFrames = source->pcmFrames;
			sound->pcmChannels = source->pcmChannels;
			if (ma_audio_buffer_ref_init(source->pcmFormat, source->pcmChannels, source->pcm, source->pcmFrames, &sound->bufferRef) != MA_SUCCESS)
			{
				delete sound;
				return -1;
			}
			sound->bufferRef.sampleRate = source->bufferRef.sampleRate;
			sound->hasBufferRef = true;
			if (ma_sound_init_from_data_source(&engine, &sound->bufferRef, flags, NULL, &sound->sound) != MA_SUCCESS)
			{
				ma_audio_buffer_ref_uninit(&sound->bufferRef);
				delete sound;
				return -1;
			}
		}
		else if (source->memory != NULL)
		{
			ma_decoder_config decoderConfig = codecDecoderConfig(ma_format_f32, 0, 0);
			if (ma_decoder_init_memory(source->memory, source->memorySize, &decoderConfig, &sound->decoder) != MA_SUCCESS)
			{
				delete sound;
				return -1;
			}
			sound->hasDecoder = true;
			if (ma_sound_init_from_data_source(&engine, &sound->decoder, flags, NULL, &sound->sound) != MA_SUCCESS)
			{
				ma_decoder_uninit(&sound->decoder);
				delete sound;
				return -1;
			}
		}
		else if (ma_sound_init_copy(&engine, &source->sound, flags, NULL, &sound->sound) != MA_SUCCESS)
		{
			delete sound;
			return -1;
		}

		attachSound(sound, targetGroup, false);
		ma_sound_set_volume(&sound->sound, volume < 0 ? 0 : volume);
		ma_sound_set_pitch(&sound->sound, pitch > 0 ? pitch : 1.0f);
		ma_sound_set_pan(&sound->sound, pan);
		sound->order = ++playOrder;
		int handle = storeSound(sound);
		if (handle < 0)
		{
			destroySound(sound);
			return -1;
		}
		if (startSound(sound) != MA_SUCCESS)
		{
			sounds[handle & INDEX_MASK] = NULL;
			destroySound(sound);
			return -1;
		}
		return handle;
	}

	void soundStopVoices(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		for (size_t i = 0; i < sounds.size(); i++)
		{
			Sound* child = sounds[i];
			if (child == NULL || child->parent != id) continue;
			sounds[i] = NULL;
			destroySound(child);
		}
	}

	bool effectSetLowPass(int groupId, double cutoff, int order)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return false;
		bool ok = true;
		lockEffects(effects);
		if (cutoff <= 0)
		{
			effects->lpfOn = false;
		}
		else
		{
			double nyquist = effects->sampleRate * 0.5 - 1.0;
			ma_lpf_config config = ma_lpf_config_init(ma_format_f32, effects->channels, effects->sampleRate, cutoff < nyquist ? cutoff : nyquist, (ma_uint32)(order < 1 ? 2 : (order > 8 ? 8 : order)));
			if (effects->lpfReady && effects->lpf.lpf1Count + effects->lpf.lpf2Count * 2 == config.order) ok = ma_lpf_reinit(&config, &effects->lpf) == MA_SUCCESS;
			else
			{
				if (effects->lpfReady) ma_lpf_uninit(&effects->lpf, NULL);
				effects->lpfReady = ma_lpf_init(&config, NULL, &effects->lpf) == MA_SUCCESS;
				ok = effects->lpfReady;
			}
			effects->lpfOn = ok;
		}
		unlockEffects(effects);
		return ok;
	}

	bool effectSetHighPass(int groupId, double cutoff, int order)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return false;
		bool ok = true;
		lockEffects(effects);
		if (cutoff <= 0)
		{
			effects->hpfOn = false;
		}
		else
		{
			double nyquist = effects->sampleRate * 0.5 - 1.0;
			ma_hpf_config config = ma_hpf_config_init(ma_format_f32, effects->channels, effects->sampleRate, cutoff < nyquist ? cutoff : nyquist, (ma_uint32)(order < 1 ? 2 : (order > 8 ? 8 : order)));
			if (effects->hpfReady && effects->hpf.hpf1Count + effects->hpf.hpf2Count * 2 == config.order) ok = ma_hpf_reinit(&config, &effects->hpf) == MA_SUCCESS;
			else
			{
				if (effects->hpfReady) ma_hpf_uninit(&effects->hpf, NULL);
				effects->hpfReady = ma_hpf_init(&config, NULL, &effects->hpf) == MA_SUCCESS;
				ok = effects->hpfReady;
			}
			effects->hpfOn = ok;
		}
		unlockEffects(effects);
		return ok;
	}

	bool effectSetEcho(int groupId, double delayMilliseconds, float feedback, float wet)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return false;
		ma_uint32 frames = delayMilliseconds > 0 ? (ma_uint32)(delayMilliseconds * effects->sampleRate / 1000.0) : 0;
		if (frames > effects->sampleRate * 4) frames = effects->sampleRate * 4;
		float* buffer = NULL;
		if (frames > 0 && frames != effects->echoFrames)
		{
			buffer = (float*)calloc((size_t)frames * effects->channels, sizeof(float));
			if (buffer == NULL) return false;
		}
		lockEffects(effects);
		float* old = NULL;
		if (frames == 0)
		{
			old = effects->echo;
			effects->echo = NULL;
			effects->echoFrames = 0;
		}
		else if (buffer != NULL)
		{
			old = effects->echo;
			effects->echo = buffer;
			effects->echoFrames = frames;
			effects->echoCursor = 0;
		}
		effects->echoFeedback = feedback < 0 ? 0 : (feedback > 0.95f ? 0.95f : feedback);
		effects->echoWet = wet < 0 ? 0 : wet;
		unlockEffects(effects);
		if (old != NULL) free(old);
		return true;
	}

	void effectSetGain(int groupId, float gain)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return;
		lockEffects(effects);
		effects->gain = gain < 0 ? 0 : gain;
		unlockEffects(effects);
	}

	void effectClear(int groupId)
	{
		effectSetLowPass(groupId, 0, 0);
		effectSetHighPass(groupId, 0, 0);
		effectSetEcho(groupId, 0, 0, 0);
		effectSetGain(groupId, 1.0f);
		effectSetEqualizer(groupId, 0, 0, 0, 0, 0, 0);
		effectSetReverb(groupId, 0, 0, 0);
		effectSetDrive(groupId, 0);
		effectSetBitcrush(groupId, 0, 1);
		effectSetCompressor(groupId, 0, 1, 0, 0, 0, 0);
		effectSetLimiter(groupId, 0, 0);
		effectSetChorus(groupId, 0, 0, 0, 0, 0);
		effectSetTremolo(groupId, 0, 0);
		effectSetWidth(groupId, 1);
		effectSetCenterCut(groupId, 0, 0, 0);
		effectSetVirtualBass(groupId, 0, 0, false);
		effectSetCrossfeed(groupId, 0, 0);
		effectSetOrbit(groupId, 0, 0, 0);
		effectClearBands(groupId);
		effectSetGate(groupId, 0, 0, 0, 0, 0);
		effectSetDistortion(groupId, 0, 0, 0);
		effectSetPitchShift(groupId, 0);
		effectSetAutoPan(groupId, 0, 0);
		effectSetPhaser(groupId, 0, 0, 0, 0);
	}

	bool effectSetBand(int groupId, int index, int type, double frequency, float gainDb, float q)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL || index < 0 || index >= MAX_BANDS) return false;
		lockEffects(effects);
		Biquad& filter = effects->bands[index];
		bool wasOn = filter.on;
		bool on = type >= 0 && type <= 6 && !(type <= 2 && gainDb == 0.0f);
		if (on)
		{
			if (!wasOn || filter.type != type)
			{
				memset(filter.z1, 0, sizeof(filter.z1));
				memset(filter.z2, 0, sizeof(filter.z2));
			}
			biquadDesign(filter, type, frequency, gainDb, q, (double)effects->sampleRate);
		}
		filter.on = on;
		bool any = false;
		for (int i = 0; i < MAX_BANDS; i++) any = any || effects->bands[i].on;
		effects->bandsOn = any;
		unlockEffects(effects);
		return true;
	}

	void effectClearBands(int groupId)
	{
		for (int i = 0; i < MAX_BANDS; i++) effectSetBand(groupId, i, -1, 0, 0, 1);
	}

	bool effectSetGate(int groupId, float thresholdDb, float rangeDb, float attackMilliseconds, float holdMilliseconds, float releaseMilliseconds)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return false;
		lockEffects(effects);
		effects->gateOn = thresholdDb < 0.0f;
		effects->gateThreshold = decibelsToGain(thresholdDb);
		effects->gateFloor = rangeDb <= -120.0f ? 0.0f : decibelsToGain(rangeDb > 0.0f ? 0.0f : rangeDb);
		effects->gateAttack = timeCoefficient(attackMilliseconds, effects->sampleRate);
		effects->gateRelease = timeCoefficient(releaseMilliseconds, effects->sampleRate);
		effects->gateHold = (ma_uint32)(holdMilliseconds > 0.0f ? holdMilliseconds * 0.001f * effects->sampleRate : 0);
		effects->gateHoldLeft = 0;
		effects->gateGain = 1.0f;
		unlockEffects(effects);
		return true;
	}

	void effectSetDistortion(int groupId, int mode, float amount, float mix)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return;
		lockEffects(effects);
		effects->distortMode = mode < 0 ? 0 : (mode > 4 ? 4 : mode);
		effects->distortAmount = amount < 0.0f ? 0.0f : (amount > 1.0f ? 1.0f : amount);
		effects->distortMix = mix < 0.0f ? 0.0f : (mix > 1.0f ? 1.0f : mix);
		unlockEffects(effects);
	}

	bool effectSetPitchShift(int groupId, float semitones)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return false;
		if (semitones < -24.0f) semitones = -24.0f;
		if (semitones > 24.0f) semitones = 24.0f;
		float factor = powf(2.0f, semitones / 12.0f);
		bool on = fabsf(semitones) > 0.001f;
		Stretcher* created = NULL;
		if (on && effects->pitch == NULL) created = new Stretcher(effects->channels, effects->sampleRate);
		lockEffects(effects);
		Stretcher* old = NULL;
		if (!on)
		{
			old = effects->pitch;
			effects->pitch = NULL;
			effects->pitchFactor = 1.0f;
		}
		else
		{
			if (created != NULL) effects->pitch = created;
			effects->pitch->setFactor(factor);
			effects->pitchFactor = factor;
		}
		unlockEffects(effects);
		delete old;
		return true;
	}

	void effectSetAutoPan(int groupId, float rateHz, float depth)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return;
		lockEffects(effects);
		effects->panRate = rateHz < 0.0f ? 0.0f : (rateHz > 20.0f ? 20.0f : rateHz);
		effects->panDepth = depth < 0.0f ? 0.0f : (depth > 1.0f ? 1.0f : depth);
		unlockEffects(effects);
	}

	void effectSetPhaser(int groupId, float rateHz, float depth, float feedback, float mix)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return;
		lockEffects(effects);
		if (effects->phaserMix <= 0.0f && mix > 0.0f)
		{
			memset(effects->phaserZ, 0, sizeof(effects->phaserZ));
			memset(effects->phaserLast, 0, sizeof(effects->phaserLast));
			effects->phaserCounter = 0;
		}
		effects->phaserRate = rateHz < 0.0f ? 0.0f : (rateHz > 10.0f ? 10.0f : rateHz);
		effects->phaserDepth = depth < 0.0f ? 0.0f : (depth > 1.0f ? 1.0f : depth);
		effects->phaserFeedback = feedback < -0.9f ? -0.9f : (feedback > 0.9f ? 0.9f : feedback);
		effects->phaserMix = mix < 0.0f ? 0.0f : (mix > 1.0f ? 1.0f : mix);
		unlockEffects(effects);
	}


	bool effectSetCompressor(int groupId, float thresholdDb, float ratio, float attackMilliseconds, float releaseMilliseconds, float makeupDb, float kneeDb)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return false;
		lockEffects(effects);
		effects->compOn = ratio > 1.0f;
		effects->compThreshold = thresholdDb > 0.0f ? 0.0f : thresholdDb;
		effects->compRatio = ratio < 1.0f ? 1.0f : (ratio > 100.0f ? 100.0f : ratio);
		effects->compKnee = kneeDb < 0.0f ? 0.0f : kneeDb;
		effects->compMakeup = makeupDb;
		effects->compAttack = timeCoefficient(attackMilliseconds, effects->sampleRate);
		effects->compRelease = timeCoefficient(releaseMilliseconds, effects->sampleRate);
		effects->compEnvelope = 0.0f;
		if (!effects->compOn && !effects->limitOn) effects->reduction.store(0.0f);
		unlockEffects(effects);
		return true;
	}

	bool effectSetLimiter(int groupId, float ceilingDb, float releaseMilliseconds)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return false;
		lockEffects(effects);
		effects->limitOn = releaseMilliseconds > 0.0f;
		effects->limitCeiling = decibelsToGain(ceilingDb > 0.0f ? 0.0f : ceilingDb);
		effects->limitRelease = timeCoefficient(releaseMilliseconds, effects->sampleRate);
		effects->limitGain = 1.0f;
		if (!effects->compOn && !effects->limitOn) effects->reduction.store(0.0f);
		unlockEffects(effects);
		return true;
	}

	float effectGetReduction(int groupId)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		return effects == NULL ? 0.0f : effects->reduction.load(std::memory_order_relaxed);
	}

	bool effectSetChorus(int groupId, float rateHz, float depthMilliseconds, float delayMilliseconds, float feedback, float mix)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return false;
		float* created = NULL;
		ma_uint32 frames = (ma_uint32)((CHORUS_MAX_MILLISECONDS * effects->sampleRate) / 1000) + 2;
		if (mix > 0.0f && effects->chorus == NULL)
		{
			created = (float*)calloc((size_t)frames * effects->channels, sizeof(float));
			if (created == NULL) return false;
		}
		lockEffects(effects);
		float* old = NULL;
		if (mix <= 0.0f)
		{
			old = effects->chorus;
			effects->chorus = NULL;
			effects->chorusFrames = 0;
			effects->chorusMix = 0.0f;
		}
		else
		{
			if (created != NULL)
			{
				effects->chorus = created;
				effects->chorusFrames = frames;
				effects->chorusCursor = 0;
			}
			float limit = (float)CHORUS_MAX_MILLISECONDS - 2.0f;
			effects->chorusRate = rateHz < 0.0f ? 0.0f : (rateHz > 20.0f ? 20.0f : rateHz);
			effects->chorusDelay = delayMilliseconds < 0.1f ? 0.1f : (delayMilliseconds > limit ? limit : delayMilliseconds);
			float room = limit - effects->chorusDelay;
			effects->chorusDepth = depthMilliseconds < 0.0f ? 0.0f : (depthMilliseconds > room ? room : depthMilliseconds);
			effects->chorusFeedback = feedback < -0.95f ? -0.95f : (feedback > 0.95f ? 0.95f : feedback);
			effects->chorusMix = mix > 1.0f ? 1.0f : mix;
		}
		unlockEffects(effects);
		if (old != NULL) free(old);
		return true;
	}

	void effectSetTremolo(int groupId, float rateHz, float depth)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return;
		lockEffects(effects);
		effects->tremoloRate = rateHz < 0.0f ? 0.0f : rateHz;
		effects->tremoloDepth = depth < 0.0f ? 0.0f : (depth > 1.0f ? 1.0f : depth);
		unlockEffects(effects);
	}

	void effectSetWidth(int groupId, float width)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return;
		lockEffects(effects);
		effects->width = width < 0.0f ? 0.0f : (width > 3.0f ? 3.0f : width);
		unlockEffects(effects);
	}

	void effectSetCenterCut(int groupId, float amount, double lowHz, double highHz)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return;
		lockEffects(effects);
		if (effects->centerCut <= 0.0f)
		{
			memset(&effects->centerLow, 0, sizeof(effects->centerLow));
			memset(&effects->centerHigh, 0, sizeof(effects->centerHigh));
		}
		effects->centerCut = amount < 0.0f ? 0.0f : (amount > 1.0f ? 1.0f : amount);
		if (effects->centerCut > 0.0f)
		{
			const double low = lowHz > 0.0 ? lowHz : 120.0;
			const double high = highHz > low ? highHz : 9000.0;
			biquadDesign(effects->centerLow, 3, low, 0.0, 0.7071, (double)effects->sampleRate);
			biquadDesign(effects->centerHigh, 4, high, 0.0, 0.7071, (double)effects->sampleRate);
		}
		unlockEffects(effects);
	}

	bool effectApplyBuffer(int groupId, float* data, int frames)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL || data == NULL || frames <= 0) return false;
		lockEffects(effects);
		applyEffects(effects, data, (ma_uint32)frames);
		unlockEffects(effects);
		return true;
	}

	bool effectSetEqualizer(int groupId, float lowDb, float midDb, float highDb, double lowHz, double midHz, double highHz)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return false;
		bool on = lowDb != 0.0f || midDb != 0.0f || highDb != 0.0f;
		double nyquist = effects->sampleRate * 0.5 - 1.0;
		double low = lowHz > 0 ? lowHz : 200.0;
		double mid = midHz > 0 ? midHz : 1000.0;
		double high = highHz > 0 ? highHz : 5000.0;
		if (low > nyquist) low = nyquist;
		if (mid > nyquist) mid = nyquist;
		if (high > nyquist) high = nyquist;
		ma_loshelf2_config lowConfig = ma_loshelf2_config_init(ma_format_f32, effects->channels, effects->sampleRate, lowDb, 1.0, low);
		ma_peak2_config midConfig = ma_peak2_config_init(ma_format_f32, effects->channels, effects->sampleRate, midDb, 0.707, mid);
		ma_hishelf2_config highConfig = ma_hishelf2_config_init(ma_format_f32, effects->channels, effects->sampleRate, highDb, 1.0, high);
		bool ok = true;
		lockEffects(effects);
		if (!on)
		{
			effects->eqOn = false;
		}
		else if (effects->eqReady)
		{
			ok = ma_loshelf2_reinit(&lowConfig, &effects->eqLow) == MA_SUCCESS
				&& ma_peak2_reinit(&midConfig, &effects->eqMid) == MA_SUCCESS
				&& ma_hishelf2_reinit(&highConfig, &effects->eqHigh) == MA_SUCCESS;
			effects->eqOn = ok;
		}
		else
		{
			bool lowOk = ma_loshelf2_init(&lowConfig, NULL, &effects->eqLow) == MA_SUCCESS;
			bool midOk = lowOk && ma_peak2_init(&midConfig, NULL, &effects->eqMid) == MA_SUCCESS;
			bool highOk = midOk && ma_hishelf2_init(&highConfig, NULL, &effects->eqHigh) == MA_SUCCESS;
			if (!highOk)
			{
				if (midOk) ma_peak2_uninit(&effects->eqMid, NULL);
				if (lowOk) ma_loshelf2_uninit(&effects->eqLow, NULL);
			}
			effects->eqReady = highOk;
			effects->eqOn = highOk;
			ok = highOk;
		}
		unlockEffects(effects);
		return ok;
	}

	bool effectSetReverb(int groupId, float roomSize, float damping, float wet)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return false;
		Reverb* created = NULL;
		if (wet > 0.0f && effects->reverb == NULL)
		{
			created = createReverb(effects->sampleRate);
			if (created == NULL) return false;
		}
		float room = roomSize < 0.0f ? 0.0f : (roomSize > 1.0f ? 1.0f : roomSize);
		float damp = damping < 0.0f ? 0.0f : (damping > 1.0f ? 1.0f : damping);
		lockEffects(effects);
		Reverb* old = NULL;
		if (wet <= 0.0f)
		{
			old = effects->reverb;
			effects->reverb = NULL;
		}
		else
		{
			if (created != NULL) effects->reverb = created;
			effects->reverb->feedback = 0.7f + room * 0.28f;
			effects->reverb->damping = damp * 0.4f;
			effects->reverb->wet = wet > 1.0f ? 1.0f : wet;
		}
		unlockEffects(effects);
		destroyReverb(old);
		return true;
	}

	void effectSetDrive(int groupId, float amount)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return;
		lockEffects(effects);
		effects->drive = amount < 0.0f ? 0.0f : (amount > 1.0f ? 1.0f : amount);
		unlockEffects(effects);
	}

	void effectSetBitcrush(int groupId, int bits, int downsample)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return;
		lockEffects(effects);
		effects->crushStep = bits > 0 && bits < 16 ? (float)(1 << (bits - 1)) : 0.0f;
		effects->crushRate = downsample > 1 ? (ma_uint32)downsample : 1;
		effects->crushCounter = 0;
		unlockEffects(effects);
	}

	void soundSetSpatial(int id, bool enabled)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound != NULL) ma_sound_set_spatialization_enabled(&sound->sound, enabled ? MA_TRUE : MA_FALSE);
	}

	bool soundIsSpatial(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		return sound != NULL && ma_sound_is_spatialization_enabled(&sound->sound);
	}

	void soundSetPosition(int id, float x, float y, float z)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound != NULL) ma_sound_set_position(&sound->sound, x, y, z);
	}

	void soundSetVelocity(int id, float x, float y, float z)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound != NULL) ma_sound_set_velocity(&sound->sound, x, y, z);
	}

	void soundSetDistance(int id, int model, float minDistance, float maxDistance, float rolloff)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL) return;
		ma_attenuation_model attenuation = ma_attenuation_model_inverse;
		if (model == 0) attenuation = ma_attenuation_model_none;
		else if (model == 2) attenuation = ma_attenuation_model_linear;
		else if (model == 3) attenuation = ma_attenuation_model_exponential;
		ma_sound_set_attenuation_model(&sound->sound, attenuation);
		ma_sound_set_min_distance(&sound->sound, minDistance > 0.0f ? minDistance : 1.0f);
		ma_sound_set_max_distance(&sound->sound, maxDistance > 0.0f ? maxDistance : 3.402823e38f);
		ma_sound_set_rolloff(&sound->sound, rolloff >= 0.0f ? rolloff : 1.0f);
	}

	void soundSetRelative(int id, bool relative)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound != NULL) ma_sound_set_positioning(&sound->sound, relative ? ma_positioning_relative : ma_positioning_absolute);
	}

	void soundSetDoppler(int id, float factor)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound != NULL) ma_sound_set_doppler_factor(&sound->sound, factor < 0.0f ? 0.0f : factor);
	}

	void listenerSetPosition(float x, float y, float z)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (engineActive) ma_engine_listener_set_position(&engine, 0, x, y, z);
	}

	void listenerSetDirection(float x, float y, float z)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (engineActive) ma_engine_listener_set_direction(&engine, 0, x, y, z);
	}

	void listenerSetVelocity(float x, float y, float z)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (engineActive) ma_engine_listener_set_velocity(&engine, 0, x, y, z);
	}

	void listenerSetWorldUp(float x, float y, float z)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (engineActive) ma_engine_listener_set_world_up(&engine, 0, x, y, z);
	}

	int deviceCount()
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (!contextActive) return 0;
		ma_device_info* infos = NULL;
		ma_uint32 count = 0;
		if (ma_context_get_devices(&context, &infos, &count, NULL, NULL) != MA_SUCCESS) return 0;
		return (int)count;
	}

	const char* deviceNameAt(int index)
	{
		static char name[256];
		std::lock_guard<std::recursive_mutex> guard(lock);
		name[0] = '\0';
		if (!contextActive) return name;
		ma_device_info* infos = NULL;
		ma_uint32 count = 0;
		if (ma_context_get_devices(&context, &infos, &count, NULL, NULL) != MA_SUCCESS || index < 0 || (ma_uint32)index >= count) return name;
		strncpy(name, infos[index].name, sizeof(name) - 1);
		name[sizeof(name) - 1] = '\0';
		return name;
	}

	bool deviceIsDefault(int index)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (!contextActive) return false;
		ma_device_info* infos = NULL;
		ma_uint32 count = 0;
		if (ma_context_get_devices(&context, &infos, &count, NULL, NULL) != MA_SUCCESS || index < 0 || (ma_uint32)index >= count) return false;
		return infos[index].isDefault != 0;
	}

	int soundCount()
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		int count = 0;
		for (size_t i = 0; i < sounds.size(); i++)
			if (sounds[i] != NULL) count++;
		return count;
	}

	bool soundPlay(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL) return false;
		ma_sound_reset_stop_time_and_fade(&sound->sound);
		ma_sound_set_start_time_in_pcm_frames(&sound->sound, 0);
		if (!ma_sound_is_playing(&sound->sound)) resetStretch(sound);
		return startSound(sound) == MA_SUCCESS;
	}

	bool soundPlayDelayed(int id, double delayMilliseconds)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL) return false;
		ma_uint32 rate = ma_engine_get_sample_rate(&engine);
		ma_uint64 delay = (ma_uint64)(delayMilliseconds > 0 ? delayMilliseconds * rate / 1000.0 : 0);
		ma_sound_reset_stop_time_and_fade(&sound->sound);
		ma_sound_set_start_time_in_pcm_frames(&sound->sound, ma_engine_get_time_in_pcm_frames(&engine) + delay);
		if (!ma_sound_is_playing(&sound->sound)) resetStretch(sound);
		return startSound(sound) == MA_SUCCESS;
	}

	bool soundStop(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		return sound != NULL && stopSound(sound) == MA_SUCCESS;
	}

	bool soundStopFade(int id, double milliseconds)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL) return false;
		if (milliseconds <= 0) return stopSound(sound) == MA_SUCCESS;
		return ma_sound_stop_with_fade_in_milliseconds(&sound->sound, (ma_uint64)milliseconds) == MA_SUCCESS;
	}

	bool soundIsPlaying(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		return sound != NULL && ma_sound_is_playing(&sound->sound);
	}

	void soundFade(int id, float from, float to, double milliseconds)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound != NULL) ma_sound_set_fade_in_milliseconds(&sound->sound, from, to < 0 ? 0 : to, (ma_uint64)(milliseconds < 0 ? 0 : milliseconds));
	}

	void soundSetVolume(int id, float volume)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound != NULL) ma_sound_set_volume(&sound->sound, volume < 0 ? 0 : volume);
	}

	float soundGetVolume(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		return sound != NULL ? ma_sound_get_volume(&sound->sound) : 0.0f;
	}

	void soundSetPan(int id, float pan)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound != NULL) ma_sound_set_pan(&sound->sound, pan < -1 ? -1 : (pan > 1 ? 1 : pan));
	}

	float soundGetPan(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		return sound != NULL ? ma_sound_get_pan(&sound->sound) : 0.0f;
	}

	float soundGetPitch(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		return sound != NULL ? sound->userPitch : 1.0f;
	}

	bool soundSetLoopPoints(int id, double startMilliseconds, double endMilliseconds)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL) return false;
		ma_data_source* source = ma_sound_get_data_source(&sound->sound);
		if (source == NULL) return false;
		ma_uint32 rate = 0;
		if (ma_sound_get_data_format(&sound->sound, NULL, NULL, &rate, NULL, 0) != MA_SUCCESS || rate == 0) return false;
		ma_uint64 start = startMilliseconds > 0 ? (ma_uint64)(startMilliseconds * rate / 1000.0) : 0;
		ma_uint64 end = endMilliseconds > 0 ? (ma_uint64)(endMilliseconds * rate / 1000.0) : ~((ma_uint64)0);
		if (end <= start) end = ~((ma_uint64)0);
		return ma_data_source_set_loop_point_in_pcm_frames(source, start, end) == MA_SUCCESS;
	}

	void soundSetPitch(int id, float pitch)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL) return;
		sound->userPitch = pitch > 0 ? pitch : 0.0001f;
		applyRate(sound);
	}

	void soundSetLooping(int id, bool looping)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound != NULL) ma_sound_set_looping(&sound->sound, looping ? MA_TRUE : MA_FALSE);
	}

	bool soundIsLooping(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		return sound != NULL && ma_sound_is_looping(&sound->sound);
	}

	bool soundAtEnd(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		return sound == NULL || ma_sound_at_end(&sound->sound);
	}

	void soundSeek(int id, double milliseconds)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL) return;
		ma_uint64 frame = (ma_uint64)(milliseconds < 0 ? 0 : milliseconds * soundRate(sound) / 1000.0);
		ma_uint64 length = 0;
		if (ma_sound_get_length_in_pcm_frames(&sound->sound, &length) == MA_SUCCESS && length > 0 && frame > length) frame = length;
		const bool playing = ma_sound_is_playing(&sound->sound);
		if (playing) joinSound(sound);
		ma_sound_seek_to_pcm_frame(&sound->sound, frame);
		if (playing) joinSound(sound);
		resetStretch(sound);
	}

	double soundGetTime(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL) return 0;
		ma_uint64 cursor = 0;
		if (ma_sound_get_cursor_in_pcm_frames(&sound->sound, &cursor) != MA_SUCCESS) return 0;
		ma_uint32 rate = soundRate(sound);
		double position = (double)cursor;
		if (ma_sound_is_playing(&sound->sound))
		{
			position -= stretchLagFrames(sound, rate);
			if (position < 0) position = 0;
		}
		return position * 1000.0 / rate;
	}

	double soundGetLength(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL) return 0;
		ma_uint64 length = 0;
		if (ma_sound_get_length_in_pcm_frames(&sound->sound, &length) != MA_SUCCESS) return 0;
		return (double)length * 1000.0 / soundRate(sound);
	}

	float soundGetPeak(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL || !sound->hasMeter || !ma_sound_is_playing(&sound->sound)) return 0.0f;
		return sound->meter.peak.load(std::memory_order_relaxed);
	}

	float soundGetRms(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL || !sound->hasMeter || !ma_sound_is_playing(&sound->sound)) return 0.0f;
		return sound->meter.rms.load(std::memory_order_relaxed);
	}

	int soundSampleRate(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		return sound != NULL ? (int)soundRate(sound) : 0;
	}

	int soundChannels(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL) return 0;
		ma_uint32 channels = 0;
		ma_sound_get_data_format(&sound->sound, NULL, &channels, NULL, NULL, 0);
		return (int)channels;
	}

	float bufferPeak(const unsigned char* data, int byteLength, int bitsPerSample, int channels, int startFrame, int frameCount, int channel)
	{
		if (data == NULL || channels <= 0 || frameCount <= 0) return 0.0f;
		int bytesPerSample = bitsPerSample / 8;
		if (bytesPerSample <= 0) return 0.0f;
		int totalFrames = byteLength / (bytesPerSample * channels);
		if (startFrame < 0) startFrame = 0;
		int endFrame = startFrame + frameCount;
		if (endFrame > totalFrames) endFrame = totalFrames;
		float peak = 0.0f;
		for (int frame = startFrame; frame < endFrame; frame++)
		{
			const int base = frame * channels;
			for (int c = 0; c < channels; c++)
			{
				if (channel >= 0 && c != channel) continue;
				float value = sampleAt(data, bitsPerSample, base + c);
				if (value < 0) value = -value;
				if (value > peak) peak = value;
			}
		}
		return peak > 1.0f ? 1.0f : peak;
	}

	struct Analysis
	{
		std::vector<float> mono;
		double sumSquares = 0;
		float peak = 0;
		double frames = 0;
		int sampleRate = 0;
		int channels = 0;
	};

	static void analysisFinish(Analysis& analysis, float* outMin, float* outMax, int points, double* stats)
	{
		const size_t total = analysis.mono.size();
		if (outMin != NULL && outMax != NULL && points > 0)
		{
			for (int i = 0; i < points; i++)
			{
				size_t from = total * (size_t)i / (size_t)points;
				size_t to = total * (size_t)(i + 1) / (size_t)points;
				if (to <= from) to = from + 1;
				float low = 0.0f;
				float high = 0.0f;
				for (size_t j = from; j < to && j < total; j++)
				{
					const float value = analysis.mono[j];
					if (j == from || value < low) low = value;
					if (j == from || value > high) high = value;
				}
				outMin[i] = low;
				outMax[i] = high;
			}
		}
		if (stats != NULL)
		{
			const double rate = analysis.sampleRate > 0 ? analysis.sampleRate : 1;
			stats[0] = analysis.frames * 1000.0 / rate;
			stats[1] = analysis.peak;
			stats[2] = analysis.frames > 0 ? std::sqrt(analysis.sumSquares / analysis.frames) : 0.0;
			stats[3] = analysis.sampleRate;
			stats[4] = analysis.channels;
			double gated = 0;
			double gatedFrames = 0;
			const size_t window = analysis.sampleRate > 0 ? (size_t)(analysis.sampleRate * 0.4) : 4096;
			for (size_t start = 0; start < total; start += window)
			{
				double sum = 0;
				size_t end = start + window < total ? start + window : total;
				for (size_t j = start; j < end; j++) sum += (double)analysis.mono[j] * analysis.mono[j];
				const double count = (double)(end - start);
				if (count <= 0) continue;
				const double mean = sum / count;
				if (mean > 1.0e-7)
				{
					gated += sum;
					gatedFrames += count;
				}
			}
			stats[5] = gatedFrames > 0 ? std::sqrt(gated / gatedFrames) : 0.0;
		}
	}

	int bufferAnalyze(const unsigned char* data, int byteLength, int bitsPerSample, int channels, int sampleRate, float* outMin, float* outMax, int points, double* stats)
	{
		if (data == NULL || channels <= 0 || bitsPerSample <= 0) return 0;
		const int bytesPerSample = bitsPerSample / 8;
		if (bytesPerSample <= 0) return 0;
		const int totalFrames = byteLength / (bytesPerSample * channels);
		Analysis analysis;
		analysis.sampleRate = sampleRate;
		analysis.channels = channels;
		analysis.mono.resize(totalFrames);
		for (int frame = 0; frame < totalFrames; frame++)
		{
			float sum = 0.0f;
			for (int c = 0; c < channels; c++)
			{
				const float value = sampleAt(data, bitsPerSample, frame * channels + c);
				const float magnitude = value < 0 ? -value : value;
				if (magnitude > analysis.peak) analysis.peak = magnitude;
				analysis.sumSquares += (double)value * value / channels;
				sum += value;
			}
			analysis.mono[frame] = sum / channels;
		}
		analysis.frames = totalFrames;
		analysisFinish(analysis, outMin, outMax, points, stats);
		return totalFrames;
	}

	static int decoderAnalyze(ma_decoder* decoder, float* outMin, float* outMax, int points, double* stats)
	{
		Analysis analysis;
		analysis.sampleRate = (int)decoder->outputSampleRate;
		analysis.channels = (int)decoder->outputChannels;
		const int channels = analysis.channels > 0 ? analysis.channels : 1;
		ma_uint64 length = 0;
		if (ma_decoder_get_length_in_pcm_frames(decoder, &length) == MA_SUCCESS && length > 0 && length < 0x7FFFFFFF) analysis.mono.reserve((size_t)length);
		std::vector<float> chunk(4096 * channels);
		while (true)
		{
			ma_uint64 read = 0;
			const ma_result result = ma_decoder_read_pcm_frames(decoder, chunk.data(), 4096, &read);
			for (ma_uint64 frame = 0; frame < read; frame++)
			{
				float sum = 0.0f;
				for (int c = 0; c < channels; c++)
				{
					const float value = chunk[(size_t)frame * channels + c];
					const float magnitude = value < 0 ? -value : value;
					if (magnitude > analysis.peak) analysis.peak = magnitude;
					analysis.sumSquares += (double)value * value / channels;
					sum += value;
				}
				analysis.mono.push_back(sum / channels);
			}
			if (result != MA_SUCCESS || read == 0) break;
		}
		analysis.frames = (double)analysis.mono.size();
		analysisFinish(analysis, outMin, outMax, points, stats);
		return (int)analysis.mono.size();
	}

	int fileAnalyze(const char* path, float* outMin, float* outMax, int points, double* stats)
	{
		if (path == NULL) return -1;
		ma_decoder_config config = codecDecoderConfig(ma_format_f32, 0, 0);
		ma_decoder decoder;
		if (ma_decoder_init_file(path, &config, &decoder) != MA_SUCCESS) return -1;
		const int frames = decoderAnalyze(&decoder, outMin, outMax, points, stats);
		ma_decoder_uninit(&decoder);
		return frames;
	}

	int memoryAnalyze(const unsigned char* data, int size, float* outMin, float* outMax, int points, double* stats)
	{
		if (data == NULL || size <= 0) return -1;
		ma_decoder_config config = codecDecoderConfig(ma_format_f32, 0, 0);
		ma_decoder decoder;
		if (ma_decoder_init_memory(data, (size_t)size, &config, &decoder) != MA_SUCCESS) return -1;
		const int frames = decoderAnalyze(&decoder, outMin, outMax, points, stats);
		ma_decoder_uninit(&decoder);
		return frames;
	}

	bool decodeAll(const char* path, ma_uint32 sampleRate, ma_uint32 channels, std::vector<float>& out, ma_uint32* outRate, ma_uint32* outChannels)
	{
		if (path == NULL) return false;
		ma_decoder_config config = codecDecoderConfig(ma_format_f32, channels, sampleRate);
		ma_decoder decoder;
		if (ma_decoder_init_file(path, &config, &decoder) != MA_SUCCESS) return false;
		ma_uint32 rate = decoder.outputSampleRate;
		ma_uint32 count = decoder.outputChannels;
		if (outRate != NULL) *outRate = rate;
		if (outChannels != NULL) *outChannels = count;
		out.clear();
		const ma_uint64 chunk = 4096;
		std::vector<float> scratch((size_t)chunk * count);
		for (;;)
		{
			ma_uint64 read = 0;
			ma_result result = ma_decoder_read_pcm_frames(&decoder, scratch.data(), chunk, &read);
			if (read > 0) out.insert(out.end(), scratch.begin(), scratch.begin() + (size_t)read * count);
			if (result != MA_SUCCESS || read < chunk) break;
		}
		ma_decoder_uninit(&decoder);
		return true;
	}

	ma_int64 writeAudio(const char* path, const float* data, ma_uint64 frames, ma_uint32 channels, ma_uint32 sampleRate)
	{
		if (path == NULL || channels == 0 || sampleRate == 0) return -1;
		std::unique_ptr<AudioWriter> writer(new AudioWriter());
		if (!writer->open(path, channels, sampleRate)) return -1;
		const ma_uint64 chunk = 4096;
		std::vector<ma_int16> scratch((size_t)chunk * channels);
		ma_uint64 done = 0;
		while (done < frames)
		{
			ma_uint64 count = frames - done < chunk ? frames - done : chunk;
			const float* source = data + (size_t)done * channels;
			for (ma_uint64 i = 0; i < count * channels; i++)
			{
				scratch[(size_t)i] = toShort(source[i]);
			}
			ma_uint64 written = writer->write(scratch.data(), count);
			done += written;
			if (written < count) break;
		}
		writer->close();
		return (ma_int64)done;
	}

	void normalizeTo(std::vector<float>& data, float targetDb)
	{
		float peak = 0.0f;
		for (float value : data)
		{
			float magnitude = fabsf(value);
			if (magnitude > peak) peak = magnitude;
		}
		if (peak <= 1e-6f) return;
		float gain = decibelsToGain(targetDb > 0.0f ? 0.0f : targetDb) / peak;
		for (float& value : data) value *= gain;
	}

	double renderMix(const char* outPath, int count, const char** paths, const double* offsetsMilliseconds, const float* volumes, const float* pans, int sampleRate, int channels, double lengthMilliseconds, float normalizeDb, int effectsGroup)
	{
		if (outPath == NULL || count <= 0 || paths == NULL) return -1;
		ma_uint32 rate = sampleRate > 0 ? (ma_uint32)sampleRate : 44100;
		ma_uint32 outChannels = channels == 1 ? 1 : 2;
		std::vector<std::vector<float>> tracks((size_t)count);
		std::vector<ma_uint64> starts((size_t)count);
		ma_uint64 total = 0;
		for (int i = 0; i < count; i++)
		{
			if (!decodeAll(paths[i], rate, outChannels, tracks[(size_t)i], NULL, NULL)) return -1;
			double offset = offsetsMilliseconds != NULL ? offsetsMilliseconds[i] : 0.0;
			starts[(size_t)i] = offset > 0.0 ? (ma_uint64)llround(offset * rate / 1000.0) : 0;
			ma_uint64 skip = offset < 0.0 ? (ma_uint64)llround(-offset * rate / 1000.0) : 0;
			std::vector<float>& track = tracks[(size_t)i];
			ma_uint64 frames = track.size() / outChannels;
			if (skip > 0)
			{
				if (skip >= frames) track.clear();
				else track.erase(track.begin(), track.begin() + (size_t)skip * outChannels);
			}
			ma_uint64 end = starts[(size_t)i] + track.size() / outChannels;
			if (end > total) total = end;
		}
		if (lengthMilliseconds > 0.0) total = (ma_uint64)llround(lengthMilliseconds * rate / 1000.0);
		std::vector<float> mix((size_t)total * outChannels, 0.0f);
		for (int i = 0; i < count; i++)
		{
			const std::vector<float>& track = tracks[(size_t)i];
			float volume = volumes != NULL ? volumes[i] : 1.0f;
			float pan = pans != NULL ? pans[i] : 0.0f;
			if (pan < -1.0f) pan = -1.0f;
			if (pan > 1.0f) pan = 1.0f;
			float angle = (pan + 1.0f) * (float)MA_PI_D * 0.25f;
			float left = outChannels == 2 ? cosf(angle) * 1.41421356f : 1.0f;
			float right = outChannels == 2 ? sinf(angle) * 1.41421356f : 1.0f;
			if (left > 1.0f) left = 1.0f;
			if (right > 1.0f) right = 1.0f;
			ma_uint64 start = starts[(size_t)i];
			ma_uint64 frames = track.size() / outChannels;
			for (ma_uint64 frame = 0; frame < frames && start + frame < total; frame++)
			{
				float* target = mix.data() + (size_t)(start + frame) * outChannels;
				const float* source = track.data() + (size_t)frame * outChannels;
				if (outChannels == 2)
				{
					target[0] += source[0] * volume * left;
					target[1] += source[1] * volume * right;
				}
				else target[0] += source[0] * volume;
			}
		}
		if (effectsGroup >= -1)
		{
			std::lock_guard<std::recursive_mutex> guard(lock);
			EffectNode* effects = findEffects(effectsGroup);
			if (effects != NULL && effects->channels == outChannels)
			{
				lockEffects(effects);
				const ma_uint32 block = 1024;
				for (ma_uint64 frame = 0; frame < total; frame += block)
				{
					ma_uint32 frames = (ma_uint32)(total - frame < block ? total - frame : block);
					applyEffects(effects, mix.data() + (size_t)frame * outChannels, frames);
				}
				unlockEffects(effects);
			}
		}
		if (normalizeDb < 0.0f) normalizeTo(mix, normalizeDb);
		ma_int64 written = writeAudio(outPath, mix.data(), total, outChannels, rate);
		return written < 0 ? -1 : (double)written * 1000.0 / rate;
	}

	double renderMixList(const char* outPath, const char* joinedPaths, const double* offsetsMilliseconds, const double* volumes, const double* pans, int count, int sampleRate, int channels, double lengthMilliseconds, double normalizeDb, int effectsGroup)
	{
		if (joinedPaths == NULL || count <= 0) return -1;
		std::vector<std::string> names;
		const char* start = joinedPaths;
		for (const char* cursor = joinedPaths;; cursor++)
		{
			if (*cursor == '\n' || *cursor == '\0')
			{
				names.emplace_back(start, (size_t)(cursor - start));
				if (*cursor == '\0') break;
				start = cursor + 1;
			}
		}
		if ((int)names.size() != count) return -1;
		std::vector<const char*> paths((size_t)count);
		std::vector<float> volumeList((size_t)count);
		std::vector<float> panList((size_t)count);
		for (int i = 0; i < count; i++)
		{
			paths[(size_t)i] = names[(size_t)i].c_str();
			volumeList[(size_t)i] = volumes != NULL ? (float)volumes[i] : 1.0f;
			panList[(size_t)i] = pans != NULL ? (float)pans[i] : 0.0f;
		}
		return renderMix(outPath, count, paths.data(), offsetsMilliseconds, volumeList.data(), panList.data(), sampleRate, channels, lengthMilliseconds, (float)normalizeDb, effectsGroup);
	}

	double fileConvert(const char* inPath, const char* outPath, int sampleRate, int channels)
	{
		std::vector<float> data;
		ma_uint32 rate = 0;
		ma_uint32 count = 0;
		if (!decodeAll(inPath, sampleRate > 0 ? (ma_uint32)sampleRate : 0, channels > 0 ? (ma_uint32)channels : 0, data, &rate, &count)) return -1;
		ma_int64 written = writeAudio(outPath, data.data(), data.size() / count, count, rate);
		return written < 0 ? -1 : (double)written * 1000.0 / rate;
	}

	double fileReverse(const char* inPath, const char* outPath)
	{
		std::vector<float> data;
		ma_uint32 rate = 0;
		ma_uint32 count = 0;
		if (!decodeAll(inPath, 0, 0, data, &rate, &count)) return -1;
		ma_uint64 frames = data.size() / count;
		for (ma_uint64 a = 0, b = frames > 0 ? frames - 1 : 0; a < b; a++, b--)
			for (ma_uint32 c = 0; c < count; c++)
				std::swap(data[(size_t)a * count + c], data[(size_t)b * count + c]);
		ma_int64 written = writeAudio(outPath, data.data(), frames, count, rate);
		return written < 0 ? -1 : (double)written * 1000.0 / rate;
	}

	double fileTrim(const char* inPath, const char* outPath, double startMilliseconds, double endMilliseconds, double fadeInMilliseconds, double fadeOutMilliseconds)
	{
		std::vector<float> data;
		ma_uint32 rate = 0;
		ma_uint32 count = 0;
		if (!decodeAll(inPath, 0, 0, data, &rate, &count)) return -1;
		ma_uint64 frames = data.size() / count;
		ma_uint64 first = startMilliseconds > 0.0 ? (ma_uint64)llround(startMilliseconds * rate / 1000.0) : 0;
		ma_uint64 last = endMilliseconds > 0.0 ? (ma_uint64)llround(endMilliseconds * rate / 1000.0) : frames;
		if (last > frames) last = frames;
		if (first >= last) return -1;
		ma_uint64 length = last - first;
		float* start = data.data() + (size_t)first * count;
		ma_uint64 fadeIn = fadeInMilliseconds > 0.0 ? (ma_uint64)llround(fadeInMilliseconds * rate / 1000.0) : 0;
		ma_uint64 fadeOut = fadeOutMilliseconds > 0.0 ? (ma_uint64)llround(fadeOutMilliseconds * rate / 1000.0) : 0;
		if (fadeIn > length) fadeIn = length;
		if (fadeOut > length) fadeOut = length;
		for (ma_uint64 frame = 0; frame < fadeIn; frame++)
			for (ma_uint32 c = 0; c < count; c++)
				start[(size_t)frame * count + c] *= (float)frame / (float)fadeIn;
		for (ma_uint64 frame = 0; frame < fadeOut; frame++)
			for (ma_uint32 c = 0; c < count; c++)
				start[(size_t)(length - 1 - frame) * count + c] *= (float)frame / (float)fadeOut;
		ma_int64 written = writeAudio(outPath, start, length, count, rate);
		return written < 0 ? -1 : (double)written * 1000.0 / rate;
	}

	int deviceSelected()
	{
		return selectedDevice;
	}

	int deviceChangeCount()
	{
		return deviceChanges.load();
	}

	static bool openDevice(int index)
	{
		if (!engineActive || !contextActive) return false;
		ma_device_info* infos = NULL;
		ma_uint32 count = 0;
		if (ma_context_get_devices(&context, &infos, &count, NULL, NULL) != MA_SUCCESS) return false;
		if (index >= (int)count) return false;
		ma_device_id id;
		memset(&id, 0, sizeof(id));
		if (index >= 0) id = infos[index].id;
		ma_uint32 rate = ma_engine_get_sample_rate(&engine);
		ma_uint32 channels = ma_engine_get_channels(&engine);

		if (deviceActive)
		{
			ma_device_stop(&device);
			ma_device_uninit(&device);
			deviceActive = false;
		}

		ma_device_config config = playbackConfig(rate, channels, index >= 0 ? &id : NULL);
		bool ok = ma_device_init(&context, &config, &device) == MA_SUCCESS;
		if (!ok && index >= 0)
		{
			config = playbackConfig(rate, channels, NULL);
			if (ma_device_init(&context, &config, &device) != MA_SUCCESS) return false;
			index = -1;
		}
		else if (!ok) return false;

		deviceActive = true;
		selectedDevice = index;
		callbackLastStart.store(0.0);
		if (!suspended) ma_device_start(&device);
		return ok;
	}

	bool deviceSelect(int index)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		const bool ok = openDevice(index);
		if (ok) deviceChanges.fetch_add(1);
		return ok;
	}

	bool deviceSetPeriod(int milliseconds)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (!engineActive || !deviceActive || !contextActive) return false;
		if (milliseconds < 0) milliseconds = 0;
		if (milliseconds == devicePeriod) return true;
		const int previous = devicePeriod;
		devicePeriod = milliseconds;
		if (openDevice(selectedDevice)) return true;
		devicePeriod = previous;
		return openDevice(selectedDevice);
	}

	int engineSpectrum(float* out, int bands, float minFrequency, float maxFrequency)
	{
		if (out == NULL || bands <= 0) return 0;
		std::lock_guard<std::recursive_mutex> guard(lock);
		for (int i = 0; i < bands; i++) out[i] = 0.0f;
		if (!engineActive || !masterMeterActive) return 0;

		static std::vector<float> re(SPECTRUM_SIZE);
		static std::vector<float> im(SPECTRUM_SIZE);
		ma_uint32 write = masterTap.scopeWrite.load(std::memory_order_acquire);
		for (int i = 0; i < SPECTRUM_SIZE; i++)
		{
			float window = 0.5f - 0.5f * (float)std::cos(2.0 * MA_PI_D * i / (SPECTRUM_SIZE - 1));
			re[i] = masterTap.scope[(write + SCOPE_SIZE - SPECTRUM_SIZE + i) & (SCOPE_SIZE - 1)] * window;
			im[i] = 0.0f;
		}
		fft(re, im);

		float rate = (float)ma_engine_get_sample_rate(&engine);
		float nyquist = rate * 0.5f;
		if (minFrequency < 1.0f) minFrequency = 20.0f;
		if (maxFrequency <= minFrequency || maxFrequency > nyquist) maxFrequency = nyquist < 20000.0f ? nyquist : 20000.0f;
		float binWidth = rate / SPECTRUM_SIZE;
		double ratio = std::log((double)maxFrequency / minFrequency);

		for (int band = 0; band < bands; band++)
		{
			double low = minFrequency * std::exp(ratio * band / bands);
			double high = minFrequency * std::exp(ratio * (band + 1) / bands);
			int first = (int)(low / binWidth);
			int last = (int)(high / binWidth);
			if (first < 1) first = 1;
			if (last < first) last = first;
			if (last > SPECTRUM_SIZE / 2 - 1) last = SPECTRUM_SIZE / 2 - 1;
			float strongest = 0.0f;
			for (int bin = first; bin <= last; bin++)
			{
				float magnitude = std::sqrt(re[bin] * re[bin] + im[bin] * im[bin]) * 4.0f / SPECTRUM_SIZE;
				if (magnitude > strongest) strongest = magnitude;
			}
			float decibels = strongest > 0.000001f ? 20.0f * std::log10(strongest) : -120.0f;
			float value = (decibels + 60.0f) / 60.0f;
			out[band] = value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value);
		}
		return bands;
	}

	int engineWaveform(float* out, int count)
	{
		if (out == NULL || count <= 0) return 0;
		if (count > (int)SCOPE_SIZE) count = (int)SCOPE_SIZE;
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (!engineActive || !masterMeterActive)
		{
			for (int i = 0; i < count; i++) out[i] = 0.0f;
			return 0;
		}
		ma_uint32 write = masterTap.scopeWrite.load(std::memory_order_acquire);
		for (int i = 0; i < count; i++) out[i] = masterTap.scope[(write + SCOPE_SIZE - count + i) & (SCOPE_SIZE - 1)];
		return count;
	}

	bool recordStart(const char* path)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (path == NULL || !engineActive || !masterMeterActive || masterTap.ring == NULL) return false;
		recordStop();
		if (!encoder.open(path, ma_engine_get_channels(&engine), ma_engine_get_sample_rate(&engine))) return false;
		encoderActive = true;
		recordedFrames = 0;
		masterTap.dropped.store(0);
		masterTap.ringTail.store(masterTap.ringHead.load(std::memory_order_acquire), std::memory_order_release);
		masterTap.recording.store(true, std::memory_order_release);
		return true;
	}

	double recordStop()
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (!encoderActive) return 0;
		masterTap.recording.store(false, std::memory_order_release);
		drainRecording();
		encoder.close();
		encoderActive = false;
		ma_uint32 rate = ma_engine_get_sample_rate(&engine);
		return rate > 0 ? (double)recordedFrames * 1000.0 / rate : 0;
	}

	bool recordActive()
	{
		return encoderActive;
	}

	double recordTime()
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (!encoderActive) return 0;
		drainRecording();
		ma_uint32 rate = ma_engine_get_sample_rate(&engine);
		return rate > 0 ? (double)recordedFrames * 1000.0 / rate : 0;
	}

	double recordDropped()
	{
		ma_uint32 rate = engineActive ? ma_engine_get_sample_rate(&engine) : 0;
		return rate > 0 ? (double)masterTap.dropped.load() * 1000.0 / rate : 0;
	}

	int soundCreateTone(int type, double frequency, float amplitude, int group)
	{
		if (!engineInit()) return -1;
		std::lock_guard<std::recursive_mutex> guard(lock);
		ma_waveform_type waveType = ma_waveform_type_sine;
		if (type == 1) waveType = ma_waveform_type_square;
		else if (type == 2) waveType = ma_waveform_type_triangle;
		else if (type == 3) waveType = ma_waveform_type_sawtooth;
		Sound* sound = newSound();
		ma_waveform_config config = ma_waveform_config_init(ma_format_f32, ma_engine_get_channels(&engine), ma_engine_get_sample_rate(&engine), waveType, amplitude, frequency > 0 ? frequency : 440.0);
		if (ma_waveform_init(&config, &sound->waveform) != MA_SUCCESS)
		{
			delete sound;
			return -1;
		}
		sound->hasWaveform = true;
		ma_uint32 flags = MA_SOUND_FLAG_NO_SPATIALIZATION | MA_SOUND_FLAG_NO_DEFAULT_ATTACHMENT;
		if (ma_sound_init_from_data_source(&engine, &sound->waveform, flags, NULL, &sound->sound) != MA_SUCCESS)
		{
			ma_waveform_uninit(&sound->waveform);
			delete sound;
			return -1;
		}
		attachSound(sound, group);
		int handle = storeSound(sound);
		if (handle < 0) destroySound(sound);
		return handle;
	}

	int soundCreateNoise(int type, float amplitude, int group)
	{
		if (!engineInit()) return -1;
		std::lock_guard<std::recursive_mutex> guard(lock);
		ma_noise_type noiseType = ma_noise_type_white;
		if (type == 1) noiseType = ma_noise_type_pink;
		else if (type == 2) noiseType = ma_noise_type_brownian;
		Sound* sound = newSound();
		ma_noise_config config = ma_noise_config_init(ma_format_f32, ma_engine_get_channels(&engine), noiseType, 0, amplitude);
		if (ma_noise_init(&config, NULL, &sound->noise) != MA_SUCCESS)
		{
			delete sound;
			return -1;
		}
		sound->hasNoise = true;
		ma_uint32 flags = MA_SOUND_FLAG_NO_SPATIALIZATION | MA_SOUND_FLAG_NO_DEFAULT_ATTACHMENT;
		if (ma_sound_init_from_data_source(&engine, &sound->noise, flags, NULL, &sound->sound) != MA_SUCCESS)
		{
			ma_noise_uninit(&sound->noise, NULL);
			delete sound;
			return -1;
		}
		attachSound(sound, group);
		int handle = storeSound(sound);
		if (handle < 0) destroySound(sound);
		return handle;
	}

	void soundSetToneFrequency(int id, double frequency)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound != NULL && sound->hasWaveform && frequency > 0) ma_waveform_set_frequency(&sound->waveform, frequency);
	}

	void soundSetToneAmplitude(int id, float amplitude)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL) return;
		if (sound->hasWaveform) ma_waveform_set_amplitude(&sound->waveform, amplitude);
		if (sound->hasNoise) ma_noise_set_amplitude(&sound->noise, amplitude);
	}

	bool soundPlayAt(int id, double engineMilliseconds)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL) return false;
		ma_uint32 rate = ma_engine_get_sample_rate(&engine);
		ma_uint64 frame = (ma_uint64)(engineMilliseconds > 0 ? engineMilliseconds * rate / 1000.0 : 0);
		ma_sound_reset_stop_time_and_fade(&sound->sound);
		ma_sound_set_start_time_in_pcm_frames(&sound->sound, frame);
		if (!ma_sound_is_playing(&sound->sound)) resetStretch(sound);
		return startSound(sound) == MA_SUCCESS;
	}

	void soundStopAt(int id, double engineMilliseconds, double fadeMilliseconds)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL) return;
		ma_uint32 rate = ma_engine_get_sample_rate(&engine);
		ma_uint64 frame = (ma_uint64)(engineMilliseconds > 0 ? engineMilliseconds * rate / 1000.0 : 0);
		ma_uint64 fade = (ma_uint64)(fadeMilliseconds > 0 ? fadeMilliseconds * rate / 1000.0 : 0);
		ma_sound_set_stop_time_with_fade_in_pcm_frames(&sound->sound, frame, fade);
	}
}

namespace
{
	const ma_uint32 CAPTURE_CHUNK = 1024;

	ma_context captureContext;
	bool captureContextActive = false;
	ma_device captureDevice;
	bool captureDeviceActive = false;
	AudioWriter captureEncoder;
	std::atomic<bool> captureWriting(false);
	std::atomic<float> capturePeakValue(0.0f);
	std::atomic<ma_uint64> capturedFrames(0);
	std::vector<short> captureScratch;

	ma_context* inputContext()
	{
		if (contextActive) return &context;
		if (!captureContextActive) captureContextActive = ma_context_init(NULL, 0, NULL, &captureContext) == MA_SUCCESS;
		return captureContextActive ? &captureContext : NULL;
	}

	bool captureDevices(ma_device_info** infos, ma_uint32* count)
	{
		ma_context* current = inputContext();
		if (current == NULL) return false;
		return ma_context_get_devices(current, NULL, NULL, infos, count) == MA_SUCCESS;
	}

	std::atomic<bool> probeArmed(false);
	std::atomic<double> probeDetected(-1.0);
	std::atomic<float> probeThreshold(0.2f);
	std::atomic<double> probeArmedAt(0.0);

	void captureCallback(ma_device* device, void* output, const void* input, ma_uint32 frameCount)
	{
		(void)output;
		if (input == NULL) return;
		const double now = wallMilliseconds();
		const float* samples = (const float*)input;
		ma_uint32 channels = device->capture.channels;
		size_t total = (size_t)frameCount * channels;
		float peak = 0.0f;
		const bool armed = probeArmed.load(std::memory_order_acquire);
		const float threshold = probeThreshold.load(std::memory_order_relaxed);
		for (size_t i = 0; i < total; i++)
		{
			float value = fabsf(samples[i]);
			if (value > peak) peak = value;
			if (armed && value >= threshold)
			{
				const ma_uint32 rate = device->sampleRate > 0 ? device->sampleRate : 44100;
				const double frame = (double)(i / channels);
				const double at = now - ((double)frameCount - frame) * 1000.0 / rate;
				if (at >= probeArmedAt.load(std::memory_order_relaxed))
				{
					probeDetected.store(at, std::memory_order_release);
					probeArmed.store(false, std::memory_order_release);
				}
				break;
			}
		}
		float previous = capturePeakValue.load(std::memory_order_relaxed);
		while (peak > previous && !capturePeakValue.compare_exchange_weak(previous, peak, std::memory_order_relaxed)) {}

		if (!captureWriting.load(std::memory_order_acquire)) return;
		ma_uint32 done = 0;
		while (done < frameCount)
		{
			ma_uint32 chunk = frameCount - done < CAPTURE_CHUNK ? frameCount - done : CAPTURE_CHUNK;
			ma_pcm_f32_to_s16(captureScratch.data(), samples + (size_t)done * channels, (ma_uint64)chunk * channels, ma_dither_mode_none);
			captureEncoder.write(captureScratch.data(), chunk);
			done += chunk;
		}
		capturedFrames.fetch_add(frameCount, std::memory_order_relaxed);
	}
}

namespace hxminiaudio
{
	int captureDeviceCount()
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		ma_device_info* infos = NULL;
		ma_uint32 count = 0;
		return captureDevices(&infos, &count) ? (int)count : 0;
	}

	const char* captureDeviceNameAt(int index)
	{
		static char name[256];
		std::lock_guard<std::recursive_mutex> guard(lock);
		name[0] = '\0';
		ma_device_info* infos = NULL;
		ma_uint32 count = 0;
		if (!captureDevices(&infos, &count) || index < 0 || (ma_uint32)index >= count) return name;
		strncpy(name, infos[index].name, sizeof(name) - 1);
		name[sizeof(name) - 1] = '\0';
		return name;
	}

	bool captureDeviceIsDefault(int index)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		ma_device_info* infos = NULL;
		ma_uint32 count = 0;
		if (!captureDevices(&infos, &count) || index < 0 || (ma_uint32)index >= count) return false;
		return infos[index].isDefault != 0;
	}

	bool captureStart(const char* path, int deviceIndex, int sampleRate, int channels)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		captureStop();
		ma_context* current = inputContext();
		ma_device_config config = ma_device_config_init(ma_device_type_capture);
		config.capture.format = ma_format_f32;
		config.capture.channels = channels > 0 ? (ma_uint32)(channels > 2 ? 2 : channels) : 1;
		config.sampleRate = sampleRate > 0 ? (ma_uint32)sampleRate : 44100;
		config.dataCallback = captureCallback;
		ma_device_info* infos = NULL;
		ma_uint32 count = 0;
		if (deviceIndex >= 0 && captureDevices(&infos, &count) && (ma_uint32)deviceIndex < count) config.capture.pDeviceID = &infos[deviceIndex].id;
		if (ma_device_init(current, &config, &captureDevice) != MA_SUCCESS) return false;
		captureDeviceActive = true;

		capturedFrames.store(0);
		capturePeakValue.store(0.0f);
		if (path != NULL && path[0] != '\0')
		{
			captureScratch.assign((size_t)CAPTURE_CHUNK * captureDevice.capture.channels, 0);
			if (!captureEncoder.open(path, captureDevice.capture.channels, captureDevice.sampleRate))
			{
				ma_device_uninit(&captureDevice);
				captureDeviceActive = false;
				return false;
			}
			captureWriting.store(true, std::memory_order_release);
		}

		if (ma_device_start(&captureDevice) != MA_SUCCESS)
		{
			captureStop();
			return false;
		}
		return true;
	}

	double captureStop()
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (!captureDeviceActive) return 0;
		ma_uint32 rate = captureDevice.sampleRate;
		ma_device_uninit(&captureDevice);
		captureDeviceActive = false;
		bool writing = captureWriting.exchange(false);
		if (writing) captureEncoder.close();
		capturePeakValue.store(0.0f);
		return rate > 0 ? (double)capturedFrames.load() * 1000.0 / rate : 0;
	}

	bool captureActive()
	{
		return captureDeviceActive;
	}

	double wallTime()
	{
		return wallMilliseconds();
	}

	double engineWallAt(double engineMilliseconds)
	{
		if (!engineActive) return -1;
		const ma_uint32 rate = ma_engine_get_sample_rate(&engine);
		const double wall = outputWall.load(std::memory_order_acquire);
		if (rate == 0 || wall <= 0) return -1;
		const double frameMs = (double)outputFrame.load(std::memory_order_relaxed) * 1000.0 / rate;
		return wall + (engineMilliseconds - frameMs);
	}

	bool probeArm(float threshold)
	{
		if (!captureDeviceActive) return false;
		probeThreshold.store(threshold > 0 ? threshold : 0.2f);
		probeDetected.store(-1.0);
		probeArmedAt.store(wallMilliseconds());
		probeArmed.store(true, std::memory_order_release);
		return true;
	}

	void probeDisarm()
	{
		probeArmed.store(false, std::memory_order_release);
	}

	double probeResult()
	{
		return probeDetected.load(std::memory_order_acquire);
	}

	double capturePeriod()
	{
		if (!captureDeviceActive || captureDevice.capture.internalSampleRate == 0) return 0;
		return (double)captureDevice.capture.internalPeriodSizeInFrames * 1000.0 / captureDevice.capture.internalSampleRate;
	}

	double playbackPeriod()
	{
		if (!deviceActive || device.playback.internalSampleRate == 0) return 0;
		return (double)device.playback.internalPeriodSizeInFrames * 1000.0 / device.playback.internalSampleRate;
	}

	float captureLevel()
	{
		return capturePeakValue.exchange(0.0f, std::memory_order_relaxed);
	}

	double captureTime()
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (!captureDeviceActive || captureDevice.capture.internalSampleRate == 0) return 0;
		return (double)capturedFrames.load() * 1000.0 / captureDevice.sampleRate;
	}
}

namespace
{
	struct LoadJob
	{
		std::atomic<int> state;
		std::atomic<bool> cancelled;
		std::vector<unsigned char> data;
		std::string path;
		ma_uint32 sampleRate;
		ma_format format;
		void* pcm;
		ma_uint64 frames;
		ma_uint32 channels;

		~LoadJob()
		{
			if (pcm != NULL) ma_free(pcm, NULL);
		}
	};

	std::mutex jobLock;
	std::vector<std::shared_ptr<LoadJob>> jobs;
	int nextJob = 1;
	std::vector<int> jobIds;

	void runJob(std::shared_ptr<LoadJob> job)
	{
		ma_uint64 frames = 0;
		ma_uint32 channels = 0;
		ma_uint32 rate = 0;
		void* pcm = job->path.empty()
			? decodePcm(job->data.data(), job->data.size(), NULL, job->format, job->sampleRate, &frames, &channels, &rate)
			: decodePcm(NULL, 0, job->path.c_str(), job->format, job->sampleRate, &frames, &channels, &rate);
		job->data.clear();
		job->data.shrink_to_fit();
		if (pcm == NULL || job->cancelled.load(std::memory_order_relaxed))
		{
			if (pcm != NULL) ma_free(pcm, NULL);
			job->state.store(-1, std::memory_order_release);
			return;
		}
		job->pcm = pcm;
		job->frames = frames;
		job->channels = channels;
		job->sampleRate = rate;
		job->state.store(1, std::memory_order_release);
	}

	int startJob(std::shared_ptr<LoadJob> job)
	{
		job->state.store(0);
		job->cancelled.store(false);
		job->pcm = NULL;
		job->frames = 0;
		job->channels = 0;
		int id;
		{
			std::lock_guard<std::mutex> guard(jobLock);
			id = nextJob++;
			if (nextJob > 0x3FFFFFFF) nextJob = 1;
			jobs.push_back(job);
			jobIds.push_back(id);
		}
		try
		{
			std::thread(runJob, job).detach();
		}
		catch (...)
		{
			job->state.store(-1);
		}
		return id;
	}

	std::shared_ptr<LoadJob> findJob(int id, bool remove)
	{
		std::lock_guard<std::mutex> guard(jobLock);
		for (size_t i = 0; i < jobIds.size(); i++)
		{
			if (jobIds[i] != id) continue;
			std::shared_ptr<LoadJob> job = jobs[i];
			if (remove)
			{
				jobs.erase(jobs.begin() + i);
				jobIds.erase(jobIds.begin() + i);
			}
			return job;
		}
		return std::shared_ptr<LoadJob>();
	}

	int soundFromPcm(void* pcm, ma_format format, ma_uint64 frames, ma_uint32 channels, ma_uint32 sampleRate, int group)
	{
		Sound* sound = newSound();
		sound->pcm = pcm;
		sound->pcmFormat = format;
		sound->pcmFrames = frames;
		sound->pcmChannels = channels;
		if (ma_audio_buffer_ref_init(format, channels, pcm, frames, &sound->bufferRef) != MA_SUCCESS)
		{
			ma_free(pcm, NULL);
			delete sound;
			return -1;
		}
		sound->bufferRef.sampleRate = sampleRate;
		sound->hasBufferRef = true;
		ma_uint32 flags = MA_SOUND_FLAG_NO_SPATIALIZATION | MA_SOUND_FLAG_NO_DEFAULT_ATTACHMENT;
		if (ma_sound_init_from_data_source(&engine, &sound->bufferRef, flags, NULL, &sound->sound) != MA_SUCCESS)
		{
			ma_audio_buffer_ref_uninit(&sound->bufferRef);
			ma_free(pcm, NULL);
			delete sound;
			return -1;
		}
		attachSound(sound, group);
		int handle = storeSound(sound);
		if (handle < 0) destroySound(sound);
		return handle;
	}

	ma_uint64 safeStartFrame(double delayMilliseconds)
	{
		ma_uint32 rate = ma_engine_get_sample_rate(&engine);
		ma_uint64 period = 0;
		ma_device* current = ma_engine_get_device(&engine);
		if (current != NULL) period = current->playback.internalPeriodSizeInFrames;
		ma_uint64 minimum = period * 2 > 256 ? period * 2 : 256;
		ma_uint64 delay = (ma_uint64)(delayMilliseconds > 0 ? delayMilliseconds * rate / 1000.0 : 0);
		if (delay < minimum) delay = minimum;
		return ma_engine_get_time_in_pcm_frames(&engine) + delay;
	}
}

namespace hxminiaudio
{
	void soundSetSpeed(int id, float speed, bool keepPitch)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL) return;
		sound->speed = speed < 0.25f ? 0.25f : (speed > 4.0f ? 4.0f : speed);
		sound->keepPitch = keepPitch;
		applyRate(sound);
	}

	float soundGetSpeed(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		return sound != NULL ? sound->speed : 1.0f;
	}

	void soundSetPitchShift(int id, float semitones)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL) return;
		if (semitones < -24.0f) semitones = -24.0f;
		if (semitones > 24.0f) semitones = 24.0f;
		sound->shift = powf(2.0f, semitones / 12.0f);
		applyRate(sound);
	}

	float soundGetPitchShift(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		return sound != NULL ? 12.0f * log2f(sound->shift) : 0.0f;
	}

	double soundGetStretchLatency(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL || sound->stretch == NULL || sound->stretch->bypassed) return 0.0;
		ma_uint32 rate = ma_engine_get_sample_rate(&engine);
		return rate > 0 ? sound->stretch->latency.load(std::memory_order_relaxed) * 1000.0 / rate : 0.0;
	}

	double soundsPlayTogether(const int* ids, int count, double fromMilliseconds, double delayMilliseconds)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (!engineActive || ids == NULL || count <= 0) return -1;
		ma_uint64 frame = safeStartFrame(delayMilliseconds);
		for (int i = 0; i < count; i++)
		{
			Sound* sound = findSound(ids[i]);
			if (sound == NULL) continue;
			if (fromMilliseconds >= 0) soundSeek(ids[i], fromMilliseconds);
			ma_sound_reset_stop_time_and_fade(&sound->sound);
			ma_sound_set_start_time_in_pcm_frames(&sound->sound, frame);
			resetStretch(sound);
			startSound(sound);
		}
		return (double)frame * 1000.0 / ma_engine_get_sample_rate(&engine);
	}

	double soundsStopTogether(const int* ids, int count, double delayMilliseconds)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (!engineActive || ids == NULL || count <= 0) return -1;
		ma_uint64 frame = safeStartFrame(delayMilliseconds);
		for (int i = 0; i < count; i++)
		{
			Sound* sound = findSound(ids[i]);
			if (sound != NULL) ma_sound_set_stop_time_in_pcm_frames(&sound->sound, frame);
		}
		return (double)frame * 1000.0 / ma_engine_get_sample_rate(&engine);
	}

	double soundsDrift(const int* ids, int count)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (ids == NULL || count < 2) return 0;
		double low = 1e300;
		double high = -1e300;
		for (int i = 0; i < count; i++)
		{
			Sound* sound = findSound(ids[i]);
			if (sound == NULL || ma_sound_at_end(&sound->sound)) continue;
			ma_uint64 cursor = 0;
			if (ma_sound_get_cursor_in_pcm_frames(&sound->sound, &cursor) != MA_SUCCESS) continue;
			double time = (double)cursor * 1000.0 / soundRate(sound);
			if (time < low) low = time;
			if (time > high) high = time;
		}
		return high >= low ? high - low : 0;
	}

	int soundLoadPcm(const unsigned char* data, int byteLength, int bitsPerSample, int channels, int sampleRate, int group)
	{
		if (data == NULL || byteLength <= 0 || channels <= 0 || channels > 8 || sampleRate <= 0 || !engineInit()) return -1;
		int bytes = bitsPerSample / 8;
		if (bytes < 1 || bytes > 4 || bitsPerSample % 8 != 0) return -1;
		ma_uint64 frames = (ma_uint64)byteLength / ((ma_uint64)bytes * channels);
		if (frames == 0) return -1;
		size_t samples = (size_t)frames * channels;
		if (compactMemory.load() && bitsPerSample <= 16)
		{
			short* compact = (short*)ma_malloc(samples * sizeof(short), NULL);
			if (compact == NULL) return -1;
			for (size_t i = 0; i < samples; i++)
			{
				float value = sampleAt(data, bitsPerSample, (int)i) * 32768.0f;
				compact[i] = (short)(value > 32767.0f ? 32767.0f : (value < -32768.0f ? -32768.0f : value));
			}
			std::lock_guard<std::recursive_mutex> guard(lock);
			return soundFromPcm(compact, ma_format_s16, frames, (ma_uint32)channels, (ma_uint32)sampleRate, group);
		}
		float* pcm = (float*)ma_malloc(samples * sizeof(float), NULL);
		if (pcm == NULL) return -1;
		for (size_t i = 0; i < samples; i++) pcm[i] = sampleAt(data, bitsPerSample, (int)i);
		std::lock_guard<std::recursive_mutex> guard(lock);
		return soundFromPcm(pcm, ma_format_f32, frames, (ma_uint32)channels, (ma_uint32)sampleRate, group);
	}

	int streamCreate(int channels, int sampleRate, double bufferMilliseconds, int group)
	{
		if (channels <= 0 || channels > 8 || sampleRate <= 0 || !engineInit()) return -1;
		std::lock_guard<std::recursive_mutex> guard(lock);
		PushStream* stream = new PushStream();
		stream->channels = (ma_uint32)channels;
		stream->sampleRate = (ma_uint32)sampleRate;
		stream->cursor.store(0);
		stream->underruns.store(0);
		stream->clearRequested.store(false);
		stream->starving = false;
		stream->fed = false;
		double milliseconds = bufferMilliseconds < 20 ? 20 : (bufferMilliseconds > 10000 ? 10000 : bufferMilliseconds);
		ma_uint32 capacity = (ma_uint32)(milliseconds * sampleRate / 1000.0);
		if (ma_pcm_rb_init(ma_format_f32, stream->channels, capacity, NULL, NULL, &stream->ring) != MA_SUCCESS)
		{
			delete stream;
			return -1;
		}
		ma_data_source_config config = ma_data_source_config_init();
		config.vtable = &pushVTable;
		if (ma_data_source_init(&config, &stream->base) != MA_SUCCESS)
		{
			ma_pcm_rb_uninit(&stream->ring);
			delete stream;
			return -1;
		}
		Sound* sound = newSound();
		sound->push = stream;
		ma_uint32 flags = MA_SOUND_FLAG_NO_SPATIALIZATION | MA_SOUND_FLAG_NO_DEFAULT_ATTACHMENT;
		if (ma_sound_init_from_data_source(&engine, &stream->base, flags, NULL, &sound->sound) != MA_SUCCESS)
		{
			sound->push = NULL;
			ma_pcm_rb_uninit(&stream->ring);
			ma_data_source_uninit(&stream->base);
			delete stream;
			delete sound;
			return -1;
		}
		attachSound(sound, group);
		int handle = storeSound(sound);
		if (handle < 0) destroySound(sound);
		return handle;
	}

	static int streamWrite(PushStream* stream, const float* data, int frames)
	{
		int written = 0;
		while (written < frames)
		{
			ma_uint32 chunk = (ma_uint32)(frames - written);
			void* buffer = NULL;
			if (ma_pcm_rb_acquire_write(&stream->ring, &chunk, &buffer) != MA_SUCCESS || chunk == 0) break;
			memcpy(buffer, data + (size_t)written * stream->channels, (size_t)chunk * stream->channels * sizeof(float));
			ma_pcm_rb_commit_write(&stream->ring, chunk);
			written += (int)chunk;
		}
		return written;
	}

	int streamPushFloat(int id, const float* data, int frames)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL || sound->push == NULL || data == NULL || frames <= 0) return 0;
		return streamWrite(sound->push, data, frames);
	}

	int streamPush(int id, const unsigned char* data, int byteLength, int bitsPerSample)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL || sound->push == NULL || data == NULL || byteLength <= 0) return 0;
		int bytes = bitsPerSample / 8;
		if (bytes < 1 || bytes > 4 || bitsPerSample % 8 != 0) return 0;
		ma_uint32 channels = sound->push->channels;
		int frames = byteLength / (bytes * (int)channels);
		if (frames <= 0) return 0;
		std::vector<float> converted((size_t)frames * channels);
		for (size_t i = 0; i < converted.size(); i++) converted[i] = sampleAt(data, bitsPerSample, (int)i);
		return streamWrite(sound->push, converted.data(), frames);
	}

	double streamQueued(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL || sound->push == NULL) return 0;
		return (double)ma_pcm_rb_available_read(&sound->push->ring) * 1000.0 / sound->push->sampleRate;
	}

	double streamSpace(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL || sound->push == NULL) return 0;
		return (double)ma_pcm_rb_available_write(&sound->push->ring) * 1000.0 / sound->push->sampleRate;
	}

	int streamUnderruns(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		return sound != NULL && sound->push != NULL ? sound->push->underruns.load(std::memory_order_relaxed) : 0;
	}

	void streamClear(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound != NULL && sound->push != NULL) sound->push->clearRequested.store(true, std::memory_order_release);
	}

	int loadAsyncMemory(const unsigned char* data, int size)
	{
		if (data == NULL || size <= 0 || !engineInit()) return -1;
		std::shared_ptr<LoadJob> job = std::make_shared<LoadJob>();
		job->pcm = NULL;
		job->data.assign(data, data + size);
		job->format = decodeFormat();
		job->sampleRate = compactMemory.load() ? 0 : ma_engine_get_sample_rate(&engine);
		return startJob(job);
	}

	int loadAsyncFile(const char* path)
	{
		if (path == NULL || path[0] == 0 || !engineInit()) return -1;
		std::shared_ptr<LoadJob> job = std::make_shared<LoadJob>();
		job->pcm = NULL;
		job->path = path;
		job->format = decodeFormat();
		job->sampleRate = compactMemory.load() ? 0 : ma_engine_get_sample_rate(&engine);
		return startJob(job);
	}

	int jobState(int id)
	{
		std::shared_ptr<LoadJob> job = findJob(id, false);
		return job ? job->state.load(std::memory_order_acquire) : -1;
	}

	int jobTake(int id, int group)
	{
		std::shared_ptr<LoadJob> job = findJob(id, false);
		if (!job || job->state.load(std::memory_order_acquire) != 1) return -1;
		findJob(id, true);
		void* pcm = job->pcm;
		job->pcm = NULL;
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (!engineActive)
		{
			ma_free(pcm, NULL);
			return -1;
		}
		return soundFromPcm(pcm, job->format, job->frames, job->channels, job->sampleRate, group);
	}

	void jobCancel(int id)
	{
		std::shared_ptr<LoadJob> job = findJob(id, true);
		if (!job) return;
		job->cancelled.store(true, std::memory_order_relaxed);
	}
}

namespace hxminiaudio
{
	void engineSetCompactMemory(bool enabled)
	{
		compactMemory.store(enabled);
	}

	bool engineCompactMemory()
	{
		return compactMemory.load();
	}

	void engineSetBackends(const char* names)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		backendPreference = names != NULL ? names : "";
	}

	void engineSetSmooth(bool enabled)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		smoothSounds.store(enabled);
		if (engineActive) engine.defaultVolumeSmoothTimeInPCMFrames = enabled ? 256 : 0;
	}

	void engineSetBestResampling(bool enabled)
	{
		bestResampling.store(enabled);
	}

	void engineSetExclusive(bool enabled)
	{
		exclusiveMode.store(enabled);
	}

	bool engineExclusive()
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		return engineActive && deviceActive && exclusiveActive;
	}

	void engineSetOutputOffset(double milliseconds)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		outputOffset = milliseconds;
		lastOutputTime = -1.0;
	}

	double engineOutputOffset()
	{
		return outputOffset;
	}

	double engineOutputTime()
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		if (!engineActive) return 0;
		const ma_uint32 rate = ma_engine_get_sample_rate(&engine);
		if (rate == 0) return 0;
		const double wall = outputWall.load(std::memory_order_acquire);
		const double mixed = (double)ma_engine_get_time_in_pcm_frames(&engine) * 1000.0 / rate;
		double heard;
		if (wall <= 0 || suspended)
		{
			heard = mixed - engineLatency();
		}
		else
		{
			const double frameMs = (double)outputFrame.load(std::memory_order_relaxed) * 1000.0 / rate;
			const double chunk = (double)outputFrames.load(std::memory_order_relaxed) * 1000.0 / rate;
			double elapsed = wallMilliseconds() - wall;
			if (elapsed < 0) elapsed = 0;
			if (elapsed > chunk * 2.0 + 5.0) elapsed = chunk * 2.0 + 5.0;
			heard = frameMs + elapsed - engineLatency();
		}
		heard += outputOffset - routeLatency.load(std::memory_order_relaxed);
		if (heard < 0) heard = 0;
		if (lastOutputTime >= 0 && heard < lastOutputTime && lastOutputTime - heard < 50.0) heard = lastOutputTime;
		lastOutputTime = heard;
		return heard;
	}

	float engineLoad()
	{
		return callbackLoad.load(std::memory_order_relaxed);
	}

	float engineLoadPeak()
	{
		return callbackLoadPeak.load(std::memory_order_relaxed);
	}

	double engineLongestCallback()
	{
		return callbackLongest.load(std::memory_order_relaxed);
	}

	int engineCallbacks()
	{
		return callbackCount.load(std::memory_order_relaxed);
	}

	int engineOverloads()
	{
		return callbackOverloads.load(std::memory_order_relaxed);
	}

	int engineLateCallbacks()
	{
		return callbackLate.load(std::memory_order_relaxed);
	}

	void engineResetStats()
	{
		resetCallbackStats();
	}

	int engineVoices()
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		int playing = 0;
		for (Sound* sound : sounds) if (sound != NULL && ma_sound_is_playing(&sound->sound)) playing++;
		return playing;
	}

	double engineMemoryBytes()
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		std::vector<const void*> seen;
		double total = 0;
		for (Sound* sound : sounds) if (sound != NULL) total += soundBytes(sound, &seen);
		return total;
	}

	double soundMemoryBytes(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		return sound != NULL ? soundBytes(sound, NULL) : 0;
	}

	bool soundIsStreamed(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Sound* sound = findSound(id);
		if (sound == NULL) return false;
		ma_resource_manager_data_source* managed = sound->sound.pResourceManagerDataSource;
		return (managed != NULL && (managed->flags & MA_RESOURCE_MANAGER_DATA_SOURCE_FLAG_STREAM) != 0) || sound->hasDecoder || sound->push != NULL;
	}

	int soundPlayingIds(int* out, int capacity)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		int count = 0;
		for (size_t i = 0; i < sounds.size(); i++)
		{
			Sound* sound = sounds[i];
			if (sound == NULL || !ma_sound_is_playing(&sound->sound)) continue;
			if (count < capacity && out != NULL) out[count] = makeHandle((int)i, soundGenerations[i]);
			count++;
		}
		return count;
	}
}

namespace hxminiaudio
{
	bool effectSetGraphicBand(int groupId, int index, float gainDb)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL || index < 0 || index >= GRAPHIC_BANDS) return false;
		lockEffects(effects);
		Biquad& filter = effects->graphic[index];
		bool on = gainDb != 0.0f;
		if (on)
		{
			if (!filter.on)
			{
				memset(filter.z1, 0, sizeof(filter.z1));
				memset(filter.z2, 0, sizeof(filter.z2));
			}
			biquadDesign(filter, 0, GRAPHIC_FREQUENCIES[index], gainDb, 1.41, (double)effects->sampleRate);
		}
		filter.on = on;
		bool any = false;
		for (int i = 0; i < GRAPHIC_BANDS; i++) any = any || effects->graphic[i].on;
		effects->graphicOn = any;
		unlockEffects(effects);
		return true;
	}

	double graphicFrequency(int index)
	{
		return index >= 0 && index < GRAPHIC_BANDS ? GRAPHIC_FREQUENCIES[index] : 0.0;
	}

	bool effectSetLookaheadLimiter(int groupId, float ceilingDb, float lookaheadMilliseconds, float releaseMilliseconds)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return false;
		LookLimiter* limiter = NULL;
		if (lookaheadMilliseconds > 0.0f && releaseMilliseconds > 0.0f)
		{
			const float milliseconds = lookaheadMilliseconds > 50.0f ? 50.0f : lookaheadMilliseconds;
			ma_uint32 frames = (ma_uint32)(milliseconds * effects->sampleRate / 1000.0f);
			if (frames < 1) frames = 1;
			limiter = createLookLimiter(frames, effects->channels, decibelsToGain(ceilingDb > 0.0f ? 0.0f : ceilingDb), timeCoefficient(releaseMilliseconds, effects->sampleRate));
		}
		lockEffects(effects);
		LookLimiter* old = effects->look;
		effects->look = limiter;
		if (!effects->compOn && !effects->limitOn && limiter == NULL) effects->reduction.store(0.0f);
		unlockEffects(effects);
		delete old;
		return true;
	}

	bool effectSetVirtualBass(int groupId, float amount, double cutoffHz, bool cut)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return false;
		VirtualBass* made = amount > 0.0f && effects->virtualBass == NULL ? new VirtualBass() : NULL;
		VirtualBass* old = NULL;
		lockEffects(effects);
		if (made != NULL) effects->virtualBass = made;
		if (amount > 0.0f)
		{
			const double cutoff = cutoffHz < 40.0 ? 40.0 : (cutoffHz > 400.0 ? 400.0 : cutoffHz);
			effects->virtualBass->amount = amount > 2.0f ? 2.0f : amount;
			effects->virtualBass->cut = cut;
			virtualBassDesign(*effects->virtualBass, cutoff, effects->sampleRate);
		}
		else
		{
			old = effects->virtualBass;
			effects->virtualBass = NULL;
		}
		unlockEffects(effects);
		delete old;
		return true;
	}

	bool effectSetCrossfeed(int groupId, float amount, double cutoffHz)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL || effects->channels != 2) return false;
		Crossfeed* made = amount > 0.0f && effects->crossfeed == NULL ? new Crossfeed() : NULL;
		Crossfeed* old = NULL;
		lockEffects(effects);
		if (made != NULL) effects->crossfeed = made;
		if (amount > 0.0f)
		{
			const double cutoff = cutoffHz < 200.0 ? 200.0 : (cutoffHz > 4000.0 ? 4000.0 : cutoffHz);
			effects->crossfeed->amount = amount > 1.0f ? 1.0f : amount;
			effects->crossfeed->keep = (float)std::exp(-2.0 * MA_PI_D * cutoff / effects->sampleRate);
			effects->crossfeed->delay = (float)std::fmin(HEAD_LINE - 4.0, 0.00025 * effects->sampleRate);
		}
		else
		{
			old = effects->crossfeed;
			effects->crossfeed = NULL;
		}
		unlockEffects(effects);
		delete old;
		return true;
	}

	bool effectSetOrbit(int groupId, float amount, double degrees, double degreesPerSecond)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL || effects->channels != 2) return false;
		Orbit* made = amount > 0.0f && effects->orbit == NULL ? new Orbit() : NULL;
		Orbit* old = NULL;
		lockEffects(effects);
		const bool fresh = made != NULL;
		if (fresh) effects->orbit = made;
		if (amount > 0.0f)
		{
			effects->orbit->amount = amount > 1.0f ? 1.0f : amount;
			if (fresh || degreesPerSecond == 0.0) effects->orbit->angle = degrees * MA_PI_D / 180.0;
			effects->orbit->turn = degreesPerSecond * MA_PI_D / 180.0;
		}
		else
		{
			old = effects->orbit;
			effects->orbit = NULL;
		}
		unlockEffects(effects);
		delete old;
		return true;
	}

	double effectOrbitAngle(int groupId)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return 0.0;
		lockEffects(effects);
		const double angle = effects->orbit != NULL ? effects->orbit->angle * 180.0 / MA_PI_D : 0.0;
		unlockEffects(effects);
		return angle;
	}

	double effectLookaheadLatency(int groupId)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL || effects->look == NULL || effects->sampleRate == 0) return 0;
		return effects->look->frames * 1000.0 / effects->sampleRate;
	}

	bool installConvolver(EffectNode* effects, Convolver* convolver)
	{
		lockEffects(effects);
		Convolver* old = effects->convolver;
		effects->convolver = convolver;
		unlockEffects(effects);
		delete old;
		return true;
	}

	bool effectSetConvolution(int groupId, const unsigned char* data, int size, float wet, float dry, double maxSeconds)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return false;
		if (data == NULL || size <= 0 || wet <= 0.0f) return installConvolver(effects, NULL);
		ma_uint64 frames = 0;
		ma_uint32 channels = 0;
		ma_uint32 rate = 0;
		float* ir = (float*)decodePcm(data, (size_t)size, NULL, ma_format_f32, effects->sampleRate, &frames, &channels, &rate);
		if (ir == NULL) return false;
		ma_uint64 limit = (ma_uint64)((maxSeconds > 0 ? maxSeconds : 2.0) * effects->sampleRate);
		if (frames > limit) frames = limit;
		Convolver* convolver = createConvolver(ir, frames, channels, wet, dry);
		ma_free(ir, NULL);
		return convolver != NULL && installConvolver(effects, convolver);
	}

	bool effectSetConvolutionRoom(int groupId, double seconds, float damping, float wet, float dry, int seed)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL) return false;
		if (seconds <= 0 || wet <= 0.0f) return installConvolver(effects, NULL);
		if (seconds > 6.0) seconds = 6.0;
		ma_uint32 rate = effects->sampleRate;
		ma_uint64 frames = (ma_uint64)(seconds * rate);
		std::vector<float> ir((size_t)frames * 2);
		ma_uint32 state = seed != 0 ? (ma_uint32)seed : 0x9E3779B9u;
		float lowL = 0.0f, lowR = 0.0f;
		float clampedDamping = damping < 0 ? 0 : (damping > 0.99f ? 0.99f : damping);
		for (ma_uint64 i = 0; i < frames; i++)
		{
			double t = (double)i / rate;
			float envelope = (float)std::exp(-6.9 * t / seconds);
			float progress = (float)(t / seconds);
			float smoothing = clampedDamping * progress;
			state ^= state << 13; state ^= state >> 17; state ^= state << 5;
			float noiseL = ((state & 0xFFFF) / 32768.0f) - 1.0f;
			state ^= state << 13; state ^= state >> 17; state ^= state << 5;
			float noiseR = ((state & 0xFFFF) / 32768.0f) - 1.0f;
			lowL = lowL * smoothing + noiseL * (1.0f - smoothing);
			lowR = lowR * smoothing + noiseR * (1.0f - smoothing);
			float early = i < rate / 50 ? 0.0f : 1.0f;
			ir[(size_t)i * 2] = lowL * envelope * early;
			ir[(size_t)i * 2 + 1] = lowR * envelope * early;
		}
		ir[0] = 0.0f;
		Convolver* convolver = createConvolver(ir.data(), frames, 2, wet, dry);
		return convolver != NULL && installConvolver(effects, convolver);
	}

	bool effectSetConvolutionMix(int groupId, float wet, float dry)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL || effects->convolver == NULL) return false;
		lockEffects(effects);
		effects->convolver->wet = wet;
		effects->convolver->dry = dry;
		unlockEffects(effects);
		return true;
	}

	double effectConvolutionLength(int groupId)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		EffectNode* effects = findEffects(groupId);
		if (effects == NULL || effects->convolver == NULL || effects->sampleRate == 0) return 0;
		return (double)effects->convolver->partitions * effects->convolver->block * 1000.0 / effects->sampleRate;
	}
}

namespace
{
	struct KFilter
	{
		double b0, b1, b2, a1, a2;
		double z1[8];
		double z2[8];

		double run(int channel, double input)
		{
			double output = b0 * input + z1[channel];
			z1[channel] = b1 * input - a1 * output + z2[channel];
			z2[channel] = b2 * input - a2 * output;
			return output;
		}
	};

	void kWeighting(double rate, KFilter& shelf, KFilter& highPass)
	{
		memset(&shelf, 0, sizeof(shelf));
		memset(&highPass, 0, sizeof(highPass));
		double f0 = 1681.974450955533;
		double gain = 3.999843853973347;
		double q = 0.7071752369554196;
		double k = std::tan(MA_PI_D * f0 / rate);
		double vh = std::pow(10.0, gain / 20.0);
		double vb = std::pow(vh, 0.4996667741545416);
		double a0 = 1.0 + k / q + k * k;
		shelf.b0 = (vh + vb * k / q + k * k) / a0;
		shelf.b1 = 2.0 * (k * k - vh) / a0;
		shelf.b2 = (vh - vb * k / q + k * k) / a0;
		shelf.a1 = 2.0 * (k * k - 1.0) / a0;
		shelf.a2 = (1.0 - k / q + k * k) / a0;
		f0 = 38.13547087602444;
		q = 0.5003270373238773;
		k = std::tan(MA_PI_D * f0 / rate);
		a0 = 1.0 + k / q + k * k;
		highPass.b0 = 1.0 / a0;
		highPass.b1 = -2.0 / a0;
		highPass.b2 = 1.0 / a0;
		highPass.a1 = 2.0 * (k * k - 1.0) / a0;
		highPass.a2 = (1.0 - k / q + k * k) / a0;
	}

	double channelWeight(ma_uint32 channels, ma_uint32 channel)
	{
		if (channels == 6)
		{
			if (channel == 3) return 0.0;
			if (channel >= 4) return 1.41;
		}
		return 1.0;
	}

	double lufs(double power)
	{
		return power > 0 ? -0.691 + 10.0 * std::log10(power) : -200.0;
	}

	double gatedLoudness(const std::vector<double>& blocks, double relativeOffset, std::vector<double>* kept)
	{
		double sum = 0.0;
		int count = 0;
		for (double power : blocks)
		{
			if (lufs(power) > -70.0)
			{
				sum += power;
				count++;
			}
		}
		if (count == 0) return -200.0;
		double threshold = lufs(sum / count) + relativeOffset;
		sum = 0.0;
		count = 0;
		for (double power : blocks)
		{
			double level = lufs(power);
			if (level > -70.0 && level > threshold)
			{
				sum += power;
				count++;
				if (kept != NULL) kept->push_back(level);
			}
		}
		return count > 0 ? lufs(sum / count) : -200.0;
	}

	double truePeak(const std::vector<float>& data, ma_uint32 channels)
	{
		const int taps = 12;
		const int phases = 4;
		static double kernel[phases][taps * 2];
		static bool ready = false;
		if (!ready)
		{
			for (int phase = 0; phase < phases; phase++)
			{
				double offset = (double)phase / phases;
				for (int t = -taps; t < taps; t++)
				{
					double x = t + 1 - offset;
					double sinc = std::fabs(x) < 1e-9 ? 1.0 : std::sin(MA_PI_D * x) / (MA_PI_D * x);
					double window = 0.5 + 0.5 * std::cos(MA_PI_D * x / (taps + 1));
					kernel[phase][t + taps] = sinc * window;
				}
			}
			ready = true;
		}
		size_t frames = data.size() / channels;
		double peak = 0.0;
		for (ma_uint32 c = 0; c < channels; c++)
		{
			for (size_t i = 0; i < frames; i++)
			{
				double sample = std::fabs(data[i * channels + c]);
				if (sample > peak) peak = sample;
				if (i + taps >= frames || i < (size_t)taps) continue;
				for (int phase = 1; phase < phases; phase++)
				{
					double value = 0.0;
					for (int t = -taps; t < taps; t++) value += data[(i + t) * channels + c] * kernel[phase][t + taps];
					if (std::fabs(value) > peak) peak = std::fabs(value);
				}
			}
		}
		return peak;
	}

	bool measureLoudness(const std::vector<float>& data, ma_uint32 rate, ma_uint32 channels, double* out)
	{
		if (rate == 0 || channels == 0 || channels > 8 || data.empty()) return false;
		size_t frames = data.size() / channels;
		KFilter shelf, highPass;
		kWeighting(rate, shelf, highPass);
		size_t hop = rate / 10;
		size_t hops = frames / hop;
		std::vector<double> hopPower(hops, 0.0);
		double samplePeak = 0.0;
		for (size_t h = 0; h < hops; h++)
		{
			double total = 0.0;
			for (ma_uint32 c = 0; c < channels; c++)
			{
				double weight = channelWeight(channels, c);
				double sum = 0.0;
				for (size_t i = h * hop; i < (h + 1) * hop; i++)
				{
					double sample = data[i * channels + c];
					if (std::fabs(sample) > samplePeak) samplePeak = std::fabs(sample);
					double filtered = highPass.run((int)c, shelf.run((int)c, sample));
					sum += filtered * filtered;
				}
				total += weight * sum / hop;
			}
			hopPower[h] = total;
		}
		std::vector<double> momentary;
		std::vector<double> shortTerm;
		double momentaryMax = -200.0;
		double shortMax = -200.0;
		for (size_t h = 0; h + 4 <= hops; h++)
		{
			double power = (hopPower[h] + hopPower[h + 1] + hopPower[h + 2] + hopPower[h + 3]) / 4.0;
			momentary.push_back(power);
			if (lufs(power) > momentaryMax) momentaryMax = lufs(power);
		}
		for (size_t h = 0; h + 30 <= hops; h++)
		{
			double power = 0.0;
			for (size_t k = 0; k < 30; k++) power += hopPower[h + k];
			power /= 30.0;
			if (lufs(power) > shortMax) shortMax = lufs(power);
			if (h % 10 == 0) shortTerm.push_back(power);
		}
		double integrated = gatedLoudness(momentary, -10.0, NULL);
		std::vector<double> levels;
		gatedLoudness(shortTerm, -20.0, &levels);
		double range = 0.0;
		if (levels.size() >= 2)
		{
			std::sort(levels.begin(), levels.end());
			double low = levels[(size_t)((levels.size() - 1) * 0.10 + 0.5)];
			double high = levels[(size_t)((levels.size() - 1) * 0.95 + 0.5)];
			range = high - low;
		}
		double peak = truePeak(data, channels);
		out[0] = integrated;
		out[1] = range;
		out[2] = shortMax;
		out[3] = momentaryMax;
		out[4] = samplePeak > 0 ? 20.0 * std::log10(samplePeak) : -200.0;
		out[5] = peak > 0 ? 20.0 * std::log10(peak) : -200.0;
		return true;
	}

	bool monoAt(const char* path, ma_uint32 rate, std::vector<float>& mono)
	{
		ma_uint32 outRate = 0, outChannels = 0;
		return hxminiaudio::decodeAll(path, rate, 1, mono, &outRate, &outChannels) && !mono.empty();
	}

	void spectrumFrames(const std::vector<float>& mono, size_t size, size_t hop, std::vector<std::vector<float>>& frames)
	{
		std::vector<float> window(size);
		for (size_t i = 0; i < size; i++) window[i] = (float)(0.5 - 0.5 * std::cos(2.0 * MA_PI_D * i / (size - 1)));
		std::vector<float> re(size), im(size);
		for (size_t start = 0; start + size <= mono.size(); start += hop)
		{
			for (size_t i = 0; i < size; i++)
			{
				re[i] = mono[start + i] * window[i];
				im[i] = 0.0f;
			}
			fft(re, im);
			std::vector<float> magnitude(size / 2);
			for (size_t b = 0; b < size / 2; b++) magnitude[b] = std::sqrt(re[b] * re[b] + im[b] * im[b]);
			frames.push_back(std::move(magnitude));
		}
	}
}

namespace hxminiaudio
{
	int musicLoudness(const char* path, double* out)
	{
		std::vector<float> data;
		ma_uint32 rate = 0, channels = 0;
		if (out == NULL || !decodeAll(path, 0, 0, data, &rate, &channels)) return 0;
		return measureLoudness(data, rate, channels, out) ? 1 : 0;
	}

	double musicNormalize(const char* inPath, const char* outPath, double targetLufs, double truePeakDb)
	{
		std::vector<float> data;
		ma_uint32 rate = 0, channels = 0;
		if (outPath == NULL || !decodeAll(inPath, 0, 0, data, &rate, &channels)) return -1000;
		double stats[6];
		if (!measureLoudness(data, rate, channels, stats) || stats[0] <= -199.0) return -1000;
		double gain = targetLufs - stats[0];
		if (stats[5] + gain > truePeakDb) gain = truePeakDb - stats[5];
		float factor = (float)std::pow(10.0, gain / 20.0);
		for (float& sample : data) sample *= factor;
		if (writeAudio(outPath, data.data(), data.size() / channels, channels, rate) < 0) return -1000;
		return gain;
	}

	int musicSilence(const char* path, float thresholdDb, double* out)
	{
		std::vector<float> data;
		ma_uint32 rate = 0, channels = 0;
		if (out == NULL || !decodeAll(path, 0, 0, data, &rate, &channels) || channels == 0) return 0;
		size_t frames = data.size() / channels;
		size_t window = rate / 100 > 0 ? rate / 100 : 1;
		double threshold = std::pow(10.0, thresholdDb / 20.0);
		long first = -1, last = -1;
		for (size_t start = 0; start < frames; start += window)
		{
			size_t end = start + window < frames ? start + window : frames;
			double sum = 0.0;
			for (size_t i = start; i < end; i++)
				for (ma_uint32 c = 0; c < channels; c++) sum += (double)data[i * channels + c] * data[i * channels + c];
			double rms = std::sqrt(sum / ((end - start) * channels));
			if (rms >= threshold)
			{
				if (first < 0) first = (long)start;
				last = (long)end;
			}
		}
		double length = frames * 1000.0 / rate;
		out[0] = first < 0 ? length : first * 1000.0 / rate;
		out[1] = last < 0 ? length : last * 1000.0 / rate;
		out[2] = length;
		return 1;
	}

	int musicKey(const char* path, double* out)
	{
		const ma_uint32 rate = 11025;
		std::vector<float> mono;
		if (out == NULL || !monoAt(path, rate, mono)) return 0;
		const size_t size = 4096;
		std::vector<std::vector<float>> frames;
		spectrumFrames(mono, size, size / 2, frames);
		if (frames.empty()) return 0;
		double chroma[12] = {0};
		for (const std::vector<float>& magnitude : frames)
		{
			for (size_t b = 1; b < magnitude.size(); b++)
			{
				double frequency = (double)b * rate / size;
				if (frequency < 55.0 || frequency > 2000.0) continue;
				double midi = 69.0 + 12.0 * std::log2(frequency / 440.0);
				int pitch = ((int)std::lround(midi) % 12 + 12) % 12;
				chroma[pitch] += std::log1p(magnitude[b] * 10.0);
			}
		}
		static const double major[12] = {6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88};
		static const double minor[12] = {6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17};
		double best = -2.0, second = -2.0;
		int bestKey = 0, bestMode = 0;
		for (int mode = 0; mode < 2; mode++)
		{
			const double* profile = mode == 0 ? major : minor;
			for (int key = 0; key < 12; key++)
			{
				double meanA = 0, meanB = 0;
				for (int i = 0; i < 12; i++)
				{
					meanA += chroma[i];
					meanB += profile[(i - key + 12) % 12];
				}
				meanA /= 12;
				meanB /= 12;
				double top = 0, a2 = 0, b2 = 0;
				for (int i = 0; i < 12; i++)
				{
					double a = chroma[i] - meanA;
					double b = profile[(i - key + 12) % 12] - meanB;
					top += a * b;
					a2 += a * a;
					b2 += b * b;
				}
				double correlation = a2 > 0 && b2 > 0 ? top / std::sqrt(a2 * b2) : 0;
				if (correlation > best)
				{
					second = best;
					best = correlation;
					bestKey = key;
					bestMode = mode;
				}
				else if (correlation > second) second = correlation;
			}
		}
		out[0] = bestKey;
		out[1] = bestMode;
		out[2] = best;
		out[3] = best - second;
		return 1;
	}

	int musicTempo(const char* path, double minBpm, double maxBpm, double* out)
	{
		const ma_uint32 rate = 11025;
		std::vector<float> mono;
		if (out == NULL || !monoAt(path, rate, mono)) return 0;
		if (minBpm <= 0) minBpm = 60;
		if (maxBpm <= minBpm) maxBpm = minBpm * 2;
		const size_t size = 1024;
		const size_t hop = 128;
		std::vector<std::vector<float>> frames;
		spectrumFrames(mono, size, hop, frames);
		if (frames.size() < 64) return 0;
		std::vector<double> onset(frames.size(), 0.0);
		for (size_t f = 1; f < frames.size(); f++)
		{
			double flux = 0.0;
			for (size_t b = 1; b < frames[f].size(); b++)
			{
				double difference = std::log1p(frames[f][b] * 100.0) - std::log1p(frames[f - 1][b] * 100.0);
				if (difference > 0) flux += difference;
			}
			onset[f] = flux;
		}
		std::vector<double> clean(onset.size(), 0.0);
		const size_t span = 16;
		for (size_t i = 0; i < onset.size(); i++)
		{
			size_t from = i > span ? i - span : 0;
			size_t to = i + span < onset.size() ? i + span : onset.size() - 1;
			double mean = 0.0;
			for (size_t k = from; k <= to; k++) mean += onset[k];
			mean /= (to - from + 1);
			clean[i] = onset[i] > mean ? onset[i] - mean : 0.0;
		}
		const double hopSeconds = (double)hop / rate;
		auto sampleAt = [&](double position) -> double
		{
			if (position < 0) return 0.0;
			size_t index = (size_t)position;
			if (index + 1 >= clean.size()) return 0.0;
			double fraction = position - index;
			return clean[index] * (1.0 - fraction) + clean[index + 1] * fraction;
		};
		auto evaluate = [&](double bpm, double phaseStep, double* phaseOut) -> double
		{
			double period = 60.0 / bpm / hopSeconds;
			double best = -1e30;
			for (double phase = 0.0; phase < period; phase += phaseStep)
			{
				double on = 0.0, off = 0.0;
				int count = 0;
				for (double position = phase; position + period * 0.5 < clean.size() - 1; position += period)
				{
					on += sampleAt(position);
					off += sampleAt(position + period * 0.5);
					count++;
				}
				if (count == 0) continue;
				double value = (on - off) / count;
				if (value > best)
				{
					best = value;
					if (phaseOut != NULL) *phaseOut = phase;
				}
			}
			return best;
		};
		double bestBpm = minBpm;
		double bestScore = -1e30;
		double total = 0.0;
		int tried = 0;
		for (double bpm = minBpm; bpm <= maxBpm; bpm += 0.25)
		{
			double value = evaluate(bpm, 1.0, NULL);
			total += value > 0 ? value : 0;
			tried++;
			if (value > bestScore)
			{
				bestScore = value;
				bestBpm = bpm;
			}
		}
		double bestPhase = 0.0;
		double refined = bestBpm;
		double refinedScore = -1e30;
		for (double bpm = bestBpm - 0.3; bpm <= bestBpm + 0.3; bpm += 0.005)
		{
			double phase = 0.0;
			double value = evaluate(bpm, 0.25, &phase);
			if (value > refinedScore)
			{
				refinedScore = value;
				refined = bpm;
				bestPhase = phase;
			}
		}
		double bpm = refined;
		double mean = tried > 0 ? total / tried : 0.0;
		double period = 60000.0 / bpm;
		double firstMs = bestPhase * hop * 1000.0 / rate + size * 0.875 * 1000.0 / rate;
		firstMs = std::fmod(firstMs, period);
		out[0] = bpm;
		out[1] = mean > 0 ? refinedScore / mean : 0.0;
		out[2] = firstMs;
		return 1;
	}
}

#if defined(__APPLE__) && defined(__OBJC__)
#include <TargetConditionals.h>
#if TARGET_OS_IPHONE
#import <AVFoundation/AVFoundation.h>
#define HXMINIAUDIO_IOS_SESSION 1
#endif
#endif

namespace hxminiaudio
{
	bool engineInterrupted()
	{
		return interruptedNow.load();
	}

	int engineInterruptions()
	{
		return interruptionCount.load();
	}

	void engineSetRouteLatency(double milliseconds)
	{
		routeLatency.store(milliseconds > 0 ? milliseconds : 0.0);
	}

	double engineRouteLatency()
	{
		return routeLatency.load();
	}

	int platformRoute(char* name, int capacity)
	{
		if (name != NULL && capacity > 0) name[0] = 0;
#if defined(HXMINIAUDIO_IOS_SESSION)
		@autoreleasepool
		{
			AVAudioSessionRouteDescription* route = [[AVAudioSession sharedInstance] currentRoute];
			if (route == nil || route.outputs.count == 0) return 0;
			AVAudioSessionPortDescription* port = route.outputs.firstObject;
			if (name != NULL && capacity > 1 && port.portName != nil) strncpy(name, [port.portName UTF8String], (size_t)capacity - 1), name[capacity - 1] = 0;
			NSString* type = port.portType;
			if ([type isEqualToString:AVAudioSessionPortBuiltInSpeaker]) return 1;
			if ([type isEqualToString:AVAudioSessionPortHeadphones]) return 2;
			if ([type isEqualToString:AVAudioSessionPortBluetoothA2DP] || [type isEqualToString:AVAudioSessionPortBluetoothLE] || [type isEqualToString:AVAudioSessionPortBluetoothHFP]) return 3;
			if ([type isEqualToString:AVAudioSessionPortUSBAudio]) return 4;
			if ([type isEqualToString:AVAudioSessionPortHDMI] || [type isEqualToString:AVAudioSessionPortAirPlay]) return 5;
			if ([type isEqualToString:AVAudioSessionPortBuiltInReceiver]) return 6;
			return 0;
		}
#else
		return -1;
#endif
	}

	double platformOutputLatency()
	{
#if defined(HXMINIAUDIO_IOS_SESSION)
		AVAudioSession* session = [AVAudioSession sharedInstance];
		return (session.outputLatency + session.IOBufferDuration) * 1000.0;
#else
		return -1;
#endif
	}

	double platformVolume()
	{
#if defined(HXMINIAUDIO_IOS_SESSION)
		return [[AVAudioSession sharedInstance] outputVolume];
#else
		return -1;
#endif
	}

	bool engineHintActive()
	{
		return hintActive();
	}

	const char* codecName()
	{
		return PlatformCodec::name();
	}

	void codecSetEnabled(bool enabled)
	{
		codecsActive.store(enabled);
	}

	bool codecEnabled()
	{
		return codecsActive.load();
	}

	bool codecSupports(int kind)
	{
		if (kind == CODEC_AIFF) return true;
		return kind > CODEC_NONE && kind <= CODEC_MATROSKA && codecsActive.load() && PlatformCodec::handles((CodecKind)kind);
	}

	bool codecInfo(const char* path, double* out)
	{
		if (path == NULL || out == NULL) return false;
		ma_decoder_config config = codecDecoderConfig(ma_format_unknown, 0, 0);
		ma_decoder decoder;
		if (ma_decoder_init_file(path, &config, &decoder) != MA_SUCCESS) return false;
		ma_uint64 frames = 0;
		if (ma_decoder_get_length_in_pcm_frames(&decoder, &frames) != MA_SUCCESS) frames = 0;
		out[0] = decoder.outputChannels;
		out[1] = decoder.outputSampleRate;
		out[2] = decoder.outputSampleRate > 0 ? (double)frames * 1000.0 / decoder.outputSampleRate : 0.0;
		out[3] = ma_get_bytes_per_sample(decoder.outputFormat) * 8;
		ma_decoder_uninit(&decoder);
		return true;
	}

	bool platformRespectSilentSwitch(bool respect)
	{
#if defined(HXMINIAUDIO_IOS_SESSION)
		NSError* error = nil;
		AVAudioSession* session = [AVAudioSession sharedInstance];
		BOOL ok = respect
			? [session setCategory:AVAudioSessionCategoryAmbient withOptions:AVAudioSessionCategoryOptionMixWithOthers error:&error]
			: [session setCategory:AVAudioSessionCategoryPlayback withOptions:0 error:&error];
		return ok == YES;
#else
		(void)respect;
		return false;
#endif
	}
}

#include "native_chain.inl"
