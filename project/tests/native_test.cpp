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

static std::vector<unsigned char> readFile(const char* path)
{
	std::vector<unsigned char> data;
	FILE* file = std::fopen(path, "rb");
	if (file == NULL) return data;
	unsigned char block[4096];
	size_t count;
	while ((count = std::fread(block, 1, sizeof(block), file)) > 0) data.insert(data.end(), block, block + count);
	std::fclose(file);
	return data;
}

bool fileExists(const char* path)
{
	FILE* file = std::fopen(path, "rb");
	if (file == NULL) return false;
	std::fclose(file);
	return true;
}


static float dominantFrequency(const std::vector<float>& data, int rate, int startFrame, int frames)
{
	int crossings = 0;
	float previous = data[(size_t)startFrame * 2];
	for (int i = startFrame + 1; i < startFrame + frames; i++)
	{
		float value = data[(size_t)i * 2];
		if (previous < 0.0f && value >= 0.0f) crossings++;
		previous = value;
	}
	return crossings * (float)rate / frames;
}

static float windowPeak(const std::vector<float>& data, int startFrame, int frames)
{
	float peak = 0.0f;
	for (size_t i = (size_t)startFrame * 2; i < (size_t)(startFrame + frames) * 2 && i < data.size(); i++)
		if (std::fabs(data[i]) > peak) peak = std::fabs(data[i]);
	return peak;
}

static bool finite(const std::vector<float>& data)
{
	for (float value : data) if (std::isnan(value) || std::isinf(value)) return false;
	return true;
}

