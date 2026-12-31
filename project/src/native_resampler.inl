/*
 * Sample rate conversion with a windowed sinc (Kaiser), used instead of the linear interpolation of miniaudio.
 *
 * Each output frame is the sum of 48 or more input frames, with 256 steps between two of them and the ones in the
 * middle interpolated. It looks ahead instead of delaying the sound, so frame 0 comes out as frame 0.
 */
#if (defined(MA_X64) || defined(MA_X86)) && (defined(_MSC_VER) || defined(__GNUC__) || defined(__clang__)) && !defined(MA_NO_AVX2) && defined(MA_SUPPORT_SSE2)
#include <immintrin.h>
#define HXMA_WIDE_RESAMPLER
#endif

namespace
{
	const int RESAMPLER_TAPS = 24;
	const int RESAMPLER_PHASES = 256;
	const int RESAMPLER_TABLES = 7;
	const int RESAMPLER_CHUNK = 512;

	// How much faster than the output the input can be with each table
	const double RESAMPLER_RATIOS[RESAMPLER_TABLES] = {1.0, 1.0885, 1.25, 1.5, 2.0, 3.0, 4.36};

	int resamplerHalf(double ratio)
	{
		return ((int)std::ceil(RESAMPLER_TAPS * ratio) + 3) / 4 * 4;
	}

	struct ResamplerTable
	{
		int half;
		int taps;
		std::vector<float> values;
		std::once_flag once;

		void build(double ratio)
		{
			half = resamplerHalf(ratio);
			taps = half * 2;
			values.resize((size_t)taps * (RESAMPLER_PHASES + 1));
			const double beta = 9.0;
			const double scale = bessel(beta);
			// Where the sound starts to fade, as a part of the lowest of both sample rates
			const double cutoff = 0.962 / ratio;
			std::vector<double> row(taps);
			for (int phase = 0; phase <= RESAMPLER_PHASES; phase++)
			{
				const double fraction = (double)phase / RESAMPLER_PHASES;
				double sum = 0;
				for (int i = 0; i < taps; i++)
				{
					const double x = i - (half - 1) - fraction;
					const double place = x / half;
					const double window = place <= -1.0 || place >= 1.0 ? 0.0 : bessel(beta * std::sqrt(1.0 - place * place)) / scale;
					const double angle = 3.14159265358979323846 * cutoff * x;
					row[i] = (std::fabs(angle) < 1e-9 ? 1.0 : std::sin(angle) / angle) * window;
					sum += row[i];
				}
				for (int i = 0; i < taps; i++)
					values[(size_t)phase * taps + i] = (float)(row[i] / sum);
			}
		}

		static double bessel(double x)
		{
			double sum = 1.0;
			double term = 1.0;
			const double half = x * 0.5;
			for (int i = 1; i < 60; i++)
			{
				term *= half / i;
				const double square = term * term;
				sum += square;
				if (square < sum * 1e-14) break;
			}
			return sum;
		}
	};

	const ResamplerTable* resamplerTable(int index)
	{
		// Never freed, because the audio thread can still be running when the application closes
		static ResamplerTable* const tables = new ResamplerTable[RESAMPLER_TABLES];
		ResamplerTable* table = &tables[index];
		std::call_once(table->once, [table, index]() { table->build(RESAMPLER_RATIOS[index]); });
		return table;
	}

	int resamplerTableFor(ma_uint32 rateIn, ma_uint32 rateOut)
	{
		const double ratio = (double)rateIn / rateOut;
		for (int i = 0; i < RESAMPLER_TABLES - 1; i++)
			if (ratio <= RESAMPLER_RATIOS[i] + 0.001) return i;
		return RESAMPLER_TABLES - 1;
	}

	#if defined(HXMA_WIDE_RESAMPLER)

	bool detectWideResampler()
	{
		#if defined(__GNUC__) || defined(__clang__)
		__builtin_cpu_init();
		return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma");
		#else
		int info[4];
		__cpuid(info, 0);
		if (info[0] < 7) return false;
		__cpuid(info, 1);
		const int needed = (1 << 12) | (1 << 27) | (1 << 28);
		if ((info[2] & needed) != needed || (_xgetbv(0) & 6) != 6) return false;
		__cpuidex(info, 7, 0);
		return (info[1] & (1 << 5)) != 0;
		#endif
	}

	const bool wideResampler = detectWideResampler();

