#if defined(__ANDROID__) || defined(HXMINIAUDIO_FAKE_MEDIANDK)
#define HXMINIAUDIO_MEDIACODEC
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/types.h>
#include <unistd.h>
#elif defined(__APPLE__)
#define HXMINIAUDIO_AUDIOTOOLBOX
#include <AudioToolbox/AudioToolbox.h>
#elif defined(_WIN32) && defined(_WIN32_WINNT) && _WIN32_WINNT >= 0x0601
#define HXMINIAUDIO_MEDIAFOUNDATION
#include <initguid.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#endif

namespace
{
	enum CodecKind
	{
		CODEC_NONE = 0,
		CODEC_AIFF = 1,
		CODEC_AAC = 2,
		CODEC_MP4 = 3,
		CODEC_OPUS = 4,
		CODEC_CAF = 5,
		CODEC_WMA = 6,
		CODEC_AMR = 7,
		CODEC_AC3 = 8,
		CODEC_MATROSKA = 9
	};

	std::atomic<bool> codecsActive(true);

	bool codecTag(const unsigned char* data, size_t size, size_t offset, const char* text)
	{
		const size_t length = strlen(text);
		return offset + length <= size && memcmp(data + offset, text, length) == 0;
	}

	CodecKind codecSniff(const unsigned char* data, size_t size)
	{
		if (size < 12) return CODEC_NONE;
		if (codecTag(data, size, 0, "FORM") && (codecTag(data, size, 8, "AIFF") || codecTag(data, size, 8, "AIFC"))) return CODEC_AIFF;
		if (codecTag(data, size, 4, "ftyp")) return CODEC_MP4;
		if (codecTag(data, size, 0, "caff")) return CODEC_CAF;
		if (codecTag(data, size, 0, "#!AMR")) return CODEC_AMR;
		if (codecTag(data, size, 0, "OggS"))
		{
			for (size_t i = 0; i + 8 <= size && i < 256; i++)
				if (codecTag(data, size, i, "OpusHead")) return CODEC_OPUS;
			return CODEC_NONE;
		}
		if (data[0] == 0x1A && data[1] == 0x45 && data[2] == 0xDF && data[3] == 0xA3) return CODEC_MATROSKA;
		if (data[0] == 0x30 && data[1] == 0x26 && data[2] == 0xB2 && data[3] == 0x75) return CODEC_WMA;
		if (data[0] == 0x0B && data[1] == 0x77) return CODEC_AC3;
		if (data[0] == 0xFF && (data[1] & 0xF6) == 0xF0) return CODEC_AAC;
		return CODEC_NONE;
	}

	class Codec
	{
	public:
		ma_format format;
		ma_uint32 channels;
		ma_uint32 rate;
		ma_uint64 length;

		Codec() : format(ma_format_f32), channels(0), rate(0), length(0) {}
		virtual ~Codec() {}
		virtual size_t read(void* out, size_t frames) = 0;
		virtual bool seek(ma_uint64 frame) = 0;
	};

	ma_uint32 readBig32(const unsigned char* data)
	{
		return ((ma_uint32)data[0] << 24) | ((ma_uint32)data[1] << 16) | ((ma_uint32)data[2] << 8) | data[3];
	}

	class AiffCodec : public Codec
	{
		ma_read_proc onRead;
		ma_seek_proc onSeek;
		void* user;
		ma_int64 dataStart;
		ma_uint64 cursor;
		int bytesPerSample;
		bool bigEndian;
		bool floating;
		bool unsignedBytes;
		std::vector<unsigned char> scratch;

		bool readExact(void* out, size_t bytes)
		{
			size_t got = 0;
			return onRead(user, out, bytes, &got) == MA_SUCCESS && got == bytes;
		}

	public:
		AiffCodec(ma_read_proc read, ma_seek_proc seek, void* data)
			: onRead(read), onSeek(seek), user(data), dataStart(0), cursor(0), bytesPerSample(0), bigEndian(true), floating(false), unsignedBytes(false) {}

		bool open()
		{
			unsigned char head[12];
			if (onSeek(user, 0, ma_seek_origin_start) != MA_SUCCESS || !readExact(head, 12)) return false;
			ma_int64 position = 12;
			ma_int64 dataBytes = 0;
			bool described = false;
			for (;;)
			{
				unsigned char chunk[8];
				if (!readExact(chunk, 8)) break;
				const ma_uint32 size = readBig32(chunk + 4);
				position += 8;
				if (memcmp(chunk, "COMM", 4) == 0)
				{
					unsigned char body[22];
					const size_t wanted = size < 22 ? size : 22;
					if (wanted < 18 || !readExact(body, wanted)) return false;
					channels = ((ma_uint32)body[0] << 8) | body[1];
					length = readBig32(body + 2);
					const int bits = (body[6] << 8) | body[7];
					const int exponent = (((body[8] & 0x7F) << 8) | body[9]) - 16383 - 31;
					rate = (ma_uint32)(ldexp((double)readBig32(body + 10), exponent) + 0.5);
					bytesPerSample = (bits + 7) / 8;
					if (wanted == 22 && !describeCompression(body + 18)) return false;
					described = channels > 0 && channels <= MA_MAX_CHANNELS && rate > 0 && bytesPerSample > 0 && bytesPerSample <= 8;
				}
				else if (memcmp(chunk, "SSND", 4) == 0)
				{
					unsigned char body[8];
					if (size < 8 || !readExact(body, 8)) return false;
					dataStart = position + 8 + readBig32(body);
					dataBytes = (ma_int64)size - 8 - readBig32(body);
				}
				if (described && dataStart > 0) break;
				position += size + (size & 1);
				if (onSeek(user, position, ma_seek_origin_start) != MA_SUCCESS) break;
			}
			if (!described || dataStart <= 0 || dataBytes <= 0) return false;
			const ma_uint64 available = (ma_uint64)dataBytes / ((ma_uint64)bytesPerSample * channels);
			if (length == 0 || length > available) length = available;
			format = floating ? ma_format_f32 : bytesPerSample <= 2 ? ma_format_s16 : bytesPerSample == 3 ? ma_format_s24 : ma_format_s32;
			return seek(0);
		}

