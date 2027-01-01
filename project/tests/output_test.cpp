#include "hxminiaudio.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

static int failures = 0;
static const int RATE = 48000;

static void expect(bool condition, const char* label)
{
	if (!condition)
	{
		std::printf("FAIL: %s\n", label);
		failures++;
	}
}

static double decibels(double value)
{
	return 20.0 * std::log10(value > 1e-12 ? value : 1e-12);
}

static std::vector<float> tone(double frequency, double seconds, double left, double right)
{
	std::vector<float> out((size_t)(seconds * RATE) * 2);
	for (size_t i = 0; i < out.size() / 2; i++)
	{
		const double value = std::sin(6.283185307179586 * frequency * i / RATE);
		out[i * 2] = (float)(value * left);
		out[i * 2 + 1] = (float)(value * right);
	}
	return out;
}

static std::vector<float> noise(double seconds, float volume, unsigned seed)
{
	std::vector<float> out((size_t)(seconds * RATE) * 2);
	for (float& value : out)
	{
		seed = seed * 1664525u + 1013904223u;
		value = ((seed >> 8 & 0xFFFF) / 32768.0f - 1.0f) * volume;
	}
	return out;
}

static void run(int chain, std::vector<float>& data, size_t block)
{
	const size_t frames = data.size() / 2;
	for (size_t done = 0; done < frames; done += block)
		hxminiaudio::effectApplyBuffer(chain, data.data() + done * 2, (int)(frames - done < block ? frames - done : block));
}

static double level(const std::vector<float>& data, int side, double frequency)
{
	const size_t frames = data.size() / 2;
	const size_t from = frames / 2;
	const size_t whole = (size_t)(std::floor((frames - from) * frequency / RATE) * RATE / frequency);
	double real = 0, imaginary = 0;
	for (size_t i = 0; i < whole; i++)
	{
		const double angle = 6.283185307179586 * frequency * i / RATE;
		const double window = 0.5 - 0.5 * std::cos(6.283185307179586 * i / whole);
		real += data[(from + i) * 2 + side] * std::cos(angle) * window;
		imaginary += data[(from + i) * 2 + side] * std::sin(angle) * window;
	}
	return 4.0 * std::sqrt(real * real + imaginary * imaginary) / whole;
}

static int lagOf(const std::vector<float>& data, int range)
{
	const size_t frames = data.size() / 2;
	double best = -1e30;
	int lag = 0;
	for (int shift = -range; shift <= range; shift++)
	{
		double sum = 0;
		for (size_t i = frames / 2; i < frames - (size_t)range - 1; i++) sum += (double)data[i * 2] * data[(i + shift) * 2 + 1];
		if (sum > best)
		{
			best = sum;
			lag = shift;
		}
	}
	return lag;
}

static void limiter()
{
	const int chain = hxminiaudio::chainCreate(RATE, 2);
	hxminiaudio::effectSetLookaheadLimiter(chain, -1, 5, 80);
	const float ceiling = std::pow(10.0f, -1.0f / 20.0f);

	std::vector<float> loud = noise(3, 1.0f, 7);
	for (size_t i = 0; i < loud.size(); i++) loud[i] *= (i / 9600) % 3 == 0 ? 4.0f : 0.3f;
	run(chain, loud, 333);
	float highest = 0;
	for (float value : loud) highest = std::fmax(highest, std::fabs(value));
	expect(highest <= ceiling + 1e-5f, "the lookahead limiter keeps the ceiling");

	std::vector<float> sine = tone(100, 3, 1.8, 1.8);
	run(chain, sine, 480);
	const double base = level(sine, 0, 100);
	double rest = 0;
	for (int k = 2; k <= 9; k++) rest += std::pow(level(sine, 0, 100.0 * k), 2);
	const double distortion = decibels(std::sqrt(rest) / base);
	std::printf("limiter: distortion of a 100 Hz tone 6 dB over %.1f dB, level %.2f dB\n", distortion, decibels(base));
	expect(distortion < -45, "the lookahead limiter doesn't distort the bass");

	std::vector<float> quiet = tone(440, 1, 0.5, 0.5);
	const std::vector<float> original = quiet;
	hxminiaudio::effectSetLookaheadLimiter(chain, -1, 5, 80);
	run(chain, quiet, 480);
	const size_t delay = (size_t)(0.005 * RATE);
	double difference = 0;
	for (size_t i = delay; i < quiet.size() / 2; i++) difference = std::fmax(difference, std::fabs(quiet[i * 2] - original[(i - delay) * 2]));
	expect(difference < 1e-6, "the lookahead limiter only delays what is under the ceiling");
	hxminiaudio::chainRelease(chain);
}