	#if defined(__GNUC__) || defined(__clang__)
	__attribute__((target("avx2,fma")))
	#endif
	void wideFrame(const float* a, const float* b, const float* in, int taps, float mix, float* out)
	{
		const __m256 mixes = _mm256_set1_ps(mix);
		__m256 first = _mm256_setzero_ps();
		__m256 second = _mm256_setzero_ps();
		for (int i = 0; i < taps; i += 8)
		{
			const __m256 low = _mm256_loadu_ps(a + i);
			__m256 kernel = _mm256_fmadd_ps(_mm256_sub_ps(_mm256_loadu_ps(b + i), low), mixes, low);
			kernel = _mm256_castpd_ps(_mm256_permute4x64_pd(_mm256_castps_pd(kernel), _MM_SHUFFLE(3, 1, 2, 0)));
			first = _mm256_fmadd_ps(_mm256_unpacklo_ps(kernel, kernel), _mm256_loadu_ps(in + i * 2), first);
			second = _mm256_fmadd_ps(_mm256_unpackhi_ps(kernel, kernel), _mm256_loadu_ps(in + i * 2 + 8), second);
		}
		first = _mm256_add_ps(first, second);
		__m128 sum = _mm_add_ps(_mm256_castps256_ps128(first), _mm256_extractf128_ps(first, 1));
		sum = _mm_add_ps(sum, _mm_movehl_ps(sum, sum));
		_mm_storel_pi((__m64*)out, sum);
	}
	#endif

	struct SincResampler
	{
		const ResamplerTable* table;
		ma_format format;
		ma_uint32 channels;
		ma_uint32 rateIn;
		ma_uint32 rateOut;
		ma_uint32 stepWhole;
		ma_uint32 stepFraction;
		ma_uint32 fraction;
		// Position of the next output frame in the history, which starts with the frames before the sound
		size_t position;
		size_t frames;
		size_t capacity;
		float* history;

		void setRate(ma_uint32 in, ma_uint32 out)
		{
			ma_uint32 a = in;
			ma_uint32 b = out;
			while (b != 0)
			{
				const ma_uint32 rest = a % b;
				a = b;
				b = rest;
			}
			const ma_uint32 previous = rateOut;
			rateIn = in / a;
			rateOut = out / a;
			stepWhole = rateIn / rateOut;
			stepFraction = rateIn % rateOut;
			fraction = previous == 0 ? 0 : (ma_uint32)((ma_uint64)fraction * rateOut / previous);
			table = resamplerTable(resamplerTableFor(rateIn, rateOut));
		}

		void reset()
		{
			position = (size_t)maxHalf() - 1;
			frames = position;
			fraction = 0;
			memset(history, 0, frames * channels * sizeof(float));
		}

		static int maxHalf()
		{
			return resamplerHalf(RESAMPLER_RATIOS[RESAMPLER_TABLES - 1]);
		}

		// Input frames that are still missing to write a number of output frames
		ma_uint64 required(ma_uint64 count) const
		{
			if (count == 0) return 0;
			const ma_uint64 last = position + (count - 1) * stepWhole + (fraction + (count - 1) * stepFraction) / rateOut;
			const ma_uint64 needed = last + table->half + 1;
			return needed > frames ? needed - frames : 0;
		}

		ma_uint64 expected(ma_uint64 input) const
		{
			const ma_uint64 available = frames + input;
			if (available < position + table->half + 1) return 0;
			const ma_uint64 room = available - position - table->half - 1;
			// The last output frame starts at a position that is not after room
			return ((room + 1) * rateOut - 1 - fraction) / rateIn + 1;
		}

		void discard()
		{
			const size_t keep = (size_t)maxHalf() - 1;
			if (position <= keep) return;
			size_t drop = position - keep;
			if (drop > frames) drop = frames;
			memmove(history, history + drop * channels, (frames - drop) * channels * sizeof(float));
			frames -= drop;
			position -= drop;
		}

		void take(const void* input, size_t offset, size_t count)
		{
			float* target = history + frames * channels;
			const size_t samples = count * channels;
			if (input == NULL) memset(target, 0, samples * sizeof(float));
			else if (format == ma_format_f32) memcpy(target, (const float*)input + offset * channels, samples * sizeof(float));
			else
			{
				const ma_int16* source = (const ma_int16*)input + offset * channels;
				for (size_t i = 0; i < samples; i++)
					target[i] = source[i] * (1.0f / 32768.0f);
			}
			frames += count;
		}