		bool describeCompression(const unsigned char* type)
		{
			if (memcmp(type, "NONE", 4) == 0 || memcmp(type, "twos", 4) == 0) return true;
			if (memcmp(type, "in24", 4) == 0 || memcmp(type, "in32", 4) == 0)
			{
				bytesPerSample = type[2] == '2' ? 3 : 4;
				return true;
			}
			if (memcmp(type, "sowt", 4) == 0)
			{
				bigEndian = false;
				return true;
			}
			if (memcmp(type, "raw ", 4) == 0)
			{
				unsignedBytes = true;
				return bytesPerSample == 1;
			}
			if (memcmp(type, "fl32", 4) == 0 || memcmp(type, "FL32", 4) == 0 || memcmp(type, "fl64", 4) == 0 || memcmp(type, "FL64", 4) == 0)
			{
				floating = true;
				bytesPerSample = type[2] == '6' ? 8 : 4;
				return true;
			}
			return false;
		}

		size_t read(void* out, size_t frames) override
		{
			if (cursor >= length) return 0;
			if (frames > length - cursor) frames = (size_t)(length - cursor);
			const size_t frameBytes = (size_t)bytesPerSample * channels;
			const size_t outBytes = ma_get_bytes_per_sample(format);
			unsigned char* target = (unsigned char*)out;
			size_t done = 0;
			while (done < frames)
			{
				const size_t part = (std::min)(frames - done, (size_t)4096);
				scratch.resize(part * frameBytes);
				size_t got = 0;
				onRead(user, scratch.data(), scratch.size(), &got);
				const size_t whole = got / frameBytes;
				convert(scratch.data(), target + done * outBytes * channels, whole * channels);
				done += whole;
				if (whole < part) break;
			}
			cursor += done;
			return done;
		}

		void convert(const unsigned char* in, unsigned char* out, size_t samples)
		{
			const int size = bytesPerSample;
			for (size_t i = 0; i < samples; i++, in += size)
			{
				if (size == 1)
				{
					const ma_int16 value = (ma_int16)((unsignedBytes ? (int)in[0] - 128 : (int)(signed char)in[0]) * 256);
					memcpy(out + i * 2, &value, 2);
					continue;
				}
				unsigned char ordered[8];
				for (int b = 0; b < size; b++) ordered[b] = bigEndian ? in[size - 1 - b] : in[b];
				if (size == 8)
				{
					double wide;
					memcpy(&wide, ordered, 8);
					const float value = (float)wide;
					memcpy(out + i * 4, &value, 4);
				}
				else
					memcpy(out + i * size, ordered, size);
			}
		}

		bool seek(ma_uint64 frame) override
		{
			if (frame > length) frame = length;
			if (onSeek(user, dataStart + (ma_int64)(frame * bytesPerSample * channels), ma_seek_origin_start) != MA_SUCCESS) return false;
			cursor = frame;
			return true;
		}
	};

	class BlockCodec : public Codec
	{
	protected:
		std::vector<float> block;
		size_t blockCursor;
		ma_int64 skip;
		ma_uint64 cursor;
		ma_int64 target;
		bool synced;
		bool finished;

		virtual bool nextBlock(ma_int64* startFrame) = 0;

		bool fill()
		{
			while (!finished)
			{
				ma_int64 start = target;
				block.clear();
				blockCursor = 0;
				if (!nextBlock(&start))
				{
					finished = true;
					return false;
				}
				if (channels == 0) return false;
				const ma_int64 frames = (ma_int64)(block.size() / channels);
				if (!synced)
				{
					synced = true;
					skip = target > start ? target - start : 0;
				}
				const ma_int64 dropped = (std::min)(skip, frames);
				skip -= dropped;
				blockCursor = (size_t)dropped * channels;
				if (dropped < frames) return true;
			}
			return false;
		}

		void restart(ma_uint64 frame)
		{
			block.clear();
			blockCursor = 0;
			skip = 0;
			cursor = frame;
			target = (ma_int64)frame;
			synced = false;
			finished = false;
		}

	public:
		BlockCodec() : blockCursor(0), skip(0), cursor(0), target(0), synced(false), finished(false) {}

		size_t read(void* out, size_t frames) override
		{
			float* samples = (float*)out;
			size_t done = 0;
			if (length > 0 && cursor >= length) return 0;
			if (length > 0 && frames > length - cursor) frames = (size_t)(length - cursor);
			while (done < frames)
			{
				if (blockCursor >= block.size() && !fill()) break;
				const size_t ready = (block.size() - blockCursor) / channels;
				const size_t part = (std::min)(ready, frames - done);
				memcpy(samples + done * channels, block.data() + blockCursor, part * channels * sizeof(float));
				blockCursor += part * channels;
				done += part;
			}
			cursor += done;
			return done;
		}
	};

#if defined(HXMINIAUDIO_MEDIACODEC)
	struct AMediaExtractor;
	struct AMediaFormat;
	struct AMediaCodec;
	struct AMediaDataSource;

