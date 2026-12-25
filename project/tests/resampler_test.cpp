#include "../src/hxminiaudio.cpp"

#include <chrono>
#include <cstdio>

static int failures = 0;

static void expect(bool condition, const char* label)
{
	if (condition) return;
	std::printf("FAIL: %s\n", label);
	failures++;
}

static std::vector<float> convert(const std::vector<float>& in, int channels, int from, int to, bool best, ma_format format, int chunk)
{
	ma_resampler_config config = ma_resampler_config_init(format, channels, from, to, ma_resample_algorithm_linear);
	bestResampling.store(best);
	useBestResampler(&config);
	ma_resampler resampler;
	if (ma_resampler_init(&config, NULL, &resampler) != MA_SUCCESS) return std::vector<float>();
	std::vector<float> padded = in;
	if (best) padded.resize(in.size() + (size_t)ma_resampler_get_input_latency(&resampler) * channels, 0.0f);
	std::vector<ma_int16> shorts(padded.size());
	for (size_t i = 0; i < padded.size(); i++) shorts[i] = (ma_int16)std::lrint(padded[i] * 32767.0f);
	std::vector<float> out;
	size_t position = 0;
	const size_t frames = padded.size() / channels;
	std::vector<float> block((size_t)chunk * channels);
	std::vector<ma_int16> blockShort(block.size());
	while (true)
	{
		ma_uint64 countOut = chunk;
		ma_uint64 required = 0;
		ma_resampler_get_required_input_frame_count(&resampler, countOut, &required);
		ma_uint64 countIn = std::min<ma_uint64>(required, frames - position);
		ma_uint64 expected = 0;
		ma_resampler_get_expected_output_frame_count(&resampler, countIn, &expected);
		const ma_uint64 given = countIn;
		if (format == ma_format_f32) ma_resampler_process_pcm_frames(&resampler, padded.data() + position * channels, &countIn, block.data(), &countOut);
		else
		{
			ma_resampler_process_pcm_frames(&resampler, shorts.data() + position * channels, &countIn, blockShort.data(), &countOut);
			for (size_t i = 0; i < countOut * channels; i++) block[i] = blockShort[i] / 32768.0f;
		}
		if (best)
		{
			expect(countIn == given, "all the input that was asked for is used");
			expect(countOut == std::min<ma_uint64>(expected, chunk), "the expected amount of output is right");
			if (given == required) expect(countOut == (ma_uint64)chunk, "the required amount of input is right");
		}
		out.insert(out.end(), block.begin(), block.begin() + (size_t)countOut * channels);
		position += (size_t)countIn;
		if (countOut == 0 && countIn == 0) break;
	}
	ma_resampler_uninit(&resampler, NULL);
	return out;
}

static std::vector<float> tone(double frequency, int rate, int channels, int frames)
{
	std::vector<float> out((size_t)frames * channels);
	for (int i = 0; i < frames; i++)
		for (int c = 0; c < channels; c++)
			out[(size_t)i * channels + c] = (float)(0.5 * std::sin(2.0 * 3.14159265358979 * frequency * i / rate + c * 0.7));
	return out;
}

// How much louder the tone is than everything the conversion added, in dB. With exact, a delay counts as an error too
static double quality(double frequency, int from, int to, int channels, bool best, ma_format format, bool exact)
{
	const int frames = from / 2;
	std::vector<float> made = convert(tone(frequency, from, channels, frames), channels, from, to, best, format, 441);
	std::vector<float> wanted = tone(frequency, to, channels, (int)(made.size() / channels));
	double signal = 0;
	double error = 0;
	const size_t edge = 400;
	const size_t end = made.size() / channels - edge;
	for (int c = 0; c < channels; c++)
	{
		// The sine and cosine closest to the result
		double ss = 0, cc = 0, sc = 0, ys = 0, yc = 0;
		const double step = 2.0 * 3.14159265358979 * frequency / to;
		for (size_t i = edge; i < end; i++)
		{
			const double sine = std::sin(step * i);
			const double cosine = std::cos(step * i);
			const double value = made[i * channels + c];
			ss += sine * sine;
			cc += cosine * cosine;
			sc += sine * cosine;
			ys += value * sine;
			yc += value * cosine;
		}
		const double sines = (ys * cc - yc * sc) / (ss * cc - sc * sc);
		const double cosines = (yc * ss - ys * sc) / (ss * cc - sc * sc);
		for (size_t i = edge; i < end; i++)
		{
			const double value = exact ? wanted[i * channels + c] : sines * std::sin(step * i) + cosines * std::cos(step * i);
			signal += value * value;
			error += (value - made[i * channels + c]) * (value - made[i * channels + c]);
		}
	}
	return 10.0 * std::log10(signal / (error + 1e-20));
}

static std::vector<unsigned char> wav(const std::vector<float>& samples, int channels, int rate)
{
	std::vector<unsigned char> out;
	auto put = [&](ma_uint32 value, int bytes) { for (int i = 0; i < bytes; i++) out.push_back((value >> (i * 8)) & 255); };
	auto word = [&](const char* text) { out.insert(out.end(), text, text + 4); };
	const ma_uint32 size = (ma_uint32)samples.size() * 2;
	word("RIFF"); put(36 + size, 4); word("WAVE"); word("fmt "); put(16, 4); put(1, 2); put(channels, 2); put(rate, 4); put(rate * channels * 2, 4); put(channels * 2, 2); put(16, 2); word("data"); put(size, 4);
	for (float value : samples) put((ma_uint32)(ma_uint16)(ma_int16)std::lrint(value * 32767.0f), 2);
	return out;
}