		void frame(float* out) const
		{
			const int taps = table->taps;
			const float place = (float)((double)fraction * RESAMPLER_PHASES / rateOut);
			int phase = (int)place;
			if (phase >= RESAMPLER_PHASES) phase = RESAMPLER_PHASES - 1;
			const float mix = place - phase;
			const float* a = table->values.data() + (size_t)phase * taps;
			const float* b = a + taps;
			const float* in = history + (position - (table->half - 1)) * channels;

			#if defined(HXMA_WIDE_RESAMPLER)
			if (channels == 2 && wideResampler)
			{
				wideFrame(a, b, in, taps, mix, out);
				return;
			}
			#endif

			#if defined(MA_SUPPORT_SSE2)
			if (channels <= 2)
			{
				const __m128 mixes = _mm_set1_ps(mix);
				__m128 sum = _mm_setzero_ps();
				__m128 sum2 = _mm_setzero_ps();
				for (int i = 0; i < taps; i += 4)
				{
					const __m128 low = _mm_loadu_ps(a + i);
					const __m128 kernel = _mm_add_ps(low, _mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(b + i), low), mixes));
					if (channels == 1)
					{
						sum = _mm_add_ps(sum, _mm_mul_ps(kernel, _mm_loadu_ps(in + i)));
						continue;
					}
					sum = _mm_add_ps(sum, _mm_mul_ps(_mm_unpacklo_ps(kernel, kernel), _mm_loadu_ps(in + i * 2)));
					sum2 = _mm_add_ps(sum2, _mm_mul_ps(_mm_unpackhi_ps(kernel, kernel), _mm_loadu_ps(in + i * 2 + 4)));
				}
				float parts[4];
				_mm_storeu_ps(parts, channels == 1 ? sum : _mm_add_ps(sum, sum2));
				if (channels == 1) out[0] = parts[0] + parts[1] + parts[2] + parts[3];
				else
				{
					out[0] = parts[0] + parts[2];
					out[1] = parts[1] + parts[3];
				}
				return;
			}
			#elif defined(MA_SUPPORT_NEON)
			if (channels <= 2)
			{
				float32x4_t left = vdupq_n_f32(0);
				float32x4_t right = vdupq_n_f32(0);
				for (int i = 0; i < taps; i += 4)
				{
					const float32x4_t low = vld1q_f32(a + i);
					const float32x4_t kernel = vmlaq_n_f32(low, vsubq_f32(vld1q_f32(b + i), low), mix);
					if (channels == 1)
					{
						left = vmlaq_f32(left, kernel, vld1q_f32(in + i));
						continue;
					}
					const float32x4x2_t both = vld2q_f32(in + i * 2);
					left = vmlaq_f32(left, kernel, both.val[0]);
					right = vmlaq_f32(right, kernel, both.val[1]);
				}
				const float32x2_t l = vadd_f32(vget_low_f32(left), vget_high_f32(left));
				out[0] = vget_lane_f32(vpadd_f32(l, l), 0);
				if (channels == 2)
				{
					const float32x2_t r = vadd_f32(vget_low_f32(right), vget_high_f32(right));
					out[1] = vget_lane_f32(vpadd_f32(r, r), 0);
				}
				return;
			}
			#endif

