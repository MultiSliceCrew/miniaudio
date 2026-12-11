#include "hxminiaudio.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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

static void put32(std::vector<unsigned char>& out, uint32_t value)
{
	for (int i = 0; i < 4; i++) out.push_back((value >> (i * 8)) & 0xFF);
}

static void put16(std::vector<unsigned char>& out, uint16_t value)
{
	out.push_back(value & 0xFF);
	out.push_back((value >> 8) & 0xFF);
}

static std::vector<unsigned char> makeWav(int rate, int frames)
{
	std::vector<unsigned char> wav;
	const char* riff = "RIFF";
	wav.insert(wav.end(), riff, riff + 4);
	put32(wav, 36 + frames * 4);
	const char* wave = "WAVEfmt ";
	wav.insert(wav.end(), wave, wave + 8);
	put32(wav, 16);
	put16(wav, 1);
	put16(wav, 2);
	put32(wav, rate);
	put32(wav, rate * 4);
	put16(wav, 4);
	put16(wav, 16);
	const char* data = "data";
	wav.insert(wav.end(), data, data + 4);
	put32(wav, frames * 4);
	for (int i = 0; i < frames; i++)
	{
		int16_t sample = (int16_t)(std::sin(i * 0.05) * 12000);
		put16(wav, (uint16_t)sample);
		put16(wav, (uint16_t)sample);
	}
	return wav;
}

static void wait(int milliseconds)
{
	std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}

static float peakOf(const std::vector<float>& data)
{
	float peak = 0.0f;
	for (float value : data) peak = std::fmax(peak, std::fabs(value));
	return peak;
}

static std::vector<float> stereoSine(int rate, int frames, float amplitude, float frequency)
{
	std::vector<float> data((size_t)frames * 2);
	for (int i = 0; i < frames; i++)
	{
		float value = amplitude * std::sin(2.0f * 3.14159265f * frequency * i / rate);
		data[(size_t)i * 2] = value;
		data[(size_t)i * 2 + 1] = value * 0.5f;
	}
	return data;
}

static bool fileExists(const char* path)
{
	FILE* file = std::fopen(path, "rb");
	if (file == NULL) return false;
	std::fclose(file);
	return true;
}

