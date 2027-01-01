#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#define HXMA_PAIR_SSE
#include <emmintrin.h>
#elif defined(__ARM_NEON) || defined(_M_ARM64)
#define HXMA_PAIR_NEON
#include <arm_neon.h>
#endif

namespace
{
#if defined(HXMA_PAIR_SSE)
	typedef __m128 Pair;
	inline Pair pairLoad(const float* from) { return _mm_loadu_ps(from); }
	inline Pair pairSet(float a, float b, float c, float d) { return _mm_setr_ps(a, b, c, d); }
	inline Pair pairAll(float value) { return _mm_set1_ps(value); }
	inline void pairStore(float* to, Pair value) { _mm_storeu_ps(to, value); }
	inline Pair pairAdd(Pair a, Pair b) { return _mm_add_ps(a, b); }
	inline Pair pairSub(Pair a, Pair b) { return _mm_sub_ps(a, b); }
	inline Pair pairMul(Pair a, Pair b) { return _mm_mul_ps(a, b); }
	inline Pair pairFeed(const float* frame, Pair previous) { return _mm_movelh_ps(_mm_castsi128_ps(_mm_loadl_epi64((const __m128i*)frame)), previous); }
	inline void pairTake(float* frame, Pair value) { _mm_storel_epi64((__m128i*)frame, _mm_castps_si128(_mm_movehl_ps(value, value))); }
#elif defined(HXMA_PAIR_NEON)
	typedef float32x4_t Pair;
	inline Pair pairLoad(const float* from) { return vld1q_f32(from); }
	inline Pair pairSet(float a, float b, float c, float d) { const float values[4] = {a, b, c, d}; return vld1q_f32(values); }
	inline Pair pairAll(float value) { return vdupq_n_f32(value); }
	inline void pairStore(float* to, Pair value) { vst1q_f32(to, value); }
	inline Pair pairAdd(Pair a, Pair b) { return vaddq_f32(a, b); }
	inline Pair pairSub(Pair a, Pair b) { return vsubq_f32(a, b); }
	inline Pair pairMul(Pair a, Pair b) { return vmulq_f32(a, b); }
	inline Pair pairFeed(const float* frame, Pair previous) { return vcombine_f32(vld1_f32(frame), vget_low_f32(previous)); }
	inline void pairTake(float* frame, Pair value) { vst1_f32(frame, vget_high_f32(value)); }
#endif

	void biquadAlone(Biquad& filter, float* data, ma_uint32 count, ma_uint32 channels, ma_uint32 used)
	{
		for (ma_uint32 frame = 0; frame < count; frame++)
		{
			float* sample = data + (size_t)frame * channels;
			for (ma_uint32 c = 0; c < used; c++) sample[c] = biquadRun(filter, (int)c, sample[c]);
		}
	}

#if defined(HXMA_PAIR_SSE) || defined(HXMA_PAIR_NEON)
	void biquadTwo(Biquad& first, Biquad& second, float* data, ma_uint32 count)
	{
		float before[2] = {biquadRun(first, 0, data[0]), biquadRun(first, 1, data[1])};
		const Pair b0 = pairSet(first.b0, first.b0, second.b0, second.b0);
		const Pair b1 = pairSet(first.b1, first.b1, second.b1, second.b1);
		const Pair b2 = pairSet(first.b2, first.b2, second.b2, second.b2);
		const Pair a1 = pairSet(first.a1, first.a1, second.a1, second.a1);
		const Pair a2 = pairSet(first.a2, first.a2, second.a2, second.a2);
		Pair z1 = pairSet(first.z1[0], first.z1[1], second.z1[0], second.z1[1]);
		Pair z2 = pairSet(first.z2[0], first.z2[1], second.z2[0], second.z2[1]);
		Pair out = pairSet(before[0], before[1], 0.0f, 0.0f);
		for (ma_uint32 frame = 1; frame < count; frame++)
		{
			const Pair in = pairFeed(data + (size_t)frame * 2, out);
			out = pairAdd(pairMul(b0, in), z1);
			z1 = pairAdd(pairSub(pairMul(b1, in), pairMul(a1, out)), z2);
			z2 = pairSub(pairMul(b2, in), pairMul(a2, out));
			pairTake(data + (size_t)(frame - 1) * 2, out);
		}
		float values[4];
		pairStore(values, z1);
		first.z1[0] = values[0];
		first.z1[1] = values[1];
		second.z1[0] = values[2];
		second.z1[1] = values[3];
		pairStore(values, z2);
		first.z2[0] = values[0];
		first.z2[1] = values[1];
		second.z2[0] = values[2];
		second.z2[1] = values[3];
		pairStore(values, out);
		float* last = data + (size_t)(count - 1) * 2;
		last[0] = biquadRun(second, 0, values[0]);
		last[1] = biquadRun(second, 1, values[1]);
	}
#endif