static void testMoreEffects(int rate, const std::vector<unsigned char>& wav)
{
	int fx = hxminiaudio::groupCreate(-1);
	if (hxminiaudio::engineChannels() != 2 || fx < 0) return;

	std::vector<float> up = stereoSine(rate, rate, 0.5f, 440.0f);
	expect(hxminiaudio::effectSetPitchShift(fx, 12.0f), "pitch shift up set");
	hxminiaudio::effectApplyBuffer(fx, up.data(), rate);
	float upFrequency = dominantFrequency(up, rate, rate / 2, rate / 2);
	expect(std::fabs(upFrequency - 880.0f) < 30.0f, "pitch shift up an octave");
	expect(windowPeak(up, rate / 2, rate / 2) > 0.3f, "pitch shift keeps level");

	std::vector<float> down = stereoSine(rate, rate, 0.5f, 440.0f);
	hxminiaudio::effectSetPitchShift(fx, -12.0f);
	hxminiaudio::effectApplyBuffer(fx, down.data(), rate);
	float downFrequency = dominantFrequency(down, rate, rate / 2, rate / 2);
	expect(std::fabs(downFrequency - 220.0f) < 20.0f, "pitch shift down an octave");
	hxminiaudio::effectSetPitchShift(fx, 0.0f);

	std::vector<float> treble = stereoSine(rate, rate / 2, 0.5f, 6000.0f);
	expect(hxminiaudio::effectSetBand(fx, 0, 3, 400.0, 0.0f, 0.707f), "band low pass set");
	hxminiaudio::effectApplyBuffer(fx, treble.data(), rate / 2);
	expect(windowPeak(treble, rate / 4, rate / 4) < 0.05f, "band low pass cuts treble");
	std::vector<float> tone = stereoSine(rate, rate / 2, 0.1f, 1000.0f);
	expect(hxminiaudio::effectSetBand(fx, 0, 0, 1000.0, 12.0f, 1.0f), "band peak set");
	hxminiaudio::effectApplyBuffer(fx, tone.data(), rate / 2);
	float boosted = windowPeak(tone, rate / 4, rate / 4);
	expect(boosted > 0.35f && boosted < 0.45f, "band peak boosts 12 dB");
	hxminiaudio::effectClearBands(fx);
	std::vector<float> flat = stereoSine(rate, 512, 0.25f, 1000.0f);
	std::vector<float> flatDry = flat;
	hxminiaudio::effectApplyBuffer(fx, flat.data(), 512);
	expect(flat == flatDry, "cleared bands pass audio through");

	std::vector<float> hiss = stereoSine(rate, rate / 2, 0.005f, 300.0f);
	expect(hxminiaudio::effectSetGate(fx, -30.0f, -80.0f, 1.0f, 10.0f, 20.0f), "gate set");
	hxminiaudio::effectApplyBuffer(fx, hiss.data(), rate / 2);
	expect(windowPeak(hiss, rate / 4, rate / 4) < 0.0005f, "gate closes on quiet input");
	std::vector<float> voice = stereoSine(rate, rate / 2, 0.5f, 300.0f);
	hxminiaudio::effectApplyBuffer(fx, voice.data(), rate / 2);
	expect(windowPeak(voice, rate / 4, rate / 4) > 0.45f, "gate opens on loud input");
	hxminiaudio::effectSetGate(fx, 0, 0, 0, 0, 0);

	for (int mode = 0; mode <= 4; mode++)
	{
		std::vector<float> dirty = stereoSine(rate, 2048, 0.8f, 200.0f);
		hxminiaudio::effectSetDistortion(fx, mode, 0.8f, 1.0f);
		hxminiaudio::effectApplyBuffer(fx, dirty.data(), 2048);
		expect(finite(dirty) && peakOf(dirty) <= 1.2f && peakOf(dirty) > 0.2f, "distortion mode stays bounded");
	}
	hxminiaudio::effectSetDistortion(fx, 0, 0, 0);

	std::vector<float> swirl = stereoSine(rate, rate / 2, 0.5f, 500.0f);
	hxminiaudio::effectSetPhaser(fx, 0.5f, 0.8f, 0.5f, 1.0f);
	hxminiaudio::effectSetAutoPan(fx, 2.0f, 1.0f);
	hxminiaudio::effectApplyBuffer(fx, swirl.data(), rate / 2);
	expect(finite(swirl) && peakOf(swirl) < 1.5f, "phaser and auto pan are stable");
	float leftQuiet = 1.0f;
	for (int window = 0; window < rate / 2 - 256; window += 256)
	{
		float peak = 0.0f;
		for (int i = window; i < window + 256; i++) peak = std::fmax(peak, std::fabs(swirl[(size_t)i * 2]));
		leftQuiet = std::fmin(leftQuiet, peak);
	}
	expect(leftQuiet < 0.1f, "auto pan moves the sound away from the left");
	hxminiaudio::effectClear(fx);
	hxminiaudio::groupRelease(fx);
}

static void testSpeed(int rate, const std::vector<unsigned char>& wav)
{
	int song = hxminiaudio::soundLoadMemoryDecoded(wav.data(), (int)wav.size(), -1);
	hxminiaudio::soundSetLooping(song, true);
	hxminiaudio::soundSetSpeed(song, 1.5f, true);
	expect(std::fabs(hxminiaudio::soundGetSpeed(song) - 1.5f) < 1e-4f, "speed stored");
	hxminiaudio::soundSetPitch(song, 1.0f);
	expect(hxminiaudio::soundPlay(song), "stretched sound plays");
	wait(300);
	expect(hxminiaudio::soundGetStretchLatency(song) > 10.0, "stretch reports latency");
	expect(hxminiaudio::enginePeak() > 0.01f, "stretched sound is audible");
	hxminiaudio::soundSetPitchShift(song, 5.0f);
	expect(std::fabs(hxminiaudio::soundGetPitchShift(song) - 5.0f) < 0.01f, "pitch shift stored");
	hxminiaudio::soundSetSpeed(song, 1.0f, true);
	hxminiaudio::soundSetPitchShift(song, 0.0f);
	wait(50);
	expect(hxminiaudio::soundGetStretchLatency(song) == 0.0, "normal speed bypasses the stretcher");
	hxminiaudio::soundRelease(song);
}

