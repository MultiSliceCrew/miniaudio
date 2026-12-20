#include "hxminiaudio.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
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

static void put(std::vector<unsigned char>& out, uint32_t value, int bytes)
{
	for (int i = 0; i < bytes; i++) out.push_back((value >> (i * 8)) & 0xFF);
}

static void writeWav(const char* path, const std::vector<float>& left, const std::vector<float>& right, int rate)
{
	std::vector<unsigned char> wav;
	uint32_t frames = (uint32_t)left.size();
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
	for (uint32_t i = 0; i < frames; i++)
	{
		put(wav, (uint16_t)(int16_t)std::lround(left[i] * 32767.0f), 2);
		put(wav, (uint16_t)(int16_t)std::lround(right[i] * 32767.0f), 2);
	}
	FILE* file = std::fopen(path, "wb");
	std::fwrite(wav.data(), 1, wav.size(), file);
	std::fclose(file);
}

static std::vector<float> readLeft(const char* path)
{
	std::vector<float> out;
	FILE* file = std::fopen(path, "rb");
	if (file == NULL) return out;
	std::vector<unsigned char> data;
	unsigned char buffer[65536];
	size_t read;
	while ((read = std::fread(buffer, 1, sizeof(buffer), file)) > 0) data.insert(data.end(), buffer, buffer + read);
	std::fclose(file);
	size_t position = 12;
	while (position + 8 <= data.size())
	{
		uint32_t size = data[position + 4] | (data[position + 5] << 8) | (data[position + 6] << 16) | ((uint32_t)data[position + 7] << 24);
		if (std::memcmp(&data[position], "data", 4) == 0)
		{
			for (size_t i = position + 8; i + 3 < position + 8 + size && i + 3 < data.size(); i += 4)
				out.push_back((int16_t)(data[i] | (data[i + 1] << 8)) / 32768.0f);
			break;
		}
		position += 8 + size + (size & 1);
	}
	return out;
}

static double render(const char* input, const char* output, int group, double milliseconds)
{
	const char* paths[1] = {input};
	double offsets[1] = {0};
	float volumes[1] = {1};
	float pans[1] = {0};
	return hxminiaudio::renderMix(output, 1, paths, offsets, volumes, pans, hxminiaudio::engineSampleRate(), 2, milliseconds, 0, group);
}