	struct MediaBufferInfo
	{
		int32_t offset;
		int32_t size;
		int64_t presentationTimeUs;
		uint32_t flags;
	};

	typedef ssize_t (*MediaReadAt)(void*, off64_t, void*, size_t);
	typedef ssize_t (*MediaGetSize)(void*);
	typedef void (*MediaClose)(void*);

	struct MediaNdk
	{
		void* library;
		AMediaExtractor* (*extractorNew)();
		int (*extractorDelete)(AMediaExtractor*);
		int (*extractorSetFd)(AMediaExtractor*, int, off64_t, off64_t);
		int (*extractorSetCustom)(AMediaExtractor*, AMediaDataSource*);
		size_t (*extractorTrackCount)(AMediaExtractor*);
		AMediaFormat* (*extractorTrackFormat)(AMediaExtractor*, size_t);
		int (*extractorSelect)(AMediaExtractor*, size_t);
		int (*extractorSeek)(AMediaExtractor*, int64_t, int);
		ssize_t (*extractorRead)(AMediaExtractor*, uint8_t*, size_t);
		int64_t (*extractorTime)(AMediaExtractor*);
		bool (*extractorAdvance)(AMediaExtractor*);
		int (*formatDelete)(AMediaFormat*);
		bool (*formatString)(AMediaFormat*, const char*, const char**);
		bool (*formatInt32)(AMediaFormat*, const char*, int32_t*);
		bool (*formatInt64)(AMediaFormat*, const char*, int64_t*);
		AMediaCodec* (*codecCreate)(const char*);
		int (*codecConfigure)(AMediaCodec*, const AMediaFormat*, void*, void*, uint32_t);
		int (*codecStart)(AMediaCodec*);
		int (*codecStop)(AMediaCodec*);
		int (*codecFlush)(AMediaCodec*);
		int (*codecDelete)(AMediaCodec*);
		ssize_t (*codecDequeueInput)(AMediaCodec*, int64_t);
		uint8_t* (*codecInput)(AMediaCodec*, size_t, size_t*);
		int (*codecQueueInput)(AMediaCodec*, size_t, long, size_t, uint64_t, uint32_t);
		ssize_t (*codecDequeueOutput)(AMediaCodec*, MediaBufferInfo*, int64_t);
		uint8_t* (*codecOutput)(AMediaCodec*, size_t, size_t*);
		AMediaFormat* (*codecOutputFormat)(AMediaCodec*);
		int (*codecReleaseOutput)(AMediaCodec*, size_t, bool);
		AMediaDataSource* (*sourceNew)();
		void (*sourceDelete)(AMediaDataSource*);
		void (*sourceUser)(AMediaDataSource*, void*);
		void (*sourceReadAt)(AMediaDataSource*, MediaReadAt);
		void (*sourceSize)(AMediaDataSource*, MediaGetSize);
		void (*sourceClose)(AMediaDataSource*, MediaClose);
		bool ready;

		template <typename T> bool find(T& slot, const char* name)
		{
			slot = (T)dlsym(library, name);
			return slot != NULL;
		}

		MediaNdk() : library(NULL), ready(false)
		{
			library = dlopen("libmediandk.so", RTLD_NOW | RTLD_LOCAL);
			if (library == NULL) return;
			ready = find(extractorNew, "AMediaExtractor_new") && find(extractorDelete, "AMediaExtractor_delete")
				&& find(extractorSetFd, "AMediaExtractor_setDataSourceFd") && find(extractorTrackCount, "AMediaExtractor_getTrackCount")
				&& find(extractorTrackFormat, "AMediaExtractor_getTrackFormat") && find(extractorSelect, "AMediaExtractor_selectTrack")
				&& find(extractorSeek, "AMediaExtractor_seekTo") && find(extractorRead, "AMediaExtractor_readSampleData")
				&& find(extractorTime, "AMediaExtractor_getSampleTime") && find(extractorAdvance, "AMediaExtractor_advance")
				&& find(formatDelete, "AMediaFormat_delete") && find(formatString, "AMediaFormat_getString")
				&& find(formatInt32, "AMediaFormat_getInt32") && find(formatInt64, "AMediaFormat_getInt64")
				&& find(codecCreate, "AMediaCodec_createDecoderByType") && find(codecConfigure, "AMediaCodec_configure")
				&& find(codecStart, "AMediaCodec_start") && find(codecStop, "AMediaCodec_stop") && find(codecFlush, "AMediaCodec_flush")
				&& find(codecDelete, "AMediaCodec_delete") && find(codecDequeueInput, "AMediaCodec_dequeueInputBuffer")
				&& find(codecInput, "AMediaCodec_getInputBuffer") && find(codecQueueInput, "AMediaCodec_queueInputBuffer")
				&& find(codecDequeueOutput, "AMediaCodec_dequeueOutputBuffer") && find(codecOutput, "AMediaCodec_getOutputBuffer")
				&& find(codecOutputFormat, "AMediaCodec_getOutputFormat") && find(codecReleaseOutput, "AMediaCodec_releaseOutputBuffer");
			const bool custom = find(extractorSetCustom, "AMediaExtractor_setDataSourceCustom") && find(sourceNew, "AMediaDataSource_new")
				&& find(sourceDelete, "AMediaDataSource_delete") && find(sourceUser, "AMediaDataSource_setUserdata")
				&& find(sourceReadAt, "AMediaDataSource_setReadAt") && find(sourceSize, "AMediaDataSource_setGetSize")
				&& find(sourceClose, "AMediaDataSource_setClose");
			if (!custom) extractorSetCustom = NULL;
		}
	};