static void testEffectsAndRender(int rate, const std::vector<unsigned char>& wav, const char* ogg)
{
	int fx = hxminiaudio::groupCreate(-1);
	expect(fx >= 0, "effects group");
	int channels = hxminiaudio::engineChannels();
	if (channels != 2)
	{
		std::printf("skip stereo effect checks, %d channels\n", channels);
		return;
	}

	std::vector<float> loud = stereoSine(rate, rate / 2, 0.9f, 220.0f);
	expect(hxminiaudio::effectSetCompressor(fx, -20.0f, 4.0f, 1.0f, 50.0f, 0.0f, 6.0f), "compressor set");
	expect(hxminiaudio::effectApplyBuffer(fx, loud.data(), rate / 2), "compressor applied");
	expect(peakOf(loud) < 0.6f, "compressor lowers peaks");
	expect(hxminiaudio::effectGetReduction(fx) < -5.0f, "compressor reports reduction");
	hxminiaudio::effectSetCompressor(fx, 0, 1, 0, 0, 0, 0);

	std::vector<float> hot = stereoSine(rate, rate / 4, 1.5f, 330.0f);
	expect(hxminiaudio::effectSetLimiter(fx, -1.0f, 80.0f), "limiter set");
	hxminiaudio::effectApplyBuffer(fx, hot.data(), rate / 4);
	expect(peakOf(hot) <= 0.8913f + 1e-4f, "limiter holds the ceiling");
	expect(hxminiaudio::effectGetReduction(fx) < -3.0f, "limiter reports reduction");
	hxminiaudio::effectSetLimiter(fx, 0, 0);

	std::vector<float> wide = stereoSine(rate, 512, 0.5f, 440.0f);
	hxminiaudio::effectSetWidth(fx, 0.0f);
	hxminiaudio::effectApplyBuffer(fx, wide.data(), 512);
	bool mono = true;
	for (int i = 0; i < 512; i++) if (std::fabs(wide[(size_t)i * 2] - wide[(size_t)i * 2 + 1]) > 1e-5f) mono = false;
	expect(mono, "width 0 makes mono");
	hxminiaudio::effectSetWidth(fx, 1.0f);

	std::vector<float> trem = stereoSine(rate, rate, 0.5f, 440.0f);
	std::vector<float> dry = trem;
	hxminiaudio::effectSetTremolo(fx, 4.0f, 1.0f);
	hxminiaudio::effectApplyBuffer(fx, trem.data(), rate);
	float quiet = 1.0f;
	for (int window = 0; window < rate - 256; window += 256)
	{
		float peak = 0.0f;
		for (int i = window; i < window + 256; i++) peak = std::fmax(peak, std::fabs(trem[(size_t)i * 2]));
		quiet = std::fmin(quiet, peak);
	}
	expect(quiet < 0.05f, "tremolo dips to silence");
	hxminiaudio::effectSetTremolo(fx, 0, 0);

	std::vector<float> wet = dry;
	expect(hxminiaudio::effectSetChorus(fx, 1.5f, 3.0f, 12.0f, 0.2f, 0.6f), "chorus set");
	hxminiaudio::effectApplyBuffer(fx, wet.data(), rate);
	bool changed = false;
	bool finite = true;
	for (size_t i = 0; i < wet.size(); i++)
	{
		if (std::fabs(wet[i] - dry[i]) > 1e-3f) changed = true;
		if (!std::isfinite(wet[i])) finite = false;
	}
	expect(changed && finite, "chorus changes the sound");
	expect(hxminiaudio::effectSetChorus(fx, 0, 0, 0, 0, 0), "chorus off");
	hxminiaudio::effectClear(fx);
	hxminiaudio::groupRelease(fx);

	const char* source = "/tmp/hxma_source.wav";
	FILE* file = std::fopen(source, "wb");
	std::fwrite(wav.data(), 1, wav.size(), file);
	std::fclose(file);

	const char* paths[2] = {source, source};
	double offsets[2] = {0.0, 250.0};
	float volumes[2] = {1.0f, 0.5f};
	float pans[2] = {-1.0f, 1.0f};
	double mixed = hxminiaudio::renderMix("/tmp/hxma_mix.wav", 2, paths, offsets, volumes, pans, 44100, 2, 0, -1.0f, -2);
	expect(std::fabs(mixed - 350.0) < 2.0, "mix is as long as the last track");
	float lows[8];
	float highs[8];
	double stats[6];
	expect(hxminiaudio::fileAnalyze("/tmp/hxma_mix.wav", lows, highs, 8, stats) > 0, "mix readable");
	expect(stats[1] > 0.85 && stats[1] < 0.9, "mix normalized to -1 dB");
	expect(hxminiaudio::renderMix("/tmp/hxma_bad.wav", 1, paths, NULL, NULL, NULL, 44100, 2, 500.0, 0.0f, -2) > 499.0, "fixed length mix");

	double converted = hxminiaudio::fileConvert(source, "/tmp/hxma_mono.wav", 8000, 1);
	expect(std::fabs(converted - 100.0) < 2.0, "convert keeps length");
	expect(hxminiaudio::fileAnalyze("/tmp/hxma_mono.wav", lows, highs, 8, stats) > 0 && std::fabs(stats[0] - 100.0) < 2.0, "converted readable");

	expect(std::fabs(hxminiaudio::fileReverse(source, "/tmp/hxma_reverse.wav") - 100.0) < 1.0, "reverse keeps length");
	double trimmed = hxminiaudio::fileTrim(source, "/tmp/hxma_trim.wav", 20.0, 70.0, 5.0, 5.0);
	expect(std::fabs(trimmed - 50.0) < 1.0, "trim length");
	expect(hxminiaudio::fileTrim(source, "/tmp/hxma_none.wav", 80.0, 20.0, 0, 0) < 0, "trim rejects empty range");
	expect(hxminiaudio::fileConvert("/nonexistent.ogg", "/tmp/x.wav", 0, 0) < 0, "convert missing file");

	if (ogg != NULL && fileExists(ogg))
	{
		int frames = hxminiaudio::fileAnalyze(ogg, lows, highs, 8, stats);
		expect(frames > 0, "ogg decodes");
		expect(hxminiaudio::fileConvert(ogg, "/tmp/hxma_ogg.wav", 0, 0) > 0, "ogg converts");
		int sound = hxminiaudio::soundLoadFile(ogg, false);
		expect(sound >= 0, "ogg loads as a sound");
		if (sound >= 0) hxminiaudio::soundRelease(sound);
	}
}

