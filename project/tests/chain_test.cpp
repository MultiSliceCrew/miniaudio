#include "hxminiaudio.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <vector>

static int failures = 0;

static void expect(bool condition, const char* label)
{
	if (!condition)
	{
		std::printf("FAIL: %s\n", label);
		failures++;
	}
}

static std::vector<float> tone(double frequency, double seconds, int rate, float volume)
{
	std::vector<float> out((size_t)(seconds * rate) * 2);
	for (size_t i = 0; i < out.size() / 2; i++) out[i * 2] = out[i * 2 + 1] = volume * (float)std::sin(6.283185307179586 * frequency * i / rate);
	return out;
}

static double rms(const std::vector<float>& data, size_t from, size_t to)
{
	double sum = 0;
	for (size_t i = from; i < to; i++) sum += (double)data[i] * data[i];
	return std::sqrt(sum / (to - from));
}

static void run(int chain, std::vector<float>& data, int block)
{
	size_t frames = data.size() / 2;
	for (size_t done = 0; done < frames; done += block)
	{
		size_t count = frames - done < (size_t)block ? frames - done : (size_t)block;
		hxminiaudio::chainProcess(chain, data.data() + done * 2, (int)count);
	}
}

static std::vector<int16_t> music(double bass, double middle, double treble, double side, int rate)
{
	std::vector<int16_t> out((size_t)rate * 8 * 2);
	for (size_t i = 0; i < out.size() / 2; i++)
	{
		double t = (double)i / rate;
		double beat = std::exp(-std::fmod(t, 0.5) * 8.0);
		double mid = bass * std::sin(6.2831853 * 60 * t) * beat + middle * std::sin(6.2831853 * 700 * t) + treble * std::sin(6.2831853 * 6000 * t) * beat;
		double wide = side * std::sin(6.2831853 * 900 * t);
		out[i * 2] = (int16_t)std::lround((mid + wide) * 20000);
		out[i * 2 + 1] = (int16_t)std::lround((mid - wide) * 20000);
	}
	return out;
}

