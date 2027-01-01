#pragma once

namespace hxminiaudio
{
	const char* version();
	const char* backendName();
	const char* deviceName();

	bool engineInit();
	bool engineInitEx(int sampleRate, int periodMilliseconds, bool lowLatency);
	void engineShutdown();
	bool engineReady();
	bool engineSuspend();
	bool engineResume();
	bool engineSuspended();
	void engineUpdate();
	void setMasterVolume(float volume);
	float getMasterVolume();
	int engineSampleRate();
	int engineChannels();
	double engineTime();
	float engineLatency();
	float enginePeak();

	int groupCreate(int parent);
	void groupRelease(int id);
	void groupSetVolume(int id, float volume);
	float groupGetVolume(int id);
	void groupSetPitch(int id, float pitch);
	void groupSetPan(int id, float pan);
	bool groupStart(int id);
	bool groupStop(int id);

	int soundLoadFile(const char* path, bool stream);
	int soundLoadFileEx(const char* path, bool stream, int group);
	int soundLoadMemory(const unsigned char* data, int size);
	int soundLoadMemoryEx(const unsigned char* data, int size, int group);
	int soundClone(int id, int group);
	void soundRelease(int id);
	int soundCount();
	bool soundPlay(int id);
	bool soundPlayDelayed(int id, double delayMilliseconds);
	bool soundStop(int id);
	bool soundStopFade(int id, double milliseconds);
	bool soundIsPlaying(int id);
	void soundFade(int id, float from, float to, double milliseconds);
	void soundSetVolume(int id, float volume);
	float soundGetVolume(int id);
	void soundSetPan(int id, float pan);
	void soundSetPitch(int id, float pitch);
	float soundGetPan(int id);
	float soundGetPitch(int id);
	bool soundSetLoopPoints(int id, double startMilliseconds, double endMilliseconds);
	void soundSetLooping(int id, bool looping);
	bool soundIsLooping(int id);
	bool soundAtEnd(int id);
	void soundSeek(int id, double milliseconds);
	double soundGetTime(int id);
	double soundGetLength(int id);
	float soundGetPeak(int id);
	float soundGetRms(int id);
	int soundSampleRate(int id);
	int soundChannels(int id);

	int soundLoadMemoryDecoded(const unsigned char* data, int size, int group);
	int soundPlayOneShot(int id, float volume, float pitch, float pan, int group);
	void soundSetMaxVoices(int id, int voices);
	int soundVoices(int id);
	void soundStopVoices(int id);

	bool effectSetLowPass(int groupId, double cutoff, int order);
	bool effectSetHighPass(int groupId, double cutoff, int order);
	bool effectSetEcho(int groupId, double delayMilliseconds, float feedback, float wet);
	void effectSetGain(int groupId, float gain);
	void effectClear(int groupId);

	int deviceCount();
	const char* deviceNameAt(int index);
	bool deviceIsDefault(int index);

	int deviceSelected();
	int deviceChangeCount();
	bool deviceSelect(int index);
	bool deviceSetPeriod(int milliseconds);

	int engineSpectrum(float* out, int bands, float minFrequency, float maxFrequency);
	int engineWaveform(float* out, int count);

	bool recordStart(const char* path);
	double recordStop();
	bool recordActive();
	double recordTime();
	double recordDropped();

	int soundCreateTone(int type, double frequency, float amplitude, int group);
	int soundCreateNoise(int type, float amplitude, int group);
	void soundSetToneFrequency(int id, double frequency);
	void soundSetToneAmplitude(int id, float amplitude);
	bool soundPlayAt(int id, double engineMilliseconds);
	void soundStopAt(int id, double engineMilliseconds, double fadeMilliseconds);

	bool effectSetEqualizer(int groupId, float lowDb, float midDb, float highDb, double lowHz, double midHz, double highHz);
	bool effectSetReverb(int groupId, float roomSize, float damping, float wet);
	void effectSetDrive(int groupId, float amount);
	void effectSetBitcrush(int groupId, int bits, int downsample);