	MediaNdk& mediaNdk()
	{
		static MediaNdk ndk;
		return ndk;
	}

	class PlatformCodec : public BlockCodec
	{
		std::vector<unsigned char> bytes;
		AMediaExtractor* extractor;
		AMediaCodec* codec;
		AMediaDataSource* source;
		int fd;
		int32_t delay;
		bool inputDone;
		bool outputDone;
		bool floatOutput;

		static ssize_t readAt(void* user, off64_t offset, void* buffer, size_t size)
		{
			PlatformCodec* self = (PlatformCodec*)user;
			if (offset < 0 || (size_t)offset >= self->bytes.size()) return -1;
			const size_t part = (std::min)(size, self->bytes.size() - (size_t)offset);
			memcpy(buffer, self->bytes.data() + offset, part);
			return (ssize_t)part;
		}

		static ssize_t getSize(void* user)
		{
			return (ssize_t)((PlatformCodec*)user)->bytes.size();
		}

		static void closeSource(void*) {}

		static int openTemporary()
		{
			char process[256];
			memset(process, 0, sizeof(process));
			const int cmdline = ::open("/proc/self/cmdline", O_RDONLY | O_CLOEXEC);
			if (cmdline >= 0)
			{
				const ssize_t got = ::read(cmdline, process, sizeof(process) - 1);
				(void)got;
				::close(cmdline);
			}
			char* colon = strchr(process, ':');
			if (colon != NULL) *colon = 0;
			std::string path = std::string("/data/data/") + process + "/cache/hxminiaudio-XXXXXX";
			std::vector<char> name(path.begin(), path.end());
			name.push_back(0);
			const int file = mkstemp(name.data());
			if (file >= 0) unlink(name.data());
			return file;
		}

		bool attach()
		{
			MediaNdk& ndk = mediaNdk();
			if (ndk.extractorSetCustom != NULL)
			{
				source = ndk.sourceNew();
				if (source != NULL)
				{
					ndk.sourceUser(source, this);
					ndk.sourceReadAt(source, readAt);
					ndk.sourceSize(source, getSize);
					ndk.sourceClose(source, closeSource);
					return ndk.extractorSetCustom(extractor, source) == 0;
				}
			}
			fd = openTemporary();
			if (fd < 0) return false;
			size_t written = 0;
			while (written < bytes.size())
			{
				const ssize_t part = ::write(fd, bytes.data() + written, bytes.size() - written);
				if (part <= 0) return false;
				written += (size_t)part;
			}
			const size_t size = bytes.size();
			std::vector<unsigned char>().swap(bytes);
			return ndk.extractorSetFd(extractor, fd, 0, (off64_t)size) == 0;
		}

		void readOutputFormat()
		{
			MediaNdk& ndk = mediaNdk();
			AMediaFormat* output = ndk.codecOutputFormat(codec);
			if (output == NULL) return;
			int32_t value = 0;
			if (channels == 0 || block.empty())
			{
				if (ndk.formatInt32(output, "channel-count", &value) && value > 0) channels = (ma_uint32)value;
				if (ndk.formatInt32(output, "sample-rate", &value) && value > 0) rate = (ma_uint32)value;
			}
			value = 2;
			ndk.formatInt32(output, "pcm-encoding", &value);
			floatOutput = value == 4;
			ndk.formatDelete(output);
		}

		void feed()
		{
			MediaNdk& ndk = mediaNdk();
			while (!inputDone)
			{
				const ssize_t index = ndk.codecDequeueInput(codec, 0);
				if (index < 0) return;
				size_t capacity = 0;
				uint8_t* input = ndk.codecInput(codec, (size_t)index, &capacity);
				const ssize_t size = input != NULL ? ndk.extractorRead(extractor, input, capacity) : -1;
				if (size < 0)
				{
					ndk.codecQueueInput(codec, (size_t)index, 0, 0, 0, 4);
					inputDone = true;
					return;
				}
				const int64_t time = ndk.extractorTime(extractor);
				ndk.codecQueueInput(codec, (size_t)index, 0, (size_t)size, (uint64_t)(time < 0 ? 0 : time), 0);
				ndk.extractorAdvance(extractor);
			}
		}

	protected:
		bool nextBlock(ma_int64* startFrame) override
		{
			MediaNdk& ndk = mediaNdk();
			for (int idle = 0; idle < 400 && !outputDone;)
			{
				feed();
				MediaBufferInfo info;
				memset(&info, 0, sizeof(info));
				const ssize_t index = ndk.codecDequeueOutput(codec, &info, 5000);
				if (index == -2)
				{
					readOutputFormat();
					continue;
				}
				if (index < 0)
				{
					idle++;
					continue;
				}
				if (info.flags & 4) outputDone = true;
				if (info.size > 0)
				{
					if (channels == 0 || rate == 0) readOutputFormat();
					size_t capacity = 0;
					const uint8_t* output = ndk.codecOutput(codec, (size_t)index, &capacity);
					if (output != NULL)
					{
						output += info.offset;
						if (floatOutput)
						{
							block.resize((size_t)info.size / 4);
							memcpy(block.data(), output, block.size() * 4);
						}
						else
						{
							const size_t samples = (size_t)info.size / 2;
							block.resize(samples);
							for (size_t i = 0; i < samples; i++)
							{
								ma_int16 value;
								memcpy(&value, output + i * 2, 2);
								block[i] = value / 32768.0f;
							}
						}
					}
				}
				ndk.codecReleaseOutput(codec, (size_t)index, false);
				if (!block.empty())
				{
					*startFrame = (ma_int64)((double)info.presentationTimeUs * rate / 1000000.0 + 0.5) - delay;
					return true;
				}
			}
			return false;
		}