			for (ma_uint32 c = 0; c < channels; c++)
				out[c] = 0;
			for (int i = 0; i < taps; i++)
			{
				const float kernel = a[i] + (b[i] - a[i]) * mix;
				for (ma_uint32 c = 0; c < channels; c++)
					out[c] += kernel * in[(size_t)i * channels + c];
			}
		}

		void process(const void* input, ma_uint64* countIn, void* output, ma_uint64* countOut)
		{
			const ma_uint64 available = countIn == NULL ? 0 : *countIn;
			const ma_uint64 wanted = countOut == NULL ? 0 : *countOut;
			ma_uint64 consumed = 0;
			ma_uint64 written = 0;
			float values[MA_MAX_CHANNELS];

			while (written < wanted)
			{
				if (position + table->half >= frames)
				{
					if (consumed >= available) break;
					discard();
					const size_t need = position + table->half + 1 - frames;
					size_t count = need;
					const ma_uint64 rest = required(wanted - written);
					if (rest > count) count = rest > (ma_uint64)capacity ? capacity : (size_t)rest;
					if (count > capacity - frames) count = capacity - frames;
					if (count > available - consumed) count = (size_t)(available - consumed);
					take(input, (size_t)consumed, count);
					consumed += count;
					continue;
				}

				if (output != NULL)
				{
					if (format == ma_format_f32) frame((float*)output + written * channels);
					else
					{
						frame(values);
						ma_int16* target = (ma_int16*)output + written * channels;
						for (ma_uint32 c = 0; c < channels; c++)
						{
							const float value = values[c] * 32768.0f;
							target[c] = value >= 32767.0f ? 32767 : value <= -32768.0f ? -32768 : (ma_int16)lrintf(value);
						}
					}
				}
				written++;
				position += stepWhole;
				fraction += stepFraction;
				if (fraction >= rateOut)
				{
					fraction -= rateOut;
					position++;
				}
			}

			if (countIn != NULL) *countIn = consumed;
			if (countOut != NULL) *countOut = written;
		}
	};

	size_t sincCapacity()
	{
		return (size_t)SincResampler::maxHalf() * 2 + RESAMPLER_CHUNK;
	}

	size_t sincHistoryOffset()
	{
		return (sizeof(SincResampler) + 15) & ~(size_t)15;
	}

	ma_result sincHeapSize(void*, const ma_resampler_config* config, size_t* size)
	{
		if (config->format != ma_format_f32 && config->format != ma_format_s16) return MA_INVALID_ARGS;
		if (config->channels == 0 || config->channels > MA_MAX_CHANNELS) return MA_INVALID_ARGS;
		*size = sincHistoryOffset() + sincCapacity() * config->channels * sizeof(float);
		return MA_SUCCESS;
	}

	ma_result sincInit(void*, const ma_resampler_config* config, void* heap, ma_resampling_backend** backend)
	{
		if (heap == NULL || config->sampleRateIn == 0 || config->sampleRateOut == 0) return MA_INVALID_ARGS;
		SincResampler* self = (SincResampler*)heap;
		memset(self, 0, sizeof(SincResampler));
		self->format = config->format;
		self->channels = config->channels;
		self->capacity = sincCapacity();
		self->history = (float*)((char*)heap + sincHistoryOffset());
		self->setRate(config->sampleRateIn, config->sampleRateOut);
		self->reset();
		*backend = self;
		return MA_SUCCESS;
	}

	void sincUninit(void*, ma_resampling_backend*, const ma_allocation_callbacks*) {}

	ma_result sincProcess(void*, ma_resampling_backend* backend, const void* in, ma_uint64* countIn, void* out, ma_uint64* countOut)
	{
		((SincResampler*)backend)->process(in, countIn, out, countOut);
		return MA_SUCCESS;
	}

	ma_result sincSetRate(void* user, ma_resampling_backend* backend, ma_uint32 rateIn, ma_uint32 rateOut)
	{
		if (rateIn == 0 || rateOut == 0) return MA_INVALID_ARGS;
		if (user != NULL)
		{
			const ma_engine_node* node = (const ma_engine_node*)user;
			const double wanted = (double)node->sampleRate * node->oldPitch * node->oldDopplerPitch * 256.0;
			if (wanted >= 1.0 && wanted < 4.0e9)
			{
				rateIn = (ma_uint32)(wanted + 0.5);
				rateOut = ma_engine_get_sample_rate(node->pEngine) * 256;
			}
		}
		((SincResampler*)backend)->setRate(rateIn, rateOut);
		return MA_SUCCESS;
	}

	ma_uint64 sincInputLatency(void*, const ma_resampling_backend* backend)
	{
		return (ma_uint64)((const SincResampler*)backend)->table->half;
	}

	ma_uint64 sincOutputLatency(void*, const ma_resampling_backend* backend)
	{
		const SincResampler* self = (const SincResampler*)backend;
		return (ma_uint64)self->table->half * self->rateOut / self->rateIn;
	}

	ma_result sincRequiredInput(void*, const ma_resampling_backend* backend, ma_uint64 output, ma_uint64* input)
	{
		*input = ((const SincResampler*)backend)->required(output);
		return MA_SUCCESS;
	}

	ma_result sincExpectedOutput(void*, const ma_resampling_backend* backend, ma_uint64 input, ma_uint64* output)
	{
		*output = ((const SincResampler*)backend)->expected(input);
		return MA_SUCCESS;
	}

	ma_result sincReset(void*, ma_resampling_backend* backend)
	{
		((SincResampler*)backend)->reset();
		return MA_SUCCESS;
	}

	ma_resampling_backend_vtable SINC_RESAMPLER = {sincHeapSize, sincInit, sincUninit, sincProcess, sincSetRate, sincInputLatency, sincOutputLatency, sincRequiredInput, sincExpectedOutput, sincReset};

	std::atomic<bool> bestResampling(true);

	void useBestResampler(ma_resampler_config* config)
	{
		if (!bestResampling.load()) return;
		config->algorithm = ma_resample_algorithm_custom;
		config->pBackendVTable = &SINC_RESAMPLER;
		config->pBackendUserData = NULL;
	}

	void useExactRate(ma_sound* sound)
	{
		ma_resampler& resampler = sound->engineNode.resampler;
		if (resampler.pBackendVTable == &SINC_RESAMPLER) resampler.pBackendUserData = &sound->engineNode;
	}

	// The tables a changing speed can need while it plays, so the audio thread never has to build one
	void prepareResampler()
	{
		if (!bestResampling.load()) return;
		for (int i = 0; i < RESAMPLER_TABLES; i++)
			resamplerTable(i);
	}
}