int main()
{
	expect(hxminiaudio::engineInitEx(48000, 10, true), "engine");
	const int rate = hxminiaudio::engineSampleRate();
	expect(rate == 48000, "rate");

	{
		int group = hxminiaudio::groupCreate(-1);
		std::vector<float> irL(4000, 0.0f), irR(4000, 0.0f);
		irL[1000] = 1.0f;
		irL[3000] = 0.5f;
		irR[1000] = 1.0f;
		irR[3000] = 0.5f;
		writeWav("/tmp/fx_ir.wav", irL, irR, rate);
		FILE* file = std::fopen("/tmp/fx_ir.wav", "rb");
		std::vector<unsigned char> bytes;
		unsigned char buffer[4096];
		size_t read;
		while ((read = std::fread(buffer, 1, sizeof(buffer), file)) > 0) bytes.insert(bytes.end(), buffer, buffer + read);
		std::fclose(file);
		expect(hxminiaudio::effectSetConvolution(group, bytes.data(), (int)bytes.size(), 1.0f, 0.0f, 2.0), "convolution loads");
		expect(std::fabs(hxminiaudio::effectConvolutionLength(group) - 4096.0 * 1000.0 / rate) < 1.0, "convolution length");
		std::vector<float> impulseL(12000, 0.0f), impulseR(12000, 0.0f);
		impulseL[0] = 0.9f;
		impulseR[0] = 0.9f;
		writeWav("/tmp/fx_impulse.wav", impulseL, impulseR, rate);
		expect(render("/tmp/fx_impulse.wav", "/tmp/fx_conv.wav", group, 250) > 0, "convolution render");
		std::vector<float> out = readLeft("/tmp/fx_conv.wav");
		const float scale = 0.9f / std::sqrt(1.25f);
		const int latency = 256;
		expect(out.size() > 4000, "rendered frames");
		if (out.size() > 4000)
		{
			expect(std::fabs(out[1000 + latency] - scale) < 0.01f, "first echo");
			expect(std::fabs(out[3000 + latency] - scale * 0.5f) < 0.01f, "second echo");
			float stray = 0.0f;
			for (size_t i = 0; i < out.size(); i++)
				if (i != 1000 + latency && i != 3000 + latency) stray = std::fmax(stray, std::fabs(out[i]));
			expect(stray < 0.002f, "nothing else");
		}
		expect(hxminiaudio::effectSetConvolutionRoom(group, 1.5, 0.6f, 0.3f, 1.0f, 7), "generated room");
		expect(render("/tmp/fx_impulse.wav", "/tmp/fx_room.wav", group, 250) > 0, "room render");
		std::vector<float> room = readLeft("/tmp/fx_room.wav");
		float tail = 0.0f;
		for (size_t i = 2000; i < room.size(); i++) tail = std::fmax(tail, std::fabs(room[i]));
		expect(room.size() > 2000 && std::fabs(room[0] - 0.9f) < 0.01f && tail > 0.001f && tail < 0.5f, "room keeps dry and adds a tail");
		expect(hxminiaudio::effectSetConvolution(group, NULL, 0, 0.0f, 1.0f, 0), "convolution off");
		hxminiaudio::groupRelease(group);
	}

	{
		std::vector<float> l(48000), r(48000);
		for (int i = 0; i < 48000; i++) l[i] = r[i] = 0.5f * std::sin(2.0 * M_PI * 1000.0 * i / rate);
		writeWav("/tmp/fx_sine.wav", l, r, rate);
		int group = hxminiaudio::groupCreate(-1);
		expect(std::fabs(hxminiaudio::graphicFrequency(5) - 1000.0) < 0.01, "graphic band frequency");
		expect(hxminiaudio::effectSetGraphicBand(group, 5, -24.0f), "graphic band");
		render("/tmp/fx_sine.wav", "/tmp/fx_eq.wav", group, 1000);
		std::vector<float> eq = readLeft("/tmp/fx_eq.wav");
		float peak = 0.0f;
		for (size_t i = 24000; i < eq.size(); i++) peak = std::fmax(peak, std::fabs(eq[i]));
		expect(peak > 0.02f && peak < 0.06f, "graphic eq cuts 1 kHz");
		expect(hxminiaudio::effectSetGraphicBand(group, 5, 0.0f) && hxminiaudio::effectSetGraphicBand(group, 0, 12.0f), "graphic low band");
		render("/tmp/fx_sine.wav", "/tmp/fx_eq2.wav", group, 1000);
		std::vector<float> eq2 = readLeft("/tmp/fx_eq2.wav");
		float peak2 = 0.0f;
		for (size_t i = 24000; i < eq2.size(); i++) peak2 = std::fmax(peak2, std::fabs(eq2[i]));
		expect(std::fabs(peak2 - 0.5f) < 0.03f, "low band leaves 1 kHz alone");
		hxminiaudio::groupRelease(group);
	}

	{
		std::vector<float> l(48000), r(48000);
		for (int i = 0; i < 48000; i++)
		{
			float amplitude = i < 24000 ? 0.2f : 0.95f;
			l[i] = r[i] = amplitude * std::sin(2.0 * M_PI * 220.0 * i / rate);
		}
		writeWav("/tmp/fx_loud.wav", l, r, rate);
		int group = hxminiaudio::groupCreate(-1);
		expect(hxminiaudio::effectSetLookaheadLimiter(group, -6.0f, 5.0f, 100.0f), "lookahead limiter");
		expect(std::fabs(hxminiaudio::effectLookaheadLatency(group) - 5.0) < 0.1, "lookahead latency");
		render("/tmp/fx_loud.wav", "/tmp/fx_limit.wav", group, 1000);
		std::vector<float> limited = readLeft("/tmp/fx_limit.wav");
		float peak = 0.0f, quiet = 0.0f, loud = 0.0f;
		for (size_t i = 0; i < limited.size(); i++) peak = std::fmax(peak, std::fabs(limited[i]));
		for (size_t i = 6000; i < 23000 && i < limited.size(); i++) quiet = std::fmax(quiet, std::fabs(limited[i]));
		for (size_t i = 40000; i < limited.size(); i++) loud = std::fmax(loud, std::fabs(limited[i]));
		expect(peak <= 0.502f, "never above the ceiling");
		expect(std::fabs(quiet - 0.2f) < 0.01f, "quiet part untouched");
		expect(loud > 0.45f, "loud part held near the ceiling");
		expect(hxminiaudio::effectSetLookaheadLimiter(group, 0, 0, 0), "limiter off");
		hxminiaudio::groupRelease(group);
	}

	hxminiaudio::engineShutdown();
	std::printf(failures == 0 ? "ok\n" : "failed\n");
	return failures == 0 ? 0 : 1;
}