	public:
		PlatformCodec() : extractor(NULL), codec(NULL), source(NULL), fd(-1), delay(0), inputDone(false), outputDone(false), floatOutput(false) {}

		~PlatformCodec()
		{
			MediaNdk& ndk = mediaNdk();
			if (codec != NULL)
			{
				ndk.codecStop(codec);
				ndk.codecDelete(codec);
			}
			if (extractor != NULL) ndk.extractorDelete(extractor);
			if (source != NULL) ndk.sourceDelete(source);
			if (fd >= 0) ::close(fd);
		}

		static const char* name()
		{
			return mediaNdk().ready ? "MediaCodec" : "";
		}

		static bool handles(CodecKind kind)
		{
			return mediaNdk().ready && kind != CODEC_NONE && kind != CODEC_CAF && kind != CODEC_WMA;
		}

		bool open(std::vector<unsigned char>& data, CodecKind)
		{
			MediaNdk& ndk = mediaNdk();
			if (!ndk.ready) return false;
			bytes.swap(data);
			extractor = ndk.extractorNew();
			if (extractor == NULL || !attach()) return false;

			const size_t tracks = ndk.extractorTrackCount(extractor);
			int64_t duration = 0;
			int32_t padding = 0;
			for (size_t i = 0; i < tracks && codec == NULL; i++)
			{
				AMediaFormat* track = ndk.extractorTrackFormat(extractor, i);
				if (track == NULL) continue;
				const char* mime = NULL;
				if (ndk.formatString(track, "mime", &mime) && mime != NULL && strncmp(mime, "audio/", 6) == 0 && ndk.extractorSelect(extractor, i) == 0)
				{
					int32_t value = 0;
					if (ndk.formatInt32(track, "channel-count", &value) && value > 0) channels = (ma_uint32)value;
					if (ndk.formatInt32(track, "sample-rate", &value) && value > 0) rate = (ma_uint32)value;
					ndk.formatInt64(track, "durationUs", &duration);
					ndk.formatInt32(track, "encoder-delay", &delay);
					ndk.formatInt32(track, "encoder-padding", &padding);
					codec = ndk.codecCreate(mime);
					if (codec != NULL && (ndk.codecConfigure(codec, track, NULL, NULL, 0) != 0 || ndk.codecStart(codec) != 0))
					{
						ndk.codecDelete(codec);
						codec = NULL;
					}
				}
				ndk.formatDelete(track);
			}
			if (codec == NULL) return false;

			const ma_uint32 trackRate = rate;
			restart(0);
			if (!fill() || channels == 0 || channels > MA_MAX_CHANNELS || rate == 0) return false;
			if (trackRate > 0 && rate != trackRate)
			{
				delay = (int32_t)((int64_t)delay * rate / trackRate);
				padding = (int32_t)((int64_t)padding * rate / trackRate);
			}
			if (duration > 0)
			{
				const ma_int64 total = (ma_int64)((double)duration * rate / 1000000.0 + 0.5) - delay - padding;
				length = total > 0 ? (ma_uint64)total : 0;
			}
			return true;
		}

		bool seek(ma_uint64 frame) override
		{
			MediaNdk& ndk = mediaNdk();
			const double seconds = (double)(frame + (ma_uint64)(delay > 0 ? delay : 0)) / rate - 0.06;
			const int64_t time = seconds > 0 ? (int64_t)(seconds * 1000000.0) : 0;
			if (ndk.extractorSeek(extractor, time, 0) != 0) return false;
			if (ndk.codecFlush(codec) != 0) return false;
			inputDone = false;
			outputDone = false;
			restart(frame);
			return true;
		}
	};
#elif defined(HXMINIAUDIO_AUDIOTOOLBOX)
	class PlatformCodec : public Codec
	{
		std::vector<unsigned char> bytes;
		AudioFileID file;
		ExtAudioFileRef reader;

		static OSStatus readAt(void* user, SInt64 position, UInt32 wanted, void* buffer, UInt32* actual)
		{
			PlatformCodec* self = (PlatformCodec*)user;
			*actual = 0;
			if (position < 0) return kAudioFilePositionError;
			if ((size_t)position >= self->bytes.size()) return kAudioFileEndOfFileError;
			const size_t part = (std::min)((size_t)wanted, self->bytes.size() - (size_t)position);
			memcpy(buffer, self->bytes.data() + position, part);
			*actual = (UInt32)part;
			return noErr;
		}

		static SInt64 getSize(void* user)
		{
			return (SInt64)((PlatformCodec*)user)->bytes.size();
		}

		static AudioFileTypeID hintOf(CodecKind kind)
		{
			switch (kind)
			{
				case CODEC_AAC: return kAudioFileAAC_ADTSType;
				case CODEC_MP4: return kAudioFileM4AType;
				case CODEC_CAF: return kAudioFileCAFType;
				case CODEC_AMR: return kAudioFileAMRType;
				case CODEC_AC3: return kAudioFileAC3Type;
				case CODEC_AIFF: return kAudioFileAIFCType;
				default: return 0;
			}
		}

	public:
		PlatformCodec() : file(NULL), reader(NULL) {}