	void soundSetSpatial(int id, bool enabled);
	bool soundIsSpatial(int id);
	void soundSetPosition(int id, float x, float y, float z);
	void soundSetVelocity(int id, float x, float y, float z);
	void soundSetDistance(int id, int model, float minDistance, float maxDistance, float rolloff);
	void soundSetRelative(int id, bool relative);
	void soundSetDoppler(int id, float factor);
	void listenerSetPosition(float x, float y, float z);
	void listenerSetDirection(float x, float y, float z);
	void listenerSetVelocity(float x, float y, float z);
	void listenerSetWorldUp(float x, float y, float z);

	int captureDeviceCount();
	const char* captureDeviceNameAt(int index);
	bool captureDeviceIsDefault(int index);
	bool captureStart(const char* path, int deviceIndex, int sampleRate, int channels);
	double captureStop();
	bool captureActive();
	float captureLevel();
	double wallTime();
	double engineWallAt(double engineMilliseconds);
	bool probeArm(float threshold);
	void probeDisarm();
	double probeResult();
	double capturePeriod();
	double playbackPeriod();
	double captureTime();

	float bufferPeak(const unsigned char* data, int byteLength, int bitsPerSample, int channels, int startFrame, int frameCount, int channel);
	int bufferAnalyze(const unsigned char* data, int byteLength, int bitsPerSample, int channels, int sampleRate, float* outMin, float* outMax, int points, double* stats);
	int fileAnalyze(const char* path, float* outMin, float* outMax, int points, double* stats);
	int memoryAnalyze(const unsigned char* data, int size, float* outMin, float* outMax, int points, double* stats);

	bool effectSetCompressor(int groupId, float thresholdDb, float ratio, float attackMilliseconds, float releaseMilliseconds, float makeupDb, float kneeDb);
	bool effectSetLimiter(int groupId, float ceilingDb, float releaseMilliseconds);
	float effectGetReduction(int groupId);
	bool effectSetChorus(int groupId, float rateHz, float depthMilliseconds, float delayMilliseconds, float feedback, float mix);
	void effectSetTremolo(int groupId, float rateHz, float depth);
	void effectSetWidth(int groupId, float width);
	void effectSetCenterCut(int groupId, float amount, double lowHz, double highHz);
	bool effectApplyBuffer(int groupId, float* data, int frames);
	bool effectSetBand(int groupId, int index, int type, double frequency, float gainDb, float q);
	void effectClearBands(int groupId);
	bool effectSetGate(int groupId, float thresholdDb, float rangeDb, float attackMilliseconds, float holdMilliseconds, float releaseMilliseconds);
	void effectSetDistortion(int groupId, int mode, float amount, float mix);
	bool effectSetPitchShift(int groupId, float semitones);
	void effectSetAutoPan(int groupId, float rateHz, float depth);
	void effectSetPhaser(int groupId, float rateHz, float depth, float feedback, float mix);

	double renderMix(const char* outPath, int count, const char** paths, const double* offsetsMilliseconds, const float* volumes, const float* pans, int sampleRate, int channels, double lengthMilliseconds, float normalizeDb, int effectsGroup);
	double renderMixList(const char* outPath, const char* joinedPaths, const double* offsetsMilliseconds, const double* volumes, const double* pans, int count, int sampleRate, int channels, double lengthMilliseconds, double normalizeDb, int effectsGroup);
	double fileConvert(const char* inPath, const char* outPath, int sampleRate, int channels);
	double fileReverse(const char* inPath, const char* outPath);
	double fileTrim(const char* inPath, const char* outPath, double startMilliseconds, double endMilliseconds, double fadeInMilliseconds, double fadeOutMilliseconds);