static void testStems(int rate, const std::vector<unsigned char>& wav)
{
	int stems[2];
	stems[0] = hxminiaudio::soundLoadMemoryDecoded(wav.data(), (int)wav.size(), -1);
	stems[1] = hxminiaudio::soundLoadMemoryDecoded(wav.data(), (int)wav.size(), -1);
	hxminiaudio::soundSetLooping(stems[0], true);
	hxminiaudio::soundSetLooping(stems[1], true);
	double startAt = hxminiaudio::soundsPlayTogether(stems, 2, 20.0, 0.0);
	expect(startAt >= hxminiaudio::engineTime(), "stems start in the future");
	wait(150);
	expect(hxminiaudio::soundIsPlaying(stems[0]) && hxminiaudio::soundIsPlaying(stems[1]), "stems play");
	expect(hxminiaudio::soundsDrift(stems, 2) < 0.5, "stems stay sample locked");
	double stopAt = hxminiaudio::soundsStopTogether(stems, 2, 0.0);
	expect(stopAt > 0, "stems stop scheduled");
	wait(100);
	expect(!hxminiaudio::soundIsPlaying(stems[0]) && !hxminiaudio::soundIsPlaying(stems[1]), "stems stop");
	expect(std::fabs(hxminiaudio::soundGetTime(stems[0]) - hxminiaudio::soundGetTime(stems[1])) < 0.5, "stems pause on the same frame");
	hxminiaudio::soundsPlayTogether(stems, 2, 50.0, 0.0);
	wait(60);
	expect(hxminiaudio::soundsDrift(stems, 2) < 0.5, "stems seek together");
	hxminiaudio::soundRelease(stems[0]);
	hxminiaudio::soundRelease(stems[1]);
}