	void biquadCascade(Biquad* filters, int total, float* data, ma_uint32 count, ma_uint32 channels, ma_uint32 used)
	{
		if (count == 0) return;
		Biquad* waiting = NULL;
		for (int i = 0; i < total; i++)
		{
			if (!filters[i].on) continue;
#if defined(HXMA_PAIR_SSE) || defined(HXMA_PAIR_NEON)
			if (channels == 2)
			{
				if (waiting == NULL) waiting = &filters[i];
				else
				{
					biquadTwo(*waiting, filters[i], data, count);
					waiting = NULL;
				}
				continue;
			}
#endif
			biquadAlone(filters[i], data, count, channels, used);
		}
		if (waiting != NULL) biquadAlone(*waiting, data, count, channels, used);
	}

	inline float quickLog2(float value)
	{
		union { float number; ma_int32 bits; } split;
		split.number = value;
		const float whole = (float)((split.bits >> 23) - 127);
		split.bits = (split.bits & 0x007FFFFF) | 0x3F800000;
		const float m = split.number;
		return whole + (-3.02832497f + m * (6.06585886f + m * (-5.26415552f + m * (3.21886981f + m * (-1.23427990f + m * (0.26686277f + m * -0.02482598f))))));
	}

	inline float quickPower2(float value)
	{
		if (value < -120.0f) return 0.0f;
		if (value > 120.0f) value = 120.0f;
		const ma_int32 whole = (ma_int32)(value + 128.0f) - 128;
		const float part = value - (float)whole;
		union { float number; ma_int32 bits; } joined;
		joined.bits = (whole + 127) << 23;
		return joined.number * (1.00000728f + part * (0.69293129f + part * (0.24171026f + part * (0.05166688f + part * 0.01367653f))));
	}

	inline float quickDecibels(float gain)
	{
		return 6.02059991f * quickLog2(gain > 1e-9f ? gain : 1e-9f);
	}

	inline float quickGain(float db)
	{
		return quickPower2(db * 0.166096405f);
	}

	struct LookLimiter
	{
		ma_uint32 frames;
		ma_uint32 channels;
		ma_uint32 cursor;
		ma_uint32 clock;
		ma_uint32 head;
		ma_uint32 waiting;
		float ceiling;
		float release;
		float envelope;
		float gain;
		double sum;
		std::vector<float> line;
		std::vector<float> smooth;
		std::vector<float> least;
		std::vector<ma_uint32> born;
	};

	LookLimiter* createLookLimiter(ma_uint32 frames, ma_uint32 channels, float ceiling, float release)
	{
		LookLimiter* self = new LookLimiter();
		self->frames = frames;
		self->channels = channels;
		self->cursor = 0;
		self->clock = 0;
		self->head = 0;
		self->waiting = 0;
		self->ceiling = ceiling;
		self->release = release;
		self->envelope = 1.0f;
		self->gain = 1.0f;
		self->sum = (double)frames;
		self->line.assign((size_t)frames * channels, 0.0f);
		self->smooth.assign(frames, 1.0f);
		self->least.assign(frames, 1.0f);
		self->born.assign(frames, 0);
		return self;
	}

	float runLookLimiter(LookLimiter* self, float* output, ma_uint32 count)
	{
		const ma_uint32 window = self->frames;
		const ma_uint32 channels = self->channels;
		const float share = 1.0f / (float)window;
		float lowest = 1.0f;
		for (ma_uint32 frame = 0; frame < count; frame++)
		{
			float* sample = output + (size_t)frame * channels;
			float peak = 0.0f;
			for (ma_uint32 c = 0; c < channels; c++)
			{
				const float value = fabsf(sample[c]);
				if (value > peak) peak = value;
			}
			const float wanted = peak > self->ceiling ? self->ceiling / peak : 1.0f;
			if (self->waiting > 0 && self->clock - self->born[self->head] >= window)
			{
				self->head = self->head + 1 == window ? 0 : self->head + 1;
				self->waiting--;
			}
			while (self->waiting > 0)
			{
				ma_uint32 tail = self->head + self->waiting - 1;
				if (tail >= window) tail -= window;
				if (self->least[tail] < wanted) break;
				self->waiting--;
			}
			ma_uint32 slot = self->head + self->waiting;
			if (slot >= window) slot -= window;
			self->least[slot] = wanted;
			self->born[slot] = self->clock++;
			self->waiting++;

			const float held = self->least[self->head];
			const float rising = self->release * self->envelope + (1.0f - self->release) * held;
			self->envelope = held < rising ? held : rising;

			const ma_uint32 cursor = self->cursor;
			self->sum += (double)self->envelope - (double)self->smooth[cursor];
			self->smooth[cursor] = self->envelope;
			const float gain = (float)self->sum * share;
			self->gain = gain;
			if (gain < lowest) lowest = gain;

			float* delayed = self->line.data() + (size_t)cursor * channels;
			for (ma_uint32 c = 0; c < channels; c++)
			{
				float value = delayed[c] * gain;
				if (value > self->ceiling) value = self->ceiling;
				else if (value < -self->ceiling) value = -self->ceiling;
				delayed[c] = sample[c];
				sample[c] = value;
			}
			self->cursor = cursor + 1;
			if (self->cursor == window)
			{
				self->cursor = 0;
				double exact = 0.0;
				for (ma_uint32 i = 0; i < window; i++) exact += self->smooth[i];
				self->sum = exact;
			}
		}
		return lowest;
	}

