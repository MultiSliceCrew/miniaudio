#include "hxminiaudio.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

static int failures = 0;

static void expect(bool condition, const char* label)
{
	if (condition) return;
	std::printf("FAIL: %s\n", label);
	failures++;
}

static void wait(int milliseconds)
{
	std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}

static std::vector<float> readWav(const char* path)
{
	std::vector<float> out;
	FILE* file = std::fopen(path, "rb");
	if (file == NULL) return out;
	std::fseek(file, 44, SEEK_SET);
	int16_t frame[2];
	while (std::fread(frame, sizeof(int16_t), 2, file) == 2) out.push_back(frame[0] / 32768.0f);
	std::fclose(file);
	return out;
}

static double highestStep(const std::vector<float>& wave)
{
	double highest = 0;
	for (size_t i = 1; i < wave.size(); i++)
		highest = std::fmax(highest, std::fabs(wave[i] - wave[i - 1]));
	return highest;
}

static std::vector<float> perform(bool smooth)
{
	const char* path = "smooth_test.wav";
	hxminiaudio::engineSetSmooth(smooth);
	expect(hxminiaudio::engineInitEx(48000, 5, true), "the engine starts");
	const int rate = 44100;
	std::vector<float> pcm((size_t)rate * 20 * 2);
	for (size_t i = 0; i < pcm.size() / 2; i++)
		pcm[i * 2] = pcm[i * 2 + 1] = (float)(0.8 * std::sin(2.0 * 3.14159265358979 * 100.0 * i / rate));
	const int sound = hxminiaudio::soundLoadPcm((const unsigned char*)pcm.data(), (int)(pcm.size() * sizeof(float)), 32, 2, rate, -1);
	expect(sound >= 0, "the sound loads");
	expect(hxminiaudio::recordStart(path), "the recording starts");
	hxminiaudio::soundPlay(sound);
	for (int i = 0; i < 6; i++)
	{
		wait(37 + i * 3);
		hxminiaudio::soundStop(sound);
		wait(12);
		hxminiaudio::soundPlay(sound);
	}
	for (int i = 0; i < 6; i++)
	{
		wait(33);
		hxminiaudio::soundSeek(sound, 1000 + i * 302.7);
	}
	for (int i = 0; i < 6; i++)
	{
		wait(33);
		hxminiaudio::soundSetVolume(sound, i % 2 == 0 ? 0.2f : 1.0f);
	}
	wait(33);
	hxminiaudio::soundStop(sound);
	wait(30);
	hxminiaudio::recordStop();
	hxminiaudio::soundRelease(sound);
	hxminiaudio::engineShutdown();
	std::vector<float> wave = readWav(path);
	std::remove(path);
	return wave;
}

static double frequencyAt(double pitch)
{
	const char* path = "smooth_test.wav";
	hxminiaudio::engineInitEx(48000, 5, true);
	const int rate = 44100;
	std::vector<float> pcm((size_t)rate * 6 * 2);
	for (size_t i = 0; i < pcm.size() / 2; i++)
		pcm[i * 2] = pcm[i * 2 + 1] = (float)(0.5 * std::sin(2.0 * 3.14159265358979 * 1000.0 * i / rate));
	const int sound = hxminiaudio::soundLoadPcm((const unsigned char*)pcm.data(), (int)(pcm.size() * sizeof(float)), 32, 2, rate, -1);
	hxminiaudio::soundPlay(sound);
	hxminiaudio::soundSetPitch(sound, 1.7f);
	wait(60);
	hxminiaudio::soundSetPitch(sound, (float)pitch);
	wait(60);
	hxminiaudio::recordStart(path);
	wait(1200);
	hxminiaudio::recordStop();
	hxminiaudio::soundRelease(sound);
	hxminiaudio::engineShutdown();
	const std::vector<float> wave = readWav(path);
	std::remove(path);
	double first = -1;
	double last = -1;
	int cycles = -1;
	for (size_t i = 1; i < wave.size(); i++)
	{
		if (wave[i - 1] >= 0 || wave[i] < 0) continue;
		last = i - 1 + wave[i - 1] / (double)(wave[i - 1] - wave[i]);
		if (first < 0) first = last;
		cycles++;
	}
	return cycles > 0 ? cycles * 48000.0 / (last - first) : 0;
}

static double centerLevel(double frequency, float amount, bool sides)
{
	const int chain = hxminiaudio::chainCreate(48000, 2);
	expect(chain != -1, "the chain is made");
	hxminiaudio::effectSetCenterCut(chain, amount, 120, 9000);
	std::vector<float> data(48000 * 2);
	for (int i = 0; i < 48000; i++)
	{
		const float value = (float)(0.5 * std::sin(2.0 * 3.14159265358979 * frequency * i / 48000));
		data[(size_t)i * 2] = value;
		data[(size_t)i * 2 + 1] = sides ? -value : value;
	}
	hxminiaudio::effectApplyBuffer(chain, data.data(), 48000);
	double sum = 0;
	for (int i = 24000; i < 48000; i++) sum += data[(size_t)i * 2] * data[(size_t)i * 2];
	hxminiaudio::chainRelease(chain);
	return 10.0 * std::log10(sum / 24000 / 0.125 + 1e-12);
}

int main()
{
	hxminiaudio::engineSetBackends("null");
	const double limit = 0.03;
	const double before = highestStep(perform(false));
	const double after = highestStep(perform(true));
	std::printf("highest step: %.3f with clicks, %.3f without\n", before, after);
	expect(before > limit * 3, "the test makes clicks");
	expect(after < limit, "there are no clicks");

	const double normal = frequencyAt(1.0);
	const double half = frequencyAt(1.25);
	std::printf("1000 Hz plays at %.4f Hz, and at %.4f Hz 1.25x faster\n", normal, half);
	expect(std::fabs(normal - 1000.0) < 0.02, "the speed goes back to the exact one");
	expect(std::fabs(half - 1250.0) < 0.02, "a changed speed is exact");

	const double voice = centerLevel(1000, 1, false);
	const double bass = centerLevel(40, 1, false);
	const double side = centerLevel(1000, 1, true);
	const double half2 = centerLevel(1000, 0.5f, false);
	std::printf("center cut: voices %.1f dB, bass %.1f dB, sides %.1f dB, half %.1f dB\n", voice, bass, side, half2);
	expect(voice < -25, "the center goes away");
	expect(bass > -2 && side > -0.1 && side < 0.1, "the bass and the sides stay");
	expect(half2 < -4 && half2 > -8, "half of the center goes away");

	std::printf(failures == 0 ? "ok\n" : "%d failures\n", failures);
	return failures == 0 ? 0 : 1;
}