		~PlatformCodec()
		{
			if (reader != NULL) ExtAudioFileDispose(reader);
			if (file != NULL) AudioFileClose(file);
		}

		static const char* name()
		{
			return "AudioToolbox";
		}

		static bool handles(CodecKind kind)
		{
			return kind != CODEC_NONE && kind != CODEC_WMA && kind != CODEC_MATROSKA && kind != CODEC_OPUS;
		}

		bool open(std::vector<unsigned char>& data, CodecKind kind)
		{
			bytes.swap(data);
			if (AudioFileOpenWithCallbacks(this, readAt, NULL, getSize, NULL, hintOf(kind), &file) != noErr)
			{
				file = NULL;
				return false;
			}
			if (ExtAudioFileWrapAudioFileID(file, false, &reader) != noErr)
			{
				reader = NULL;
				return false;
			}
			AudioStreamBasicDescription stored;
			UInt32 size = sizeof(stored);
			memset(&stored, 0, sizeof(stored));
			if (ExtAudioFileGetProperty(reader, kExtAudioFileProperty_FileDataFormat, &size, &stored) != noErr) return false;
			channels = stored.mChannelsPerFrame;
			rate = (ma_uint32)(stored.mSampleRate + 0.5);
			if (channels == 0 || channels > MA_MAX_CHANNELS || rate == 0) return false;

#if TARGET_OS_IPHONE
			UInt32 software = kAppleSoftwareAudioCodecManufacturer;
			ExtAudioFileSetProperty(reader, kExtAudioFileProperty_CodecManufacturer, sizeof(software), &software);
#endif
			AudioStreamBasicDescription client;
			memset(&client, 0, sizeof(client));
			client.mFormatID = kAudioFormatLinearPCM;
			client.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
			client.mSampleRate = stored.mSampleRate;
			client.mChannelsPerFrame = channels;
			client.mBitsPerChannel = 32;
			client.mFramesPerPacket = 1;
			client.mBytesPerFrame = channels * 4;
			client.mBytesPerPacket = client.mBytesPerFrame;
			if (ExtAudioFileSetProperty(reader, kExtAudioFileProperty_ClientDataFormat, sizeof(client), &client) != noErr) return false;

			SInt64 frames = 0;
			size = sizeof(frames);
			if (ExtAudioFileGetProperty(reader, kExtAudioFileProperty_FileLengthFrames, &size, &frames) == noErr && frames > 0) length = (ma_uint64)frames;
			return true;
		}

		size_t read(void* out, size_t frames) override
		{
			float* samples = (float*)out;
			size_t done = 0;
			while (done < frames)
			{
				UInt32 part = (UInt32)(std::min)(frames - done, (size_t)8192);
				AudioBufferList list;
				list.mNumberBuffers = 1;
				list.mBuffers[0].mNumberChannels = channels;
				list.mBuffers[0].mDataByteSize = part * channels * 4;
				list.mBuffers[0].mData = samples + done * channels;
				if (ExtAudioFileRead(reader, &part, &list) != noErr || part == 0) break;
				done += part;
			}
			return done;
		}

		bool seek(ma_uint64 frame) override
		{
			return ExtAudioFileSeek(reader, (SInt64)frame) == noErr;
		}
	};
#elif defined(HXMINIAUDIO_MEDIAFOUNDATION)
	struct MediaFoundation
	{
		typedef HRESULT (WINAPI *StartupProc)(ULONG, DWORD);
		typedef HRESULT (WINAPI *CreateTypeProc)(IMFMediaType**);
		typedef HRESULT (WINAPI *WrapStreamProc)(IStream*, IMFByteStream**);
		typedef HRESULT (WINAPI *CreateReaderProc)(IMFByteStream*, IMFAttributes*, IMFSourceReader**);
		typedef IStream* (WINAPI *MemoryStreamProc)(const BYTE*, UINT);

		CreateTypeProc createType;
		WrapStreamProc wrapStream;
		CreateReaderProc createReader;
		MemoryStreamProc memoryStream;
		bool ready;

		MediaFoundation() : createType(NULL), wrapStream(NULL), createReader(NULL), memoryStream(NULL), ready(false)
		{
			HMODULE platform = LoadLibraryW(L"mfplat.dll");
			HMODULE readers = LoadLibraryW(L"mfreadwrite.dll");
			HMODULE shell = LoadLibraryW(L"shlwapi.dll");
			if (platform == NULL || readers == NULL || shell == NULL) return;
			StartupProc startup = (StartupProc)(void*)GetProcAddress(platform, "MFStartup");
			createType = (CreateTypeProc)(void*)GetProcAddress(platform, "MFCreateMediaType");
			wrapStream = (WrapStreamProc)(void*)GetProcAddress(platform, "MFCreateMFByteStreamOnStream");
			createReader = (CreateReaderProc)(void*)GetProcAddress(readers, "MFCreateSourceReaderFromByteStream");
			memoryStream = (MemoryStreamProc)(void*)GetProcAddress(shell, "SHCreateMemStream");
			if (memoryStream == NULL) memoryStream = (MemoryStreamProc)(void*)GetProcAddress(shell, MAKEINTRESOURCEA(12));
			if (startup == NULL || createType == NULL || wrapStream == NULL || createReader == NULL || memoryStream == NULL) return;
			CoInitializeEx(NULL, COINIT_MULTITHREADED);
			ready = SUCCEEDED(startup(MF_VERSION, MFSTARTUP_LITE));
		}
	};

	MediaFoundation& mediaFoundation()
	{
		static MediaFoundation foundation;
		return foundation;
	}