	struct VirtualBass
	{
		float amount;
		bool cut;
		float attack;
		float release;
		float envelope;
		Biquad low[2];
		Biquad shape[4];
		Biquad trim;
	};

	void virtualBassDesign(VirtualBass& self, double cutoff, ma_uint32 sampleRate)
	{
		const double rate = (double)sampleRate;
		biquadDesign(self.low[0], 3, cutoff, 0.0, 0.7071, rate);
		biquadDesign(self.low[1], 3, cutoff, 0.0, 0.7071, rate);
		biquadDesign(self.shape[0], 4, cutoff, 0.0, 0.7071, rate);
		biquadDesign(self.shape[1], 4, cutoff, 0.0, 0.7071, rate);
		biquadDesign(self.shape[2], 3, cutoff * 5.0, 0.0, 0.7071, rate);
		biquadDesign(self.shape[3], 3, cutoff * 5.0, 0.0, 0.7071, rate);
		biquadDesign(self.trim, 4, cutoff * 0.6, 0.0, 0.7071, rate);
		self.attack = expf(-1.0f / (0.002f * (float)sampleRate));
		self.release = expf(-1.0f / (0.080f * (float)sampleRate));
	}

	void virtualBassRun(VirtualBass& self, float* output, ma_uint32 count, ma_uint32 channels)
	{
		const ma_uint32 used = channels < 2 ? channels : 2;
		const float share = 1.0f / (float)used;
		for (ma_uint32 frame = 0; frame < count; frame++)
		{
			float* sample = output + (size_t)frame * channels;
			float middle = 0.0f;
			for (ma_uint32 c = 0; c < used; c++) middle += sample[c];
			const float bass = biquadRun(self.low[1], 0, biquadRun(self.low[0], 0, middle * share));
			const float size = fabsf(bass);
			const float pull = size > self.envelope ? self.attack : self.release;
			self.envelope = pull * self.envelope + (1.0f - pull) * size;
			float added = 0.0f;
			if (self.envelope > 1e-5f)
			{
				float x = bass / (self.envelope * 1.5f);
				x = x > 1.0f ? 1.0f : (x < -1.0f ? -1.0f : x);
				const float x2 = x * x;
				const float second = 2.0f * x2 - 1.0f;
				const float third = x * (4.0f * x2 - 3.0f);
				const float fourth = 8.0f * x2 * (x2 - 1.0f) + 1.0f;
				added = (second * 0.9f + third * 0.7f + fourth * 0.35f) * self.envelope * 1.5f;
			}
			for (int i = 0; i < 4; i++) added = biquadRun(self.shape[i], 0, added);
			added *= self.amount;
			for (ma_uint32 c = 0; c < used; c++)
			{
				const float kept = self.cut ? biquadRun(self.trim, (int)c, sample[c]) : sample[c];
				sample[c] = kept + added;
			}
		}
	}

	const ma_uint32 HEAD_LINE = 1024;

	struct HeadLine
	{
		float data[HEAD_LINE];
		ma_uint32 cursor;

		void push(float value)
		{
			cursor = (cursor + 1) & (HEAD_LINE - 1);
			data[cursor] = value;
		}

		float read(float delay) const
		{
			const ma_uint32 whole = (ma_uint32)delay;
			const float part = delay - (float)whole;
			const float newer = data[(cursor - whole) & (HEAD_LINE - 1)];
			const float older = data[(cursor - whole - 1) & (HEAD_LINE - 1)];
			return newer + (older - newer) * part;
		}
	};

