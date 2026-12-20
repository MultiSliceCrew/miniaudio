#include "hxminiaudio.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

static int failures = 0;

static void expect(bool condition, const char* label, double value = 0)
{
	if (!condition)
	{
		std::printf("FAIL: %s (%f)\n", label, value);
		failures++;
	}
}

static void put(std::vector<unsigned char>& out, uint32_t value, int bytes)
{
	for (int i = 0; i < bytes; i++) out.push_back((value >> (i * 8)) & 0xFF);
}

static void writeStereo(const char* path, const std::vector<float>& mono, int rate)
{
	std::vector<unsigned char> wav;
	uint32_t frames = (uint32_t)mono.size();
	wav.insert(wav.end(), {'R', 'I', 'F', 'F'});
	put(wav, 36 + frames * 4, 4);
	wav.insert(wav.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
	put(wav, 16, 4);
	put(wav, 1, 2);
	put(wav, 2, 2);
	put(wav, rate, 4);
	put(wav, rate * 4, 4);
	put(wav, 4, 2);
	put(wav, 16, 2);
	wav.insert(wav.end(), {'d', 'a', 't', 'a'});
	put(wav, frames * 4, 4);
	for (float v : mono)
	{
		int16_t s = (int16_t)std::lround(std::fmax(-1.0f, std::fmin(1.0f, v)) * 32767.0f);
		put(wav, (uint16_t)s, 2);
		put(wav, (uint16_t)s, 2);
	}
	FILE* file = std::fopen(path, "wb");
	std::fwrite(wav.data(), 1, wav.size(), file);
	std::fclose(file);
}

static std::vector<float> clicks(double bpm, double firstMs, double seconds, int rate)
{
	std::vector<float> out((size_t)(seconds * rate), 0.0f);
	double period = 60.0 / bpm * rate;
	for (double t = firstMs / 1000.0 * rate; t < out.size(); t += period)
	{
		size_t start = (size_t)std::lround(t);
		for (size_t i = 0; i < 600 && start + i < out.size(); i++)
			out[start + i] += (float)(0.8 * std::exp(-(double)i / 90.0) * std::sin(2 * M_PI * 2000.0 * i / rate) + 0.5 * std::exp(-(double)i / 200.0) * std::sin(2 * M_PI * 90.0 * i / rate));
	}
	return out;
}

int main()
{
	const int rate = 44100;
	double out[8];

	std::vector<float> tone(rate * 10);
	for (size_t i = 0; i < tone.size(); i++) tone[i] = (float)(0.1 * std::sin(2 * M_PI * 1000.0 * i / rate));
	writeStereo("/tmp/m_tone.wav", tone, rate);
	expect(hxminiaudio::musicLoudness("/tmp/m_tone.wav", out) == 1, "loudness");
	expect(std::fabs(out[0] + 20.0) < 0.15, "1 kHz at -20 dBFS is -20 LUFS", out[0]);
	expect(out[1] < 0.5, "steady tone has no loudness range", out[1]);
	expect(std::fabs(out[4] + 20.0) < 0.1 && std::fabs(out[5] + 20.0) < 0.2, "peaks", out[5]);

	std::vector<float> steps(rate * 20);
	for (size_t i = 0; i < steps.size(); i++) steps[i] = (float)((i < (size_t)rate * 10 ? 0.0316 : 0.1) * std::sin(2 * M_PI * 1000.0 * i / rate));
	writeStereo("/tmp/m_steps.wav", steps, rate);
	hxminiaudio::musicLoudness("/tmp/m_steps.wav", out);
	expect(std::fabs(out[1] - 10.0) < 1.0, "two levels 10 LU apart", out[1]);

	double gain = hxminiaudio::musicNormalize("/tmp/m_tone.wav", "/tmp/m_norm.wav", -14.0, -1.0);
	expect(std::fabs(gain - 6.0) < 0.2, "normalize gain", gain);
	hxminiaudio::musicLoudness("/tmp/m_norm.wav", out);
	expect(std::fabs(out[0] + 14.0) < 0.15, "normalized to -14", out[0]);
	gain = hxminiaudio::musicNormalize("/tmp/m_tone.wav", "/tmp/m_norm2.wav", -3.0, -6.0);
	hxminiaudio::musicLoudness("/tmp/m_norm2.wav", out);
	expect(out[5] <= -5.8, "true peak ceiling respected", out[5]);

	std::vector<float> gap(rate * 9 / 2, 0.0f);
	for (size_t i = rate; i < (size_t)rate * 3; i++) gap[i] = (float)(0.3 * std::sin(2 * M_PI * 440.0 * i / rate));
	writeStereo("/tmp/m_gap.wav", gap, rate);
	expect(hxminiaudio::musicSilence("/tmp/m_gap.wav", -50.0f, out) == 1, "silence");
	expect(std::fabs(out[0] - 1000.0) < 15 && std::fabs(out[1] - 3000.0) < 15 && std::fabs(out[2] - 4500.0) < 2, "sound bounds", out[0]);

	struct Case { double bpm; double first; };
	for (Case c : {Case{128.0, 250.0}, Case{174.0, 100.0}, Case{90.0, 400.0}, Case{100.0, 0.0}})
	{
		writeStereo("/tmp/m_clicks.wav", clicks(c.bpm, c.first, 30.0, rate), rate);
		expect(hxminiaudio::musicTempo("/tmp/m_clicks.wav", 60, 200, out) == 1, "tempo");
		expect(std::fabs(out[0] - c.bpm) < 0.15, "bpm", out[0]);
		double period = 60000.0 / c.bpm;
		double offset = std::fmod(out[2] - c.first + period * 10, period);
		if (offset > period / 2) offset -= period;
		expect(std::fabs(offset) < 20.0, "first beat", out[2]);
		expect(out[1] > 1.5, "tempo confidence", out[1]);
	}

	auto notes = [&](const std::vector<int>& midi, const std::vector<double>& weights)
	{
		std::vector<float> music(rate * 16, 0.0f);
		for (size_t n = 0; n < midi.size(); n++)
		{
			double f = 440.0 * std::pow(2.0, (midi[n] - 69) / 12.0);
			for (size_t i = 0; i < music.size(); i++)
			{
				double t = (double)i / rate;
				double on = std::fmod(t * 2.0 + n * 0.37, 1.0) < 0.7 ? 1.0 : 0.3;
				music[i] += (float)(weights[n] * on * (std::sin(2 * M_PI * f * t) + 0.4 * std::sin(4 * M_PI * f * t)) * 0.05);
			}
		}
		return music;
	};
	writeStereo("/tmp/m_aminor.wav", notes({57, 59, 60, 62, 64, 65, 67, 69, 72, 76}, {3.0, 0.8, 2.0, 1.0, 2.2, 0.9, 0.8, 2.5, 1.5, 1.5}), rate);
	expect(hxminiaudio::musicKey("/tmp/m_aminor.wav", out) == 1, "key");
	expect(out[0] == 9 && out[1] == 1, "A minor", out[0] * 10 + out[1]);
	writeStereo("/tmp/m_dmajor.wav", notes({62, 64, 66, 67, 69, 71, 73, 74, 78, 81}, {3.0, 0.8, 2.2, 0.9, 2.4, 0.8, 0.8, 2.5, 1.5, 1.5}), rate);
	hxminiaudio::musicKey("/tmp/m_dmajor.wav", out);
	expect(out[0] == 2 && out[1] == 0, "D major", out[0] * 10 + out[1]);
	expect(out[2] > 0.6, "key confidence", out[2]);

	std::printf(failures == 0 ? "ok\n" : "failed\n");
	return failures == 0 ? 0 : 1;
}