	template <typename T> void releaseMedia(T*& object)
	{
		if (object != NULL) object->Release();
		object = NULL;
	}

	class PlatformCodec : public BlockCodec
	{
		IMFSourceReader* reader;

		static const DWORD STREAM = (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM;

		static const wchar_t* contentType(CodecKind kind)
		{
			switch (kind)
			{
				case CODEC_AAC: return L"audio/aac";
				case CODEC_MP4: return L"audio/mp4";
				case CODEC_WMA: return L"audio/x-ms-wma";
				case CODEC_AMR: return L"audio/amr";
				case CODEC_AC3: return L"audio/vnd.dolby.dd-raw";
				case CODEC_MATROSKA: return L"audio/x-matroska";
				default: return NULL;
			}
		}

		bool readType()
		{
			IMFMediaType* type = NULL;
			if (FAILED(reader->GetCurrentMediaType(STREAM, &type))) return false;
			UINT32 value = 0;
			if (SUCCEEDED(type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &value))) channels = value;
			if (SUCCEEDED(type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &value))) rate = value;
			releaseMedia(type);
			return channels > 0 && channels <= MA_MAX_CHANNELS && rate > 0;
		}

	protected:
		bool nextBlock(ma_int64* startFrame) override
		{
			for (int empty = 0; empty < 64; empty++)
			{
				DWORD flags = 0;
				LONGLONG time = 0;
				IMFSample* sample = NULL;
				if (FAILED(reader->ReadSample(STREAM, 0, NULL, &flags, &time, &sample))) return false;
				if (sample != NULL)
				{
					IMFMediaBuffer* buffer = NULL;
					if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer)))
					{
						BYTE* data = NULL;
						DWORD size = 0;
						if (SUCCEEDED(buffer->Lock(&data, NULL, &size)))
						{
							block.resize(size / 4);
							memcpy(block.data(), data, block.size() * 4);
							buffer->Unlock();
						}
						releaseMedia(buffer);
					}
					releaseMedia(sample);
				}
				if (!block.empty())
				{
					*startFrame = (ma_int64)((double)time * rate / 10000000.0 + 0.5);
					return true;
				}
				if (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) return false;
			}
			return false;
		}

	public:
		PlatformCodec() : reader(NULL) {}

		~PlatformCodec()
		{
			releaseMedia(reader);
		}

		static const char* name()
		{
			return mediaFoundation().ready ? "Media Foundation" : "";
		}

		static bool handles(CodecKind kind)
		{
			return mediaFoundation().ready && (kind == CODEC_AAC || kind == CODEC_MP4 || kind == CODEC_WMA || kind == CODEC_AMR || kind == CODEC_AC3 || kind == CODEC_MATROSKA);
		}

		bool open(std::vector<unsigned char>& data, CodecKind kind)
		{
			MediaFoundation& foundation = mediaFoundation();
			if (!foundation.ready || data.empty() || data.size() > 0x7FFFFFFF) return false;
			CoInitializeEx(NULL, COINIT_MULTITHREADED);

			IStream* memory = foundation.memoryStream(data.data(), (UINT)data.size());
			if (memory == NULL) return false;
			IMFByteStream* stream = NULL;
			HRESULT result = foundation.wrapStream(memory, &stream);
			memory->Release();
			if (FAILED(result)) return false;
			IMFAttributes* attributes = NULL;
			const wchar_t* content = contentType(kind);
			if (content != NULL && SUCCEEDED(stream->QueryInterface(__uuidof(IMFAttributes), (void**)&attributes)))
			{
				attributes->SetString(MF_BYTESTREAM_CONTENT_TYPE, content);
				releaseMedia(attributes);
			}
			result = foundation.createReader(stream, NULL, &reader);
			releaseMedia(stream);
			if (FAILED(result)) return false;

			reader->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
			if (FAILED(reader->SetStreamSelection(STREAM, TRUE))) return false;
			IMFMediaType* wanted = NULL;
			if (FAILED(foundation.createType(&wanted))) return false;
			wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
			wanted->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
			result = reader->SetCurrentMediaType(STREAM, NULL, wanted);
			releaseMedia(wanted);
			if (FAILED(result) || !readType()) return false;

			PROPVARIANT duration;
			memset(&duration, 0, sizeof(duration));
			if (SUCCEEDED(reader->GetPresentationAttribute((DWORD)MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &duration)) && duration.vt == VT_UI8)
				length = (ma_uint64)((double)duration.uhVal.QuadPart * rate / 10000000.0 + 0.5);
			restart(0);
			return true;
		}

		bool seek(ma_uint64 frame) override
		{
			const double seconds = (double)frame / rate - 0.06;
			PROPVARIANT position;
			memset(&position, 0, sizeof(position));
			position.vt = VT_I8;
			position.hVal.QuadPart = seconds > 0 ? (LONGLONG)(seconds * 10000000.0) : 0;
			GUID unit;
			memset(&unit, 0, sizeof(unit));
			if (FAILED(reader->SetCurrentPosition(unit, position))) return false;
			restart(frame);
			return true;
		}
	};
#else
	class PlatformCodec : public Codec
	{
	public:
		static const char* name()
		{
			return "";
		}

		static bool handles(CodecKind)
		{
			return false;
		}

		bool open(std::vector<unsigned char>&, CodecKind)
		{
			return false;
		}

		size_t read(void*, size_t) override
		{
			return 0;
		}

		bool seek(ma_uint64) override
		{
			return false;
		}
	};