	void soundSetSpeed(int id, float speed, bool keepPitch);
	float soundGetSpeed(int id);
	void soundSetPitchShift(int id, float semitones);
	float soundGetPitchShift(int id);
	double soundGetStretchLatency(int id);
	double soundsPlayTogether(const int* ids, int count, double fromMilliseconds, double delayMilliseconds);
	double soundsStopTogether(const int* ids, int count, double delayMilliseconds);
	double soundsDrift(const int* ids, int count);

	int soundLoadPcm(const unsigned char* data, int byteLength, int bitsPerSample, int channels, int sampleRate, int group);
	int streamCreate(int channels, int sampleRate, double bufferMilliseconds, int group);
	int streamPush(int id, const unsigned char* data, int byteLength, int bitsPerSample);
	int streamPushFloat(int id, const float* data, int frames);
	double streamQueued(int id);
	double streamSpace(int id);
	int streamUnderruns(int id);
	void streamClear(int id);
	int loadAsyncMemory(const unsigned char* data, int size);
	int loadAsyncFile(const char* path);
	int jobState(int id);
	int jobTake(int id, int group);
	void jobCancel(int id);

	void engineSetCompactMemory(bool enabled);
	bool engineCompactMemory();
	void engineSetBackends(const char* names);
	void engineSetBestResampling(bool enabled);
	void engineSetSmooth(bool enabled);
	void engineSetExclusive(bool enabled);
	bool engineExclusive();
	void engineSetOutputOffset(double milliseconds);
	double engineOutputOffset();
	double engineOutputTime();
	float engineLoad();
	float engineLoadPeak();
	double engineLongestCallback();
	int engineCallbacks();
	int engineOverloads();
	int engineLateCallbacks();
	void engineResetStats();
	int engineVoices();
	double engineMemoryBytes();
	double soundMemoryBytes(int id);
	bool soundIsStreamed(int id);
	int soundPlayingIds(int* out, int capacity);

	bool effectSetGraphicBand(int groupId, int index, float gainDb);
	double graphicFrequency(int index);
	bool effectSetLookaheadLimiter(int groupId, float ceilingDb, float lookaheadMilliseconds, float releaseMilliseconds);
	double effectLookaheadLatency(int groupId);
	bool effectSetVirtualBass(int groupId, float amount, double cutoffHz, bool cut);
	bool effectSetCrossfeed(int groupId, float amount, double cutoffHz);
	bool effectSetOrbit(int groupId, float amount, double degrees, double degreesPerSecond);
	double effectOrbitAngle(int groupId);
	bool effectSetConvolution(int groupId, const unsigned char* data, int size, float wet, float dry, double maxSeconds);
	bool effectSetConvolutionRoom(int groupId, double seconds, float damping, float wet, float dry, int seed);
	bool effectSetConvolutionMix(int groupId, float wet, float dry);
	double effectConvolutionLength(int groupId);

	int musicLoudness(const char* path, double* out);
	double musicNormalize(const char* inPath, const char* outPath, double targetLufs, double truePeakDb);
	int musicSilence(const char* path, float thresholdDb, double* out);
	int musicKey(const char* path, double* out);
	int musicTempo(const char* path, double minBpm, double maxBpm, double* out);

	bool engineInterrupted();
	int engineInterruptions();
	void engineSetRouteLatency(double milliseconds);
	double engineRouteLatency();
	int platformRoute(char* name, int capacity);
	double platformOutputLatency();
	double platformVolume();
	bool platformRespectSilentSwitch(bool respect);

	bool engineHintActive();
	const char* codecName();
	void codecSetEnabled(bool enabled);
	bool codecEnabled();
	bool codecSupports(int kind);
	bool codecInfo(const char* path, double* out);

	int chainCreate(int sampleRate, int channels);
	void chainRelease(int id);
	bool chainExists(int id);
	bool chainProcess(int id, float* data, int frames);
	void chainSetMix(int id, float mix, double milliseconds);
	float chainGetMix(int id);
	void chainSetLevel(int id, bool on);
	float chainLevelGain(int id);
	bool toneAnalyze(const unsigned char* data, int size, int bits, bool isFloat, int channels, int sampleRate, double* out);
}