int main(int argc, char** argv)
{
	expect(hxminiaudio::engineInitEx(48000, 10, true), "engine starts");
	int rate = hxminiaudio::engineSampleRate();
	expect(rate > 0, "sample rate");

	std::vector<unsigned char> wav = makeWav(22050, 2205);
	int group = hxminiaudio::groupCreate(-1);
	expect(group >= 0, "group created");
	int child = hxminiaudio::groupCreate(group);
	expect(child >= 0, "child group created");

	int hit = hxminiaudio::soundLoadMemoryDecoded(wav.data(), (int)wav.size(), child);
	expect(hit >= 0, "decoded sound loaded");
	expect(std::fabs(hxminiaudio::soundGetLength(hit) - 100.0) < 2.0, "decoded length is 100 ms");

	hxminiaudio::soundSetMaxVoices(hit, 3);
	for (int i = 0; i < 6; i++) expect(hxminiaudio::soundPlayOneShot(hit, 0.8f, 1.0f + i * 0.1f, 0.0f, -1) >= 0, "one shot plays");
	expect(hxminiaudio::soundVoices(hit) == 3, "voice limit keeps 3 voices");

	expect(hxminiaudio::effectSetLowPass(group, 800, 4), "low pass on group");
	expect(hxminiaudio::effectSetLowPass(group, 1200, 4), "low pass retune");
	expect(hxminiaudio::effectSetHighPass(-1, 120, 2), "high pass on master");
	expect(hxminiaudio::effectSetEcho(child, 120, 0.4f, 0.5f), "echo on child group");
	hxminiaudio::effectSetGain(group, 0.9f);

	wait(400);
	hxminiaudio::engineUpdate();
	expect(hxminiaudio::soundVoices(hit) == 0, "finished one shots are released");

	int loop = hxminiaudio::soundLoadMemory(wav.data(), (int)wav.size());
	expect(loop >= 0, "streamed memory sound loaded");
	hxminiaudio::soundPlayOneShot(loop, 1.0f, 1.0f, 0.0f, group);
	expect(hxminiaudio::soundVoices(loop) == 1, "one shot from a streamed sound");
	hxminiaudio::soundRelease(loop);
	expect(hxminiaudio::soundCount() == 1, "releasing the source releases its voices");

	hxminiaudio::effectClear(group);
	hxminiaudio::groupRelease(group);
	expect(hxminiaudio::soundPlayOneShot(hit, 1.0f, 1.0f, 0.0f, -1) >= 0, "plays after parent group release");
	wait(50);
	expect(hxminiaudio::enginePeak() >= 0.0f, "master peak");
	expect(hxminiaudio::deviceCount() >= 1, "devices listed");
	expect(std::strlen(hxminiaudio::deviceNameAt(0)) > 0, "device name");

	hxminiaudio::soundRelease(hit);

	int changes = hxminiaudio::deviceChangeCount();
	expect(hxminiaudio::deviceSelect(0), "select device 0");
	expect(hxminiaudio::deviceSelected() == 0, "device 0 selected");
	expect(hxminiaudio::deviceSelect(-1), "select default device");
	expect(hxminiaudio::deviceSelected() == -1, "default device selected");
	expect(hxminiaudio::deviceChangeCount() == changes + 2, "device changes counted");
	expect(!hxminiaudio::deviceSelect(999), "invalid device rejected");

	const char* recordPath = "native_test_record.wav";
	expect(hxminiaudio::recordStart(recordPath), "recording starts");
	expect(hxminiaudio::recordActive(), "recording active");

	int tone = hxminiaudio::soundCreateTone(0, 1000.0, 0.5f, -1);
	expect(tone >= 0, "tone created");
	double startAt = hxminiaudio::engineTime() + 50.0;
	expect(hxminiaudio::soundPlayAt(tone, startAt), "tone scheduled");
	hxminiaudio::soundStopAt(tone, startAt + 300.0, 20.0);
	wait(20);
	expect(!hxminiaudio::soundIsPlaying(tone) || hxminiaudio::enginePeak() < 0.01f, "tone waits for its start time");
	wait(200);
	hxminiaudio::engineUpdate();

	std::vector<float> wave(512);
	expect(hxminiaudio::engineWaveform(wave.data(), 512) == 512, "waveform read");
	float wavePeak = 0.0f;
	for (float value : wave) wavePeak = std::fabs(value) > wavePeak ? std::fabs(value) : wavePeak;
	expect(wavePeak > 0.1f, "waveform has the tone");

	std::vector<float> bands(32);
	expect(hxminiaudio::engineSpectrum(bands.data(), 32, 20.0f, 20000.0f) == 32, "spectrum read");
	int loudest = 0;
	for (int i = 1; i < 32; i++)
		if (bands[i] > bands[loudest]) loudest = i;
	double low = 20.0 * std::exp(std::log(1000.0) * loudest / 32);
	double high = 20.0 * std::exp(std::log(1000.0) * (loudest + 1) / 32);
	expect(low <= 1100.0 && high >= 900.0, "spectrum peak near 1 kHz");

	hxminiaudio::soundSetToneFrequency(tone, 220.0);
	hxminiaudio::soundSetToneAmplitude(tone, 0.2f);
	wait(200);
	hxminiaudio::engineUpdate();
	expect(!hxminiaudio::soundIsPlaying(tone), "tone stopped at its stop time");

	int noise = hxminiaudio::soundCreateNoise(1, 0.3f, -1);
	expect(noise >= 0, "noise created");
	expect(hxminiaudio::soundPlay(noise), "noise plays");
	wait(100);
	hxminiaudio::soundStop(noise);

	double recorded = hxminiaudio::recordStop();
	expect(!hxminiaudio::recordActive(), "recording stopped");
	expect(recorded > 300.0, "recorded audio length");
	FILE* file = std::fopen(recordPath, "rb");
	expect(file != NULL, "recording written");
	if (file != NULL)
	{
		std::fseek(file, 0, SEEK_END);
		long size = std::ftell(file);
		std::fclose(file);
		long expected = (long)(recorded / 1000.0 * rate) * 4;
		expect(size > 44 && std::labs(size - 44 - expected) < 64, "wav size matches recorded time");
		std::remove(recordPath);
	}

	expect(hxminiaudio::effectSetEqualizer(-1, 6.0f, -3.0f, 2.0f, 0, 0, 0), "equalizer on master");
	expect(hxminiaudio::effectSetReverb(-1, 0.8f, 0.5f, 0.4f), "reverb on master");
	hxminiaudio::effectSetDrive(-1, 0.5f);
	hxminiaudio::effectSetBitcrush(-1, 8, 2);
	int fx = hxminiaudio::soundCreateTone(0, 440.0, 0.4f, -1);
	expect(hxminiaudio::soundPlay(fx), "tone plays through effects");
	wait(150);
	float fxPeak = hxminiaudio::enginePeak();
	expect(fxPeak > 0.0f && fxPeak < 4.0f && !std::isnan(fxPeak), "effects produce sound");
	hxminiaudio::soundStop(fx);
	hxminiaudio::effectClear(-1);
	expect(hxminiaudio::effectSetReverb(-1, 0.5f, 0.5f, 0.0f), "reverb off");

	hxminiaudio::soundSetSpatial(fx, true);
	expect(hxminiaudio::soundIsSpatial(fx), "spatial on");
	hxminiaudio::soundSetPosition(fx, 4.0f, 0.0f, 0.0f);
	hxminiaudio::soundSetDistance(fx, 2, 1.0f, 10.0f, 1.0f);
	hxminiaudio::listenerSetPosition(0.0f, 0.0f, 0.0f);
	hxminiaudio::listenerSetDirection(0.0f, 0.0f, -1.0f);
	expect(hxminiaudio::soundPlay(fx), "spatial tone plays");
	wait(100);
	hxminiaudio::soundStop(fx);
	hxminiaudio::soundSetSpatial(fx, false);
	expect(!hxminiaudio::soundIsSpatial(fx), "spatial off");
	hxminiaudio::soundRelease(fx);

	expect(hxminiaudio::captureDeviceCount() >= 0, "capture devices listed");
	expect(!hxminiaudio::captureActive(), "capture idle");
	expect(hxminiaudio::captureStop() == 0, "capture stop when idle");

	hxminiaudio::soundRelease(tone);
	hxminiaudio::soundRelease(noise);
	testEffectsAndRender(rate, wav, argc > 1 ? argv[1] : NULL);

	hxminiaudio::engineShutdown();
	expect(!hxminiaudio::recordActive(), "shutdown keeps recording stopped");

	if (failures == 0) std::printf("ok\n");
	{
		float lows[16];
		float highs[16];
		double stats[6];
		int frames = hxminiaudio::memoryAnalyze(wav.data(), (int)wav.size(), lows, highs, 16, stats);
		expect(frames == 2205, "memory analyze frames");
		expect(std::fabs(stats[0] - 100.0) < 1.0, "memory analyze length");
		expect(stats[1] > 0.35 && stats[1] < 0.38, "memory analyze peak");
		expect(stats[2] > 0.2 && stats[2] < 0.3, "memory analyze rms");
		expect(highs[0] > 0.3 && lows[0] < -0.3, "memory analyze overview");
		int pcmFrames = hxminiaudio::bufferAnalyze(wav.data() + 44, (int)wav.size() - 44, 16, 2, 22050, lows, highs, 16, stats);
		expect(pcmFrames == 2205, "buffer analyze frames");
		expect(stats[1] > 0.35 && stats[1] < 0.38, "buffer analyze peak");
		expect(hxminiaudio::fileAnalyze("/nonexistent.wav", lows, highs, 16, stats) == -1, "missing file");
	}

	{
		expect(!hxminiaudio::probeArm(0.2f), "probe needs capture");
		expect(hxminiaudio::probeResult() < 0, "probe empty");
		const double wall = hxminiaudio::wallTime();
		expect(wall > 0, "wall clock");
		wait(50);
		const double renderAt = hxminiaudio::engineWallAt(hxminiaudio::engineTime() + 100);
		expect(renderAt < 0 || std::fabs(renderAt - (hxminiaudio::wallTime() + 100)) < 150, "engine wall mapping");
		expect(hxminiaudio::playbackPeriod() >= 0, "playback period");
	}

	return failures == 0 ? 0 : 1;
}
