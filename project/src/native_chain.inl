namespace
{
	const int CHAIN_INDEX_BITS = 8;
	const int CHAIN_INDEX_MASK = (1 << CHAIN_INDEX_BITS) - 1;
	const int CHAIN_GENERATION_MASK = 0xFFFF;
	const ma_uint32 CHAIN_BLOCK = 256;

	struct Chain
	{
		EffectNode effects;
		int generation;
		float mix;
		float mixTarget;
		float mixStep;
		bool level;
		float levelGain;
		double levelIn;
		double levelOut;
		KFilter shelf[2];
		KFilter highPass[2];
		std::vector<float> dry;
	};

	std::vector<Chain*> chains;
	std::vector<int> chainGenerations;

	Chain* findChain(int id)
	{
		if (id > -2) return NULL;
		int handle = -2 - id;
		int index = handle & CHAIN_INDEX_MASK;
		int generation = (handle >> CHAIN_INDEX_BITS) & CHAIN_GENERATION_MASK;
		if (index >= (int)chains.size()) return NULL;
		Chain* chain = chains[index];
		return chain != NULL && chain->generation == generation ? chain : NULL;
	}

	EffectNode* findChainEffects(int id)
	{
		Chain* chain = findChain(id);
		return chain != NULL ? &chain->effects : NULL;
	}

	double chainPower(Chain* chain, int side, const float* data, ma_uint32 frames)
	{
		ma_uint32 channels = chain->effects.channels;
		double sum = 0.0;
		for (ma_uint32 frame = 0; frame < frames; frame++)
		{
			const float* sample = data + (size_t)frame * channels;
			for (ma_uint32 c = 0; c < channels; c++)
			{
				double value = chain->highPass[side].run((int)c, chain->shelf[side].run((int)c, sample[c]));
				sum += value * value;
			}
		}
		return sum / frames;
	}

	inline float chainSoften(float value)
	{
		const float knee = 0.95f;
		float size = fabsf(value);
		if (size <= knee) return value;
		float soft = knee + (1.0f - knee) * tanhf((size - knee) / (1.0f - knee));
		return value < 0.0f ? -soft : soft;
	}

	void chainRun(Chain* chain, float* data, ma_uint32 frames)
	{
		EffectNode* effects = &chain->effects;
		ma_uint32 channels = effects->channels;
		memcpy(chain->dry.data(), data, (size_t)frames * channels * sizeof(float));
		applyEffects(effects, data, frames);

		float from = chain->levelGain;
		if (chain->level)
		{
			double in = chainPower(chain, 0, chain->dry.data(), frames);
			double out = chainPower(chain, 1, data, frames);
			double seconds = (double)frames / effects->sampleRate;
			double keep = chain->levelIn <= 0.0 ? 0.0 : std::exp(-seconds / 0.4);
			chain->levelIn = chain->levelIn * keep + in * (1.0 - keep);
			chain->levelOut = chain->levelOut * keep + out * (1.0 - keep);
			if (chain->levelIn > 1e-9 && chain->levelOut > 1e-9)
			{
				double wanted = std::sqrt(chain->levelIn / chain->levelOut);
				if (wanted < 0.25) wanted = 0.25;
				if (wanted > 2.5) wanted = 2.5;
				double pull = 1.0 - std::exp(-seconds / 0.12);
				chain->levelGain += (float)((wanted - chain->levelGain) * pull);
			}
		}
		else chain->levelGain = 1.0f;

		float step = (chain->levelGain - from) / frames;
		for (ma_uint32 frame = 0; frame < frames; frame++)
		{
			if (chain->mix != chain->mixTarget)
			{
				chain->mix += chain->mixStep;
				if ((chain->mixStep >= 0.0f && chain->mix >= chain->mixTarget) || (chain->mixStep < 0.0f && chain->mix <= chain->mixTarget)) chain->mix = chain->mixTarget;
			}
			float gain = from + step * (frame + 1);
			float wet = chain->mix;
			float* sample = data + (size_t)frame * channels;
			const float* original = chain->dry.data() + (size_t)frame * channels;
			for (ma_uint32 c = 0; c < channels; c++)
				sample[c] = original[c] * (1.0f - wet) + chainSoften(sample[c] * gain) * wet;
		}
	}
}