int main()
{
	const int rate = 48000;
	expect(hxminiaudio::chainCreate(100, 2) == -1 && hxminiaudio::chainCreate(rate, 0) == -1 && hxminiaudio::chainCreate(rate, 99) == -1, "bad formats are refused");
	int chain = hxminiaudio::chainCreate(rate, 2);
	expect(chain < -1 && hxminiaudio::chainExists(chain), "a chain works without the engine");

	std::vector<float> source = tone(440, 2, rate, 0.3f);
	std::vector<float> data = source;
	run(chain, data, 512);
	double worst = 0;
	for (size_t i = 0; i < data.size(); i++) worst = std::max(worst, (double)std::fabs(data[i] - source[i]));
	expect(worst < 1e-4, "no effects leave the sound as it was");

	expect(hxminiaudio::effectSetLowPass(chain, 300, 2), "effects reach the chain");
	hxminiaudio::chainSetLevel(chain, true);
	std::vector<float> loud = tone(440, 2, rate, 0.3f);
	run(chain, loud, 700);
	double kept = rms(loud, loud.size() / 2, loud.size()) / rms(source, source.size() / 2, source.size());
	expect(std::fabs(20 * std::log10(kept)) < 0.5, "the volume stays the same");
	hxminiaudio::chainSetLevel(chain, false);
	std::vector<float> quiet = tone(4000, 2, rate, 0.3f);
	run(chain, quiet, 512);
	expect(rms(quiet, quiet.size() / 2, quiet.size()) < 0.01, "the low pass works on its own");
	hxminiaudio::chainSetLevel(chain, true);

	hxminiaudio::chainSetMix(chain, 0, 100);
	std::vector<float> fading = tone(4000, 1, rate, 0.3f);
	std::vector<float> plain = fading;
	run(chain, fading, 480);
	double jump = 0;
	for (size_t i = 2; i < fading.size(); i += 2) jump = std::max(jump, (double)std::fabs(fading[i] - fading[i - 2]));
	expect(jump < 0.3 * 6.2831853 * 4000 / rate * 1.2, "the mix moves without clicks");
	expect(std::fabs(fading[fading.size() - 2] - plain[plain.size() - 2]) < 1e-6 && hxminiaudio::chainGetMix(chain) == 0.0f, "a mix of zero is the original");
	hxminiaudio::chainSetMix(chain, 1, 0);

	hxminiaudio::effectClear(chain);
	hxminiaudio::effectSetEqualizer(chain, 12, 6, 9, 100, 1000, 6000);
	hxminiaudio::effectSetReverb(chain, 0.9f, 0.3f, 0.6f);
	hxminiaudio::effectSetEcho(chain, 180, 0.4f, 0.4f);
	hxminiaudio::effectSetChorus(chain, 0.6f, 4, 15, 0.2f, 0.4f);
	hxminiaudio::effectSetWidth(chain, 1.6f);
	std::vector<float> full = tone(110, 3, rate, 0.9f);
	auto start = std::chrono::steady_clock::now();
	run(chain, full, 512);
	double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	double top = 0;
	bool finite = true;
	for (float value : full)
	{
		finite = finite && std::isfinite(value);
		top = std::max(top, (double)std::fabs(value));
	}
	expect(finite && top <= 1.0, "loud effects never go over the limit");
	std::printf("effects take %.1f%% of a core\n", took / 3 * 100);

	std::atomic<bool> stop(false);
	std::thread worker([&]() {
		std::vector<float> block(1024, 0.2f);
		while (!stop) hxminiaudio::chainProcess(chain, block.data(), 512);
	});
	for (int i = 0; i < 300; i++)
	{
		hxminiaudio::effectSetReverb(chain, 0.5f, 0.5f, i % 2 == 0 ? 0.0f : 0.4f);
		hxminiaudio::effectSetEcho(chain, i % 3 == 0 ? 0 : 50 + i, 0.3f, 0.3f);
		hxminiaudio::chainSetMix(chain, (i % 5) / 4.0f, 5);
	}
	hxminiaudio::chainRelease(chain);
	expect(!hxminiaudio::chainExists(chain), "a chain can be released while it plays");
	stop = true;
	worker.join();
	int again = hxminiaudio::chainCreate(44100, 1);
	expect(again != chain && !hxminiaudio::chainExists(chain) && hxminiaudio::chainExists(again), "old ids stay invalid");
	hxminiaudio::chainRelease(again);
	expect(!hxminiaudio::effectSetLowPass(chain, 100, 2) && !hxminiaudio::chainProcess(chain, full.data(), 10), "released chains do nothing");

	double dark[7], bright[7], wide[7], floats[7];
	std::vector<int16_t> a = music(0.8, 0.1, 0.02, 0.0, rate);
	std::vector<int16_t> b = music(0.05, 0.2, 0.5, 0.0, rate);
	std::vector<int16_t> c = music(0.3, 0.3, 0.1, 0.3, rate);
	start = std::chrono::steady_clock::now();
	expect(hxminiaudio::toneAnalyze((unsigned char*)a.data(), (int)(a.size() * 2), 16, false, 2, rate, dark), "tone of a dark song");
	took = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	std::printf("tone of 8 seconds takes %.1f ms\n", took * 1000);
	expect(hxminiaudio::toneAnalyze((unsigned char*)b.data(), (int)(b.size() * 2), 16, false, 2, rate, bright), "tone of a bright song");
	expect(hxminiaudio::toneAnalyze((unsigned char*)c.data(), (int)(c.size() * 2), 16, false, 2, rate, wide), "tone of a wide song");
	expect(dark[0] > 0.7 && dark[1] < 0.1, "dark songs have bass");
	expect(bright[1] > 0.35 && bright[0] < 0.1, "bright songs have treble");
	expect(wide[3] > 0.2 && dark[3] < 0.01, "wide songs differ between ears");
	expect(dark[5] > 9 && dark[6] > 6, "beats leave room between them");
	std::vector<float> f(a.size());
	for (size_t i = 0; i < a.size(); i++) f[i] = a[i] / 32768.0f;
	expect(hxminiaudio::toneAnalyze((unsigned char*)f.data(), (int)(f.size() * 4), 32, true, 2, rate, floats) && std::fabs(floats[0] - dark[0]) < 1e-3, "float samples give the same tone");
	expect(!hxminiaudio::toneAnalyze((unsigned char*)a.data(), 100, 16, false, 2, rate, dark), "too little sound has no tone");
	std::vector<int16_t> silence(rate * 4, 0);
	expect(!hxminiaudio::toneAnalyze((unsigned char*)silence.data(), rate * 8, 16, false, 2, rate, dark), "silence has no tone");

	std::printf(failures == 0 ? "ok\n" : "%d failed\n", failures);
	return failures == 0 ? 0 : 1;
}