#endif

	struct CodecSource
	{
		ma_data_source_base base;
		Codec* codec;
		ma_uint64 cursor;
	};

	ma_result codecSourceRead(ma_data_source* source, void* out, ma_uint64 frames, ma_uint64* read)
	{
		CodecSource* self = (CodecSource*)source;
		if (read != NULL) *read = 0;
		if (frames == 0) return MA_INVALID_ARGS;
		if (out == NULL)
		{
			const ma_uint64 target = self->cursor + frames;
			if (!self->codec->seek(target)) return MA_ERROR;
			self->cursor = target;
			if (read != NULL) *read = frames;
			return MA_SUCCESS;
		}
		const size_t done = self->codec->read(out, (size_t)frames);
		self->cursor += done;
		if (read != NULL) *read = done;
		return done == 0 ? MA_AT_END : MA_SUCCESS;
	}

	ma_result codecSourceSeek(ma_data_source* source, ma_uint64 frame)
	{
		CodecSource* self = (CodecSource*)source;
		if (self->codec->length > 0 && frame > self->codec->length) frame = self->codec->length;
		if (!self->codec->seek(frame)) return MA_ERROR;
		self->cursor = frame;
		return MA_SUCCESS;
	}

	ma_result codecSourceFormat(ma_data_source* source, ma_format* format, ma_uint32* channels, ma_uint32* rate, ma_channel* map, size_t mapCapacity)
	{
		const Codec* codec = ((CodecSource*)source)->codec;
		if (format != NULL) *format = codec->format;
		if (channels != NULL) *channels = codec->channels;
		if (rate != NULL) *rate = codec->rate;
		if (map != NULL) ma_channel_map_init_standard(ma_standard_channel_map_default, map, mapCapacity, codec->channels);
		return MA_SUCCESS;
	}

	ma_result codecSourceCursor(ma_data_source* source, ma_uint64* cursor)
	{
		*cursor = ((CodecSource*)source)->cursor;
		return MA_SUCCESS;
	}

	ma_result codecSourceLength(ma_data_source* source, ma_uint64* length)
	{
		*length = ((CodecSource*)source)->codec->length;
		return *length > 0 ? MA_SUCCESS : MA_NOT_IMPLEMENTED;
	}

	const ma_data_source_vtable CODEC_SOURCE_VTABLE = {codecSourceRead, codecSourceSeek, codecSourceFormat, codecSourceCursor, codecSourceLength, NULL, 0};

	bool codecReadAll(ma_read_proc onRead, void* user, std::vector<unsigned char>& bytes)
	{
		const size_t part = 256 * 1024;
		for (;;)
		{
			const size_t start = bytes.size();
			if (start > (size_t)512 * 1024 * 1024) return false;
			bytes.resize(start + part);
			size_t got = 0;
			const ma_result result = onRead(user, bytes.data() + start, part, &got);
			bytes.resize(start + got);
			if (result != MA_SUCCESS || got < part) break;
		}
		return !bytes.empty();
	}

	ma_result codecBackendInit(void*, ma_read_proc onRead, ma_seek_proc onSeek, ma_tell_proc, void* user, const ma_decoding_backend_config*, const ma_allocation_callbacks*,
		ma_data_source** out)
	{
		*out = NULL;
		unsigned char head[256];
		size_t got = 0;
		onRead(user, head, sizeof(head), &got);
		const CodecKind kind = codecSniff(head, got);
		if (kind == CODEC_NONE) return MA_NO_BACKEND;

		Codec* codec = NULL;
		if (kind == CODEC_AIFF)
		{
			AiffCodec* aiff = new AiffCodec(onRead, onSeek, user);
			if (aiff->open()) codec = aiff;
			else
				delete aiff;
		}
		if (codec == NULL && codecsActive.load() && PlatformCodec::handles(kind))
		{
			std::vector<unsigned char> bytes;
			PlatformCodec* platform = new PlatformCodec();
			if (onSeek(user, 0, ma_seek_origin_start) == MA_SUCCESS && codecReadAll(onRead, user, bytes) && platform->open(bytes, kind)) codec = platform;
			else
				delete platform;
		}
		if (codec == NULL) return MA_NO_BACKEND;

		CodecSource* source = new CodecSource();
		memset((void*)source, 0, sizeof(CodecSource));
		source->codec = codec;
		ma_data_source_config config = ma_data_source_config_init();
		config.vtable = &CODEC_SOURCE_VTABLE;
		const ma_result result = ma_data_source_init(&config, &source->base);
		if (result != MA_SUCCESS)
		{
			delete codec;
			delete source;
			return result;
		}
		*out = source;
		return MA_SUCCESS;
	}

	void codecBackendUninit(void*, ma_data_source* backend, const ma_allocation_callbacks*)
	{
		CodecSource* source = (CodecSource*)backend;
		ma_data_source_uninit(&source->base);
		delete source->codec;
		delete source;
	}

	ma_decoding_backend_vtable CODEC_BACKEND = {codecBackendInit, NULL, NULL, NULL, codecBackendUninit};

	ma_decoding_backend_vtable* CODEC_BACKENDS[] = {&CODEC_BACKEND};

	ma_decoder_config codecDecoderConfig(ma_format format, ma_uint32 channels, ma_uint32 rate)
	{
		ma_decoder_config config = ma_decoder_config_init(format, channels, rate);
		config.ppCustomBackendVTables = CODEC_BACKENDS;
		config.customBackendCount = 1;
		useBestResampler(&config.resampling);
		return config;
	}
}