namespace hxminiaudio
{
	int chainCreate(int sampleRate, int channels)
	{
		if (sampleRate < 8000 || sampleRate > 384000 || channels < 1 || channels > FX_CHANNELS) return -1;
		std::lock_guard<std::recursive_mutex> guard(lock);
		size_t index = chains.size();
		for (size_t i = 0; i < chains.size(); i++)
		{
			if (chains[i] == NULL)
			{
				index = i;
				break;
			}
		}
		if ((int)index > CHAIN_INDEX_MASK) return -1;
		if (index == chains.size())
		{
			chains.push_back(NULL);
			chainGenerations.push_back(0);
		}
		Chain* chain = new Chain();
		resetEffects(&chain->effects, (ma_uint32)channels, (ma_uint32)sampleRate);
		chain->effects.active = true;
		chain->mix = 1.0f;
		chain->mixTarget = 1.0f;
		chain->mixStep = 0.0f;
		chain->level = true;
		chain->levelGain = 1.0f;
		chain->levelIn = 0.0;
		chain->levelOut = 0.0;
		for (int side = 0; side < 2; side++) kWeighting(sampleRate, chain->shelf[side], chain->highPass[side]);
		chain->dry.resize((size_t)CHAIN_BLOCK * channels);
		chainGenerations[index] = (chainGenerations[index] + 1) & CHAIN_GENERATION_MASK;
		chain->generation = chainGenerations[index];
		chains[index] = chain;
		return -2 - ((chain->generation << CHAIN_INDEX_BITS) | (int)index);
	}

	void chainRelease(int id)
	{
		Chain* chain = NULL;
		{
			std::lock_guard<std::recursive_mutex> guard(lock);
			chain = findChain(id);
			if (chain == NULL) return;
			chains[(-2 - id) & CHAIN_INDEX_MASK] = NULL;
			lockEffects(&chain->effects);
		}
		freeEffects(&chain->effects);
		delete chain;
	}

	bool chainExists(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		return findChain(id) != NULL;
	}

	bool chainProcess(int id, float* data, int frames)
	{
		if (data == NULL || frames <= 0) return false;
		Chain* chain = NULL;
		{
			std::lock_guard<std::recursive_mutex> guard(lock);
			chain = findChain(id);
			if (chain == NULL) return false;
			lockEffects(&chain->effects);
		}
		if (chain->mix > 0.0f || chain->mixTarget > 0.0f)
		{
			ma_uint32 channels = chain->effects.channels;
			for (ma_uint32 done = 0; done < (ma_uint32)frames;)
			{
				ma_uint32 count = (ma_uint32)frames - done;
				if (count > CHAIN_BLOCK) count = CHAIN_BLOCK;
				chainRun(chain, data + (size_t)done * channels, count);
				done += count;
			}
		}
		unlockEffects(&chain->effects);
		return true;
	}