static void filters()
{
	double worst = 0;
	for (int total = 1; total <= 10; total++)
	{
		std::vector<float> together = noise(0.3, 0.5f, 11);
		std::vector<float> apart = together;
		const int chain = hxminiaudio::chainCreate(RATE, 2);
		for (int band = 0; band < total; band++) hxminiaudio::effectSetGraphicBand(chain, band, band % 2 == 0 ? 6.0f : -5.0f);
		size_t done = 0;
		for (size_t size = 1; done < together.size() / 2; size = size % 97 + 1)
		{
			const size_t count = std::min(size, together.size() / 2 - done);
			hxminiaudio::effectApplyBuffer(chain, together.data() + done * 2, (int)count);
			done += count;
		}
		hxminiaudio::chainRelease(chain);
		for (int band = 0; band < total; band++)
		{
			const int alone = hxminiaudio::chainCreate(RATE, 2);
			hxminiaudio::effectSetGraphicBand(alone, band, band % 2 == 0 ? 6.0f : -5.0f);
			run(alone, apart, 480);
			hxminiaudio::chainRelease(alone);
		}
		for (size_t i = 0; i < apart.size(); i++) worst = std::fmax(worst, std::fabs(apart[i] - together[i]));
	}
	std::printf("filters: together and one by one differ by %.1f dB\n", decibels(worst));
	expect(worst < 1e-4, "bands give the same sound together and one by one");
}

static void compressor()
{
	const int chain = hxminiaudio::chainCreate(RATE, 2);
	hxminiaudio::effectSetCompressor(chain, -20, 4, 0.01f, 2000, 0, 0);
	std::vector<float> sound(RATE * 2, 0.5f);
	run(chain, sound, 480);
	const double wanted = -20 + (decibels(0.5) + 20) / 4;
	const double got = decibels(sound[sound.size() - 1]);
	std::printf("compressor: %.3f dB, expected %.3f dB\n", got, wanted);
	expect(std::fabs(got - wanted) < 0.02, "the compressor follows its curve");
	hxminiaudio::chainRelease(chain);
}

static void smallSpeakers()
{
	const int chain = hxminiaudio::chainCreate(RATE, 2);
	hxminiaudio::effectSetVirtualBass(chain, 1, 120, false);
	std::vector<float> bass = tone(55, 3, 0.4, 0.4);
	run(chain, bass, 480);
	const double root = level(bass, 0, 55), second = level(bass, 0, 110), third = level(bass, 0, 165), fourth = level(bass, 0, 220), eighth = level(bass, 0, 880);
	std::printf("small speakers: 55 Hz %.1f dB, 110 Hz %.1f dB, 165 Hz %.1f dB, 220 Hz %.1f dB, 880 Hz %.1f dB\n", decibels(root), decibels(second), decibels(third), decibels(fourth), decibels(eighth));
	expect(std::fabs(decibels(root / 0.4)) < 0.5, "the bass stays when it isn't cut");
	expect(decibels(third / 0.4) > -14 && decibels(fourth / 0.4) > -20, "small speakers get notes over the bass");
	expect(decibels(eighth / 0.4) < -40, "nothing is added far over the bass");

	std::vector<float> soft = tone(55, 3, 0.04, 0.04);
	run(chain, soft, 480);
	expect(std::fabs(decibels(level(soft, 0, 165) / third) + 20) < 1, "what is added follows the volume");

	std::vector<float> voice = tone(1000, 2, 0.4, 0.4);
	run(chain, voice, 480);
	expect(std::fabs(decibels(level(voice, 0, 1000) / 0.4)) < 0.2, "voices stay as they were");

	hxminiaudio::effectSetVirtualBass(chain, 1, 120, true);
	std::vector<float> trimmed = tone(40, 3, 0.4, 0.4);
	run(chain, trimmed, 480);
	expect(decibels(level(trimmed, 0, 40) / 0.4) < -9, "the bass that the speaker can't play goes away");
	std::vector<float> silence(RATE * 2, 0.0f);
	run(chain, silence, 480);
	expect(std::fabs(silence[silence.size() - 1]) < 1e-6f, "silence stays silent");
	hxminiaudio::chainRelease(chain);
}