	struct Crossfeed
	{
		float amount;
		float keep;
		float delay;
		float low;
		HeadLine line;
	};

	void crossfeedRun(Crossfeed& self, float* output, ma_uint32 count)
	{
		const float share = self.amount * 0.5f;
		for (ma_uint32 frame = 0; frame < count; frame++)
		{
			float* sample = output + (size_t)frame * 2;
			const float apart = sample[0] - sample[1];
			self.low = apart + (self.low - apart) * self.keep;
			self.line.push(self.low);
			const float crossed = share * self.line.read(self.delay);
			sample[0] -= crossed;
			sample[1] += crossed;
		}
	}

	struct Orbit
	{
		float amount;
		double angle;
		double turn;
		float delay[2][2];
		float shade[2][2];
		float level[2][2];
		float state[2][2];
		float previous[2][2];
		bool placed;
		HeadLine line[2];
	};

	const ma_uint32 ORBIT_BLOCK = 32;

	void orbitAim(const Orbit& self, int source, int ear, double sampleRate, float& delay, float& shade, float& level)
	{
		const double side = source == 0 ? -0.5235987755982988 : 0.5235987755982988;
		const double angle = self.angle + side * (1.0 - 0.35 * self.amount);
		const double toEar = ear == 0 ? -std::sin(angle) : std::sin(angle);
		const double head = 0.0875 / 343.0;
		const double away = std::acos(toEar < -1.0 ? -1.0 : (toEar > 1.0 ? 1.0 : toEar));
		const double path = away < 1.5707963267948966 ? 1.0 - std::cos(away) : 1.0 + (away - 1.5707963267948966);
		const double behind = 0.5 - 0.5 * std::cos(angle);
		delay = (float)(path * head * self.amount * sampleRate);
		shade = (float)(1.0 + (0.12 + 0.88 * (0.5 + 0.5 * toEar) * 1.75 - 1.0) * self.amount - 0.28 * behind * self.amount);
		level = (float)(1.0 + (0.78 + 0.30 * toEar - 1.0) * self.amount);
		if (shade < 0.05f) shade = 0.05f;
	}

	void orbitRun(Orbit& self, float* output, ma_uint32 count, ma_uint32 sampleRate)
	{
		const float keep = expf(-6.2831853f * 1250.0f / (float)sampleRate);
		for (ma_uint32 done = 0; done < count;)
		{
			ma_uint32 block = count - done;
			if (block > ORBIT_BLOCK) block = ORBIT_BLOCK;
			float delay[2][2];
			float shade[2][2];
			float level[2][2];
			for (int source = 0; source < 2; source++)
				for (int ear = 0; ear < 2; ear++)
				{
					orbitAim(self, source, ear, (double)sampleRate, delay[source][ear], shade[source][ear], level[source][ear]);
					if (!self.placed)
					{
						self.delay[source][ear] = delay[source][ear];
						self.shade[source][ear] = shade[source][ear];
						self.level[source][ear] = level[source][ear];
					}
				}
			self.placed = true;
			const float step = 1.0f / (float)block;
			for (ma_uint32 frame = 0; frame < block; frame++)
			{
				float* sample = output + (size_t)(done + frame) * 2;
				const float t = (float)(frame + 1) * step;
				self.line[0].push(sample[0]);
				self.line[1].push(sample[1]);
				float heard[2] = {0.0f, 0.0f};
				for (int source = 0; source < 2; source++)
					for (int ear = 0; ear < 2; ear++)
					{
						const float late = self.delay[source][ear] + (delay[source][ear] - self.delay[source][ear]) * t;
						const float open = self.shade[source][ear] + (shade[source][ear] - self.shade[source][ear]) * t;
						const float loud = self.level[source][ear] + (level[source][ear] - self.level[source][ear]) * t;
						const float value = self.line[source].read(late);
						float& low = self.state[source][ear];
						low = value + (low - value) * keep;
						heard[ear] += (low + (value - low) * open) * loud;
					}
				const float spread = 1.0f - 0.38f * self.amount;
				const float direct = 1.0f - self.amount;
				sample[0] = heard[0] * spread * self.amount + sample[0] * direct;
				sample[1] = heard[1] * spread * self.amount + sample[1] * direct;
			}
			memcpy(self.delay, delay, sizeof(delay));
			memcpy(self.shade, shade, sizeof(shade));
			memcpy(self.level, level, sizeof(level));
			self.angle += self.turn * block / (double)sampleRate;
			if (self.angle > 6.283185307179586) self.angle -= 6.283185307179586;
			else if (self.angle < -6.283185307179586) self.angle += 6.283185307179586;
			done += block;
		}
	}
}