	void chainSetMix(int id, float mix, double milliseconds)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Chain* chain = findChain(id);
		if (chain == NULL) return;
		if (mix < 0.0f) mix = 0.0f;
		if (mix > 1.0f) mix = 1.0f;
		lockEffects(&chain->effects);
		chain->mixTarget = mix;
		double frames = milliseconds * 0.001 * chain->effects.sampleRate;
		if (frames < 1.0)
		{
			chain->mix = mix;
			chain->mixStep = 0.0f;
		}
		else chain->mixStep = (float)((mix - chain->mix) / frames);
		if (chain->mixStep == 0.0f) chain->mix = mix;
		unlockEffects(&chain->effects);
	}

	float chainGetMix(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Chain* chain = findChain(id);
		return chain == NULL ? 0.0f : chain->mixTarget;
	}

	void chainSetLevel(int id, bool on)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Chain* chain = findChain(id);
		if (chain == NULL) return;
		lockEffects(&chain->effects);
		chain->level = on;
		chain->levelIn = 0.0;
		chain->levelOut = 0.0;
		unlockEffects(&chain->effects);
	}

	float chainLevelGain(int id)
	{
		std::lock_guard<std::recursive_mutex> guard(lock);
		Chain* chain = findChain(id);
		return chain == NULL ? 1.0f : chain->levelGain;
	}

	bool toneAnalyze(const unsigned char* data, int size, int bits, bool isFloat, int channels, int sampleRate, double* out)
	{
		if (out == NULL) return false;
		for (int i = 0; i < 7; i++) out[i] = 0.0;
		int bytes = bits / 8;
		if (data == NULL || channels < 1 || channels > 8 || sampleRate < 8000 || (bytes != 1 && bytes != 2 && bytes != 3 && bytes != 4)) return false;
		if (isFloat && bytes != 4) return false;
		size_t stride = (size_t)bytes * channels;
		size_t frames = (size_t)(size > 0 ? size : 0) / stride;
		size_t window = (size_t)sampleRate / 25;
		if (frames < window * 4) return false;

		size_t windows = frames / window;
		size_t skip = windows / 240 + 1;
		Biquad low, high, air;
		memset(&low, 0, sizeof(low));
		memset(&high, 0, sizeof(high));
		memset(&air, 0, sizeof(air));
		biquadDesign(low, 3, 160.0, 0, 0.707, sampleRate);
		biquadDesign(high, 4, 2500.0, 0, 0.707, sampleRate);
		biquadDesign(air, 4, 8000.0, 0, 0.707, sampleRate);

		double lowPower = 0, highPower = 0, airPower = 0, power = 0, midPower = 0, sidePower = 0, peak = 0;
		std::vector<double> levels;
		size_t counted = 0;
		size_t warm = (size_t)sampleRate / 200;
		for (size_t w = 0; w < windows; w += skip)
		{
			size_t start = w * window;
			size_t first = start > warm ? start - warm : 0;
			double windowPower = 0;
			for (size_t frame = first; frame < start + window; frame++)
			{
				const unsigned char* at = data + frame * stride;
				float left = 0.0f, right = 0.0f;
				for (int c = 0; c < channels && c < 2; c++)
				{
					const unsigned char* p = at + (size_t)c * bytes;
					float value;
					if (isFloat) memcpy(&value, p, 4);
					else if (bytes == 1) value = ((int)p[0] - 128) / 128.0f;
					else if (bytes == 2) value = (int16_t)((ma_uint16)p[0] | ((ma_uint16)p[1] << 8)) / 32768.0f;
					else if (bytes == 3) value = (float)((int32_t)(((ma_uint32)p[0] << 8) | ((ma_uint32)p[1] << 16) | ((ma_uint32)p[2] << 24)) / 2147483648.0);
					else value = (float)((int32_t)((ma_uint32)p[0] | ((ma_uint32)p[1] << 8) | ((ma_uint32)p[2] << 16) | ((ma_uint32)p[3] << 24)) / 2147483648.0);
					if (c == 0) left = value;
					else right = value;
				}
				if (channels == 1) right = left;
				float mid = (left + right) * 0.5f;
				float side = (left - right) * 0.5f;
				float bass = biquadRun(low, 0, mid);
				float treble = biquadRun(high, 0, mid);
				float top = biquadRun(air, 0, mid);
				if (frame < start) continue;
				double here = (double)mid * mid;
				lowPower += (double)bass * bass;
				highPower += (double)treble * treble;
				airPower += (double)top * top;
				midPower += here;
				sidePower += (double)side * side;
				double both = ((double)left * left + (double)right * right) * 0.5;
				power += both;
				windowPower += both;
				double loudest = std::fabs(left) > std::fabs(right) ? std::fabs(left) : std::fabs(right);
				if (loudest > peak) peak = loudest;
				counted++;
			}
			levels.push_back(windowPower / window);
		}
		if (counted == 0 || power <= 1e-12 || midPower <= 1e-12) return false;

		std::sort(levels.begin(), levels.end());
		double quiet = levels[levels.size() / 5];
		double loud = levels[levels.size() * 19 / 20];
		double rms = std::sqrt(power / counted);
		out[0] = lowPower / midPower;
		out[1] = highPower / midPower;
		out[2] = airPower / midPower;
		out[3] = sidePower / (midPower + sidePower);
		out[4] = 20.0 * std::log10(rms > 1e-6 ? rms : 1e-6);
		out[5] = 20.0 * std::log10(peak / rms);
		out[6] = loud > 1e-12 ? 10.0 * std::log10(loud / (quiet > 1e-9 ? quiet : 1e-9)) : 0.0;
		return true;
	}
}