static void headphones()
{
	const int chain = hxminiaudio::chainCreate(RATE, 2);
	hxminiaudio::effectSetCrossfeed(chain, 1, 700);
	double worst = 0;
	for (double frequency : {60.0, 200.0, 500.0, 1000.0, 3000.0, 9000.0})
	{
		std::vector<float> middle = tone(frequency, 1, 0.5, 0.5);
		run(chain, middle, 480);
		worst = std::fmax(worst, std::fabs(decibels(level(middle, 0, frequency) / 0.5)));
	}
	std::printf("headphones: the middle changes %.2f dB at most\n", worst);
	expect(worst < 1.5, "what is in the middle keeps its tone");
	std::vector<float> low = tone(100, 1, 0.5, 0);
	run(chain, low, 480);
	std::vector<float> high = tone(6000, 1, 0.5, 0);
	run(chain, high, 480);
	std::printf("headphones: other ear %.1f dB at 100 Hz and %.1f dB at 6000 Hz\n", decibels(level(low, 1, 100) / level(low, 0, 100)), decibels(level(high, 1, 6000) / level(high, 0, 6000)));
	expect(decibels(level(low, 1, 100) / level(low, 0, 100)) > -3, "both ears hear the bass of one side");
	expect(decibels(level(high, 1, 6000) / level(high, 0, 6000)) < -20, "the treble stays on its side");
	hxminiaudio::chainRelease(chain);
}

static void around()
{
	const int chain = hxminiaudio::chainCreate(RATE, 2);
	hxminiaudio::effectSetOrbit(chain, 1, 90, 0);
	std::vector<float> wide = noise(1, 0.3f, 5);
	for (size_t i = 0; i < wide.size() / 2; i++) wide[i * 2 + 1] = wide[i * 2];
	run(chain, wide, 480);
	const int lag = lagOf(wide, 60);
	std::vector<float> high = tone(6000, 1, 0.4, 0.4);
	run(chain, high, 480);
	const double shadow = decibels(level(high, 0, 6000) / level(high, 1, 6000));
	std::printf("around: at the right the left ear hears it %.2f ms later and %.1f dB lower at 6000 Hz\n", -lag * 1000.0 / RATE, shadow);
	expect(lag <= -20 && lag >= -45, "the far ear hears it later");
	expect(shadow < -9, "the head covers the treble of the far ear");

	hxminiaudio::effectSetOrbit(chain, 1, 0, 0);
	std::vector<float> front = tone(1000, 1, 0.4, 0.4);
	run(chain, front, 480);
	expect(std::fabs(decibels(level(front, 0, 1000) / level(front, 1, 1000))) < 0.1, "in front both ears hear the same");

	hxminiaudio::effectSetOrbit(chain, 0, 0, 0);
	hxminiaudio::effectSetOrbit(chain, 1, 0, 180);
	std::vector<float> turning = tone(300, 6, 0.4, 0.4);
	run(chain, turning, 441);
	double jump = 0, lowest = 1e9, highest = 0;
	for (size_t i = 2000; i < turning.size() / 2; i++) jump = std::fmax(jump, std::fabs(turning[i * 2] - turning[i * 2 - 2]));
	for (size_t from = 9600; from + 9600 < turning.size() / 2; from += 9600)
	{
		double sum = 0;
		for (size_t i = from * 2; i < (from + 9600) * 2; i++) sum += (double)turning[i] * turning[i];
		sum = std::sqrt(sum / 19200);
		lowest = std::fmin(lowest, sum);
		highest = std::fmax(highest, sum);
	}
	std::printf("around: turning, volume between %.1f and %.1f dB, biggest step %.4f\n", decibels(lowest / 0.2828), decibels(highest / 0.2828), jump);
	expect(jump < 0.4 * 6.2831853 * 300 / RATE * 1.6, "turning doesn't click");
	expect(decibels(highest / lowest) < 3, "the volume stays while it turns");
	hxminiaudio::chainRelease(chain);
}

static void cost()
{
	const int chain = hxminiaudio::chainCreate(RATE, 2);
	hxminiaudio::effectSetLookaheadLimiter(chain, -1, 5, 80);
	hxminiaudio::effectSetVirtualBass(chain, 1, 120, true);
	hxminiaudio::effectSetCrossfeed(chain, 1, 700);
	hxminiaudio::effectSetOrbit(chain, 1, 0, 45);
	std::vector<float> sound = noise(10, 0.8f, 3);
	const auto start = std::chrono::steady_clock::now();
	run(chain, sound, 480);
	const double milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	std::printf("cost: %.1f ms for 10 seconds with everything on\n", milliseconds);
	expect(milliseconds < 400, "the output effects are light");
	hxminiaudio::chainRelease(chain);
}

int main()
{
	limiter();
	filters();
	compressor();
	smallSpeakers();
	headphones();
	around();
	cost();
	if (failures > 0)
	{
		std::printf("%d failures\n", failures);
		return 1;
	}
	std::printf("OK\n");
	return 0;
}