int main()
{
	const int rates[][2] = {{44100, 48000}, {48000, 44100}, {22050, 48000}, {96000, 48000}, {11025, 44100}, {192000, 44100}, {32000, 48000}};
	for (auto& rate : rates)
	{
		std::printf("%6d -> %6d:", rate[0], rate[1]);
		for (double frequency : {440.0, 5000.0, 10000.0, 15000.0})
		{
			if (frequency > std::min(rate[0], rate[1]) * 0.4) continue;
			const double before = quality(frequency, rate[0], rate[1], 2, false, ma_format_f32, false);
			const double after = quality(frequency, rate[0], rate[1], 2, true, ma_format_f32, false);
			expect(quality(frequency, rate[0], rate[1], 2, true, ma_format_f32, true) > 75, "the conversion does not move the sound");
			std::printf("  %5.0f Hz %6.1f -> %5.1f dB", frequency, before, after);
			expect(after > 75, "the conversion is clean");
		}
		std::printf("\n");
		expect(quality(1000, rate[0], rate[1], 1, true, ma_format_f32, true) > 80, "mono is clean");
		expect(quality(1000, rate[0], rate[1], 6, true, ma_format_f32, true) > 80, "six channels are clean");
		expect(quality(1000, rate[0], rate[1], 2, true, ma_format_s16, true) > 80, "16 bit is clean");
	}

	std::vector<float> in = tone(3000, 44100, 2, 20011);
	std::vector<float> small = convert(in, 2, 44100, 48000, true, ma_format_f32, 7);
	std::vector<float> big = convert(in, 2, 44100, 48000, true, ma_format_f32, 4096);
	expect(small == big, "the size of the blocks changes nothing");
	expect(small.size() / 2 == (size_t)std::ceil(20011 * 48000.0 / 44100.0), "no frame is lost at the end");

	// Tones over half of the new sample rate have to disappear instead of coming back lower
	std::vector<float> high = convert(tone(30000, 96000, 1, 48000), 1, 96000, 44100, true, ma_format_f32, 512);
	double left = 0;
	for (size_t i = 400; i + 400 < high.size(); i++) left = std::max(left, (double)std::fabs(high[i]));
	std::printf("30 kHz going to 44.1 kHz leaves %.1f dB\n", 20 * std::log10(left / 0.5 + 1e-12));
	expect(left < 0.5 * 0.0003, "tones that do not fit are removed");

	// Changing the speed while it plays
	{
		ma_resampler_config config = ma_resampler_config_init(ma_format_f32, 2, 48000, 48000, ma_resample_algorithm_linear);
		useBestResampler(&config);
		ma_resampler resampler;
		ma_resampler_init(&config, NULL, &resampler);
		std::vector<float> source = tone(700, 48000, 2, 400000);
		std::vector<float> out(960);
		size_t position = 0;
		float last = 0;
		float jump = 0;
		for (int i = 0; i < 300; i++)
		{
			ma_resampler_set_rate_ratio(&resampler, 1.0f + 0.9f * (float)std::sin(i * 0.05));
			ma_uint64 countIn = 480 * 3;
			ma_uint64 countOut = 480;
			ma_resampler_process_pcm_frames(&resampler, source.data() + position * 2, &countIn, out.data(), &countOut);
			position += (size_t)countIn;
			expect(countOut == 480, "speed changes keep the output full");
			for (int f = 0; f < 480; f++)
			{
				if (i > 0 || f > 0) jump = std::max(jump, std::fabs(out[f * 2] - last));
				last = out[f * 2];
			}
		}
		expect(jump < 0.12f, "speed changes do not click");
		for (float ratio : {40.0f, 100.0f, 0.01f})
		{
			ma_resampler_set_rate_ratio(&resampler, ratio);
			ma_uint64 countIn = 100000;
			ma_uint64 countOut = 480;
			ma_resampler_process_pcm_frames(&resampler, source.data(), &countIn, out.data(), &countOut);
			expect(countOut == 480, "extreme speeds work");
		}
		ma_resampler_uninit(&resampler, NULL);
	}

	// Through a decoder: same length and aligned, also after a seek
	{
		std::vector<float> source = tone(1000, 44100, 2, 44100);
		std::vector<unsigned char> file = wav(source, 2, 44100);
		ma_decoder_config config = codecDecoderConfig(ma_format_f32, 2, 48000);
		ma_decoder decoder;
		expect(ma_decoder_init_memory(file.data(), file.size(), &config, &decoder) == MA_SUCCESS, "the decoder opens");
		std::vector<float> wanted = tone(1000, 48000, 2, 48000);
		for (int pass = 0; pass < 3; pass++)
		{
			std::vector<float> out((size_t)50000 * 2);
			ma_uint64 total = 0;
			ma_uint64 got = 0;
			while (total < 50000 && ma_decoder_read_pcm_frames(&decoder, out.data() + total * 2, std::min<ma_uint64>(777, 50000 - total), &got) == MA_SUCCESS) total += got;
			expect(total == 48000, "a second of sound is still a second");
			double worst = 0;
			for (size_t i = 200; i < 47800 * 2; i++) worst = std::max(worst, (double)std::fabs(out[i] - wanted[i]));
			expect(worst < 0.0005, "the decoded sound is aligned");
			ma_decoder_seek_to_pcm_frame(&decoder, 0);
		}
		ma_decoder_uninit(&decoder);
	}

	{
		std::vector<float> source = tone(1000, 44100, 2, 44100 * 60);
		for (bool best : {false, true})
		{
			auto start = std::chrono::steady_clock::now();
			convert(source, 2, 44100, 48000, best, ma_format_f32, 480);
			std::printf("%s: %.2f ms for a minute of stereo\n", best ? "sinc" : "linear", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
		}
	}

	std::printf(failures == 0 ? "resampler ok\n" : "%d failures\n", failures);
	return failures == 0 ? 0 : 1;
}