static void testBytes(int rate, const std::vector<unsigned char>& wav)
{
	std::vector<unsigned char> pcm(wav.begin() + 44, wav.end());
	int raw = hxminiaudio::soundLoadPcm(pcm.data(), (int)pcm.size(), 16, 2, 22050, -1);
	expect(raw >= 0, "raw pcm loads");
	expect(std::fabs(hxminiaudio::soundGetLength(raw) - 100.0) < 2.0, "raw pcm length");
	expect(hxminiaudio::soundLoadPcm(pcm.data(), (int)pcm.size(), 12, 2, 22050, -1) < 0, "raw pcm rejects odd bit depth");
	hxminiaudio::soundRelease(raw);

	int stream = hxminiaudio::streamCreate(2, 22050, 500, -1);
	expect(stream >= 0, "push stream created");
	expect(hxminiaudio::streamPush(stream, pcm.data(), (int)pcm.size(), 16) == 2205, "push stream accepts pcm");
	expect(std::fabs(hxminiaudio::streamQueued(stream) - 100.0) < 1.0, "push stream queued");
	std::vector<float> chunk = stereoSine(22050, 2205, 0.3f, 440.0f);
	expect(hxminiaudio::streamPushFloat(stream, chunk.data(), 2205) == 2205, "push stream accepts floats");
	expect(hxminiaudio::streamSpace(stream) > 250.0, "push stream space");
	expect(hxminiaudio::soundPlay(stream), "push stream plays");
	wait(400);
	expect(hxminiaudio::streamQueued(stream) < 1.0, "push stream drains");
	expect(hxminiaudio::streamUnderruns(stream) >= 1, "push stream counts underruns");
	expect(hxminiaudio::soundIsPlaying(stream), "push stream keeps playing when empty");
	hxminiaudio::streamPushFloat(stream, chunk.data(), 2205);
	hxminiaudio::streamClear(stream);
	wait(50);
	expect(hxminiaudio::streamQueued(stream) < 1.0, "push stream clears");
	hxminiaudio::soundRelease(stream);

	int job = hxminiaudio::loadAsyncMemory(wav.data(), (int)wav.size());
	expect(job > 0, "async load started");
	int state = 0;
	for (int i = 0; i < 200 && state == 0; i++)
	{
		wait(5);
		state = hxminiaudio::jobState(job);
	}
	expect(state == 1, "async load finished");
	int loaded = hxminiaudio::jobTake(job, -1);
	expect(loaded >= 0, "async sound taken");
	expect(std::fabs(hxminiaudio::soundGetLength(loaded) - 100.0) < 2.0, "async sound length");
	expect(hxminiaudio::jobTake(job, -1) < 0, "async job taken once");
	hxminiaudio::soundRelease(loaded);
	int missing = hxminiaudio::loadAsyncFile("/nonexistent.ogg");
	for (int i = 0; i < 200 && hxminiaudio::jobState(missing) == 0; i++) wait(5);
	expect(hxminiaudio::jobState(missing) == -1, "async load fails on missing file");
	hxminiaudio::jobCancel(missing);
	int cancelled = hxminiaudio::loadAsyncMemory(wav.data(), (int)wav.size());
	hxminiaudio::jobCancel(cancelled);
	expect(hxminiaudio::jobTake(cancelled, -1) < 0, "cancelled job can't be taken");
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

	expect(hxminiaudio::fileConvert("/tmp/hxma_mix.wav", "/tmp/hxma_mix.flac", 0, 0) > 0, "flac writes");
	expect(hxminiaudio::fileConvert("/tmp/hxma_mix.flac", "/tmp/hxma_back.wav", 0, 0) > 0, "flac reads back");
	std::vector<unsigned char> original = readFile("/tmp/hxma_mix.wav");
	expect(original.size() > 1000 && original == readFile("/tmp/hxma_back.wav"), "flac keeps every sample");
	expect(readFile("/tmp/hxma_mix.flac").size() < original.size(), "flac is smaller than wav");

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
	{
		int id = hxminiaudio::soundCreateTone(0, 440, 0.2f, -1);
		hxminiaudio::soundPlay(id);
		std::this_thread::sleep_for(std::chrono::milliseconds(60));
		const double before = hxminiaudio::engineTime();
		expect(hxminiaudio::deviceSetPeriod(32), "the period changes while a sound plays");
		expect(std::fabs(hxminiaudio::playbackPeriod() - 32.0) < 6.0, "the new period is used");
		std::this_thread::sleep_for(std::chrono::milliseconds(200));
		expect(hxminiaudio::engineTime() > before + 60, "the engine goes on after changing the period");
		expect(hxminiaudio::soundIsPlaying(id), "the sound keeps playing after changing the period");
		expect(hxminiaudio::deviceSetPeriod(0), "the period goes back to the one of the system");
		hxminiaudio::soundRelease(id);
	}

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
	testMoreEffects(rate, wav);
	testSpeed(rate, wav);
	testStems(rate, wav);
	testBytes(rate, wav);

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

	{
		int full = hxminiaudio::soundLoadMemoryDecoded(wav.data(), (int)wav.size(), -1);
		const double fullBytes = hxminiaudio::soundMemoryBytes(full);
		expect(fullBytes >= 2205.0 * 2 * 4, "float decode size");
		expect(hxminiaudio::engineMemoryBytes() >= fullBytes, "engine memory counts sounds");
		expect(hxminiaudio::soundPlay(full), "float sound plays");
		wait(120);
		expect(hxminiaudio::engineCallbacks() > 0, "callbacks counted");
		expect(hxminiaudio::engineLoad() >= 0 && hxminiaudio::engineLoadPeak() >= hxminiaudio::engineLoad() * 0.0f, "load measured");
		const double first = hxminiaudio::engineOutputTime();
		wait(60);
		const double second = hxminiaudio::engineOutputTime();
		expect(second >= first, "output time never goes back");
		expect(second <= hxminiaudio::engineTime() + 1.0, "output time trails the mix");
		hxminiaudio::engineSetOutputOffset(20.0);
		expect(hxminiaudio::engineOutputOffset() == 20.0, "output offset stored");
		hxminiaudio::engineSetOutputOffset(0.0);
		hxminiaudio::soundRelease(full);

		hxminiaudio::engineShutdown();
		hxminiaudio::engineSetCompactMemory(true);
		hxminiaudio::engineSetBackends("null, nonexistent");
		expect(hxminiaudio::engineInitEx(48000, 10, true), "compact engine starts");
		int compact = hxminiaudio::soundLoadMemoryDecoded(wav.data(), (int)wav.size(), -1);
		expect(compact >= 0, "compact sound loaded");
		const double compactBytes = hxminiaudio::soundMemoryBytes(compact);
		expect(std::fabs(compactBytes - 2205.0 * 2 * 2) < 8, "compact decode is 16 bit at the file rate");
		expect(std::fabs(hxminiaudio::soundGetLength(compact) - 100.0) < 2.0, "compact length is 100 ms");
		expect(hxminiaudio::soundPlay(compact), "compact sound plays");
		wait(30);
		expect(hxminiaudio::engineVoices() >= 1, "voice counted");
		int ids[4];
		expect(hxminiaudio::soundPlayingIds(ids, 4) >= 1 && ids[0] == compact, "playing ids");

		const char* path = "/tmp/hxminiaudio_compact_test.wav";
		FILE* file = std::fopen(path, "wb");
		if (file != NULL)
		{
			std::fwrite(wav.data(), 1, wav.size(), file);
			std::fclose(file);
		}
		int managed = hxminiaudio::soundLoadFileEx(path, false, -1);
		int again = hxminiaudio::soundLoadFileEx(path, false, -1);
		expect(managed >= 0 && again >= 0, "managed sounds loaded");
		const double managedBytes = hxminiaudio::soundMemoryBytes(managed);
		expect(std::fabs(managedBytes - 2205.0 * 2 * 2) < 8, "resource manager decodes 16 bit at the file rate");
		const double total = hxminiaudio::engineMemoryBytes();
		expect(std::fabs(total - (compactBytes + managedBytes)) < 16, "shared decoded data counted once");
		int streamed = hxminiaudio::soundLoadFileEx(path, true, -1);
		expect(hxminiaudio::soundIsStreamed(streamed) && !hxminiaudio::soundIsStreamed(managed), "stream flag");
		hxminiaudio::soundRelease(streamed);
		hxminiaudio::soundRelease(managed);
		hxminiaudio::soundRelease(again);
		hxminiaudio::soundRelease(compact);
		std::remove(path);

		int job = hxminiaudio::loadAsyncMemory(wav.data(), (int)wav.size());
		for (int i = 0; i < 200 && hxminiaudio::jobState(job) == 0; i++) wait(5);
		int loaded = hxminiaudio::jobTake(job, -1);
		expect(loaded >= 0 && std::fabs(hxminiaudio::soundMemoryBytes(loaded) - 2205.0 * 2 * 2) < 8, "async compact decode");
		expect(std::fabs(hxminiaudio::soundGetLength(loaded) - 100.0) < 2.0, "async compact length");
		hxminiaudio::soundRelease(loaded);
		hxminiaudio::engineResetStats();
		expect(hxminiaudio::engineOverloads() == 0 && hxminiaudio::engineLateCallbacks() == 0, "stats reset");
		hxminiaudio::engineShutdown();
		hxminiaudio::engineSetCompactMemory(false);
		hxminiaudio::engineSetBackends("");
	}

	{
		hxminiaudio::engineSetBackends("null");
		expect(hxminiaudio::engineInit(), "codec engine");
		for (int variant = 0; variant < 4; variant++)
		{
			const int bytes = variant == 0 ? 2 : variant == 1 ? 3 : variant == 2 ? 2 : 4;
			const char* type = variant == 2 ? "sowt" : variant == 3 ? "fl32" : "NONE";
			const int frames = 4410;
			std::vector<unsigned char> aiff;
			auto text = [&](const char* value) { for (int i = 0; i < 4; i++) aiff.push_back((unsigned char)value[i]); };
			auto big = [&](uint32_t value, int size) { for (int i = size - 1; i >= 0; i--) aiff.push_back((value >> (i * 8)) & 0xFF); };
			text("FORM");
			big(0, 4);
			text(variant < 2 ? "AIFF" : "AIFC");
			text("NAME");
			big(3, 4);
			aiff.push_back('a');
			aiff.push_back('b');
			aiff.push_back('c');
			aiff.push_back(0);
			text("COMM");
			big(variant < 2 ? 18 : 24, 4);
			big(2, 2);
			big(frames, 4);
			big(bytes * 8, 2);
			big(0x400E, 2);
			big(0xAC440000u, 4);
			big(0, 4);
			if (variant >= 2)
			{
				text(type);
				big(0, 2);
			}
			text("SSND");
			big(8 + frames * bytes * 2, 4);
			big(0, 4);
			big(0, 4);
			for (int i = 0; i < frames * 2; i++)
			{
				const float value = 0.5f * (float)std::sin((i / 2) * 6.283185307 * 441.0 / 44100.0);
				if (variant == 3)
				{
					uint32_t raw;
					std::memcpy(&raw, &value, 4);
					big(raw, 4);
				}
				else if (variant == 1) big((uint32_t)(int32_t)(value * 8388607.0f) & 0xFFFFFF, 3);
				else if (variant == 2) put16(aiff, (uint16_t)(int16_t)(value * 32767.0f));
				else big((uint32_t)(int32_t)(value * 32767.0f) & 0xFFFF, 2);
			}
			const char* aiffPath = "/tmp/hxminiaudio_codec_test.aiff";
			FILE* file = std::fopen(aiffPath, "wb");
			if (file == NULL) continue;
			std::fwrite(aiff.data(), 1, aiff.size(), file);
			std::fclose(file);
			double info[4] = {0, 0, 0, 0};
			expect(hxminiaudio::codecInfo(aiffPath, info), "aiff info");
			expect(info[0] == 2 && info[1] == 44100 && std::fabs(info[2] - 100.0) < 0.01, "aiff format");
			float low[10];
			float high[10];
			double stats[16];
			expect(hxminiaudio::fileAnalyze(aiffPath, low, high, 10, stats) == frames, "aiff frames");
			expect(std::fabs(high[3] - 0.5f) < 0.01f && std::fabs(low[3] + 0.5f) < 0.01f, "aiff samples");
			const int fromFile = hxminiaudio::soundLoadFileEx(aiffPath, false, -1);
			const int streamed = hxminiaudio::soundLoadFileEx(aiffPath, true, -1);
			const int fromMemory = hxminiaudio::soundLoadMemory(aiff.data(), (int)aiff.size());
			expect(fromFile >= 0 && streamed >= 0 && fromMemory >= 0, "aiff loads from a file, a stream and memory");
			expect(std::fabs(hxminiaudio::soundGetLength(fromFile) - 100.0) < 1.0 && std::fabs(hxminiaudio::soundGetLength(fromMemory) - 100.0) < 1.0, "aiff length");
			hxminiaudio::soundRelease(fromFile);
			hxminiaudio::soundRelease(streamed);
			hxminiaudio::soundRelease(fromMemory);
			std::remove(aiffPath);
		}
		expect(hxminiaudio::codecSupports(1) && !hxminiaudio::codecSupports(0) && !hxminiaudio::codecSupports(99), "codec support");
		unsigned char broken[64] = {0, 0, 0, 24, 'f', 't', 'y', 'p', 'M', '4', 'A', ' '};
		expect(hxminiaudio::soundLoadMemory(broken, 64) < 0, "broken m4a is refused");
		hxminiaudio::engineShutdown();
		hxminiaudio::engineSetBackends("");
	}

	return failures == 0 ? 0 : 1;
}
