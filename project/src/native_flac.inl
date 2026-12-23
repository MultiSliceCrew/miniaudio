namespace
{
	class FlacBits
	{
		public:
			std::vector<unsigned char> bytes;

			void clear()
			{
				bytes.clear();
				held = 0;
				filled = 0;
			}

			void put(ma_uint32 value, int count)
			{
				if (count <= 0) return;
				held = (held << count) | (count >= 32 ? (ma_uint64)value : (ma_uint64)(value & ((1u << count) - 1)));
				filled += count;
				while (filled >= 8)
				{
					filled -= 8;
					bytes.push_back((unsigned char)(held >> filled));
				}
			}

			void putSigned(ma_int32 value, int count)
			{
				put((ma_uint32)value, count);
			}

			void putUnary(ma_uint32 zeros)
			{
				while (zeros >= 24)
				{
					put(0, 24);
					zeros -= 24;
				}
				put(1, (int)zeros + 1);
			}

			void align()
			{
				if (filled > 0) put(0, 8 - filled);
			}

		private:
			ma_uint64 held = 0;
			int filled = 0;
	};

	class FlacMd5
	{
		public:
			FlacMd5()
			{
				state[0] = 0x67452301u;
				state[1] = 0xefcdab89u;
				state[2] = 0x98badcfeu;
				state[3] = 0x10325476u;
			}

			void add(const unsigned char* data, size_t size)
			{
				total += size;
				while (size > 0)
				{
					size_t count = 64 - used < size ? 64 - used : size;
					memcpy(block + used, data, count);
					used += count;
					data += count;
					size -= count;
					if (used == 64)
					{
						mix(block);
						used = 0;
					}
				}
			}

			void finish(unsigned char out[16])
			{
				const ma_uint64 bits = total * 8;
				const unsigned char one = 0x80;
				const unsigned char zero = 0;
				add(&one, 1);
				while (used != 56) add(&zero, 1);
				unsigned char length[8];
				for (int i = 0; i < 8; i++) length[i] = (unsigned char)(bits >> (i * 8));
				add(length, 8);
				for (int i = 0; i < 16; i++) out[i] = (unsigned char)(state[i / 4] >> ((i % 4) * 8));
			}

		private:
			ma_uint32 state[4];
			unsigned char block[64];
			size_t used = 0;
			ma_uint64 total = 0;

			void mix(const unsigned char* data)
			{
				static const int shifts[16] = {7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21};
				static ma_uint32 table[64];
				static const bool ready = fillTable(table);
				(void)ready;
				ma_uint32 words[16];
				for (int i = 0; i < 16; i++) words[i] = (ma_uint32)data[i * 4] | (ma_uint32)data[i * 4 + 1] << 8 | (ma_uint32)data[i * 4 + 2] << 16 | (ma_uint32)data[i * 4 + 3] << 24;
				ma_uint32 a = state[0], b = state[1], c = state[2], d = state[3];
				for (int i = 0; i < 64; i++)
				{
					ma_uint32 f;
					int g;
					switch (i / 16)
					{
						case 0: f = (b & c) | (~b & d); g = i; break;
						case 1: f = (d & b) | (~d & c); g = (5 * i + 1) % 16; break;
						case 2: f = b ^ c ^ d; g = (3 * i + 5) % 16; break;
						default: f = c ^ (b | ~d); g = (7 * i) % 16; break;
					}
					const ma_uint32 value = a + f + table[i] + words[g];
					const int shift = shifts[i / 16 * 4 + i % 4];
					a = d;
					d = c;
					c = b;
					b += (value << shift) | (value >> (32 - shift));
				}
				state[0] += a;
				state[1] += b;
				state[2] += c;
				state[3] += d;
			}

			static bool fillTable(ma_uint32* table)
			{
				for (int i = 0; i < 64; i++) table[i] = (ma_uint32)(ma_int64)std::floor(std::fabs(std::sin((double)(i + 1))) * 4294967296.0);
				return true;
			}
	};

	const int FLAC_BLOCK = 4096;
	const int FLAC_LPC_ORDER = 8;
	const int FLAC_LPC_PRECISION = 13;
	const int FLAC_MAX_PARTITION = 6;

	struct FlacResidual
	{
		int partitionOrder = 0;
		int parameters[1 << FLAC_MAX_PARTITION];
		ma_uint64 bits = 0;
	};

	struct FlacSubframe
	{
		int kind = 1;
		int order = 0;
		int shift = 0;
		int coefficients[FLAC_LPC_ORDER];
		std::vector<ma_int32> residual;
		FlacResidual coding;
		ma_uint64 bits = 0;
	};

	class FlacWriter
	{
		public:
			bool open(const char* path, ma_uint32 channelCount, ma_uint32 rate)
			{
				if (channelCount == 0 || channelCount > 8 || rate == 0 || rate > 655350) return false;
				if (ma_fopen(&file, path, "wb") != MA_SUCCESS) return false;
				channels = channelCount;
				sampleRate = rate;
				totalFrames = 0;
				frameNumber = 0;
				smallestFrame = 0;
				largestFrame = 0;
				failed = false;
				digest = FlacMd5();
				pending.clear();
				pending.reserve((size_t)FLAC_BLOCK * channels);
				const unsigned char header[42] = {'f', 'L', 'a', 'C', 0x80, 0, 0, 34};
				failed = fwrite(header, 1, sizeof(header), file) != sizeof(header);
				return true;
			}

			ma_uint64 write(const ma_int16* samples, ma_uint64 frames)
			{
				ma_uint64 done = 0;
				while (done < frames)
				{
					const ma_uint64 space = FLAC_BLOCK - pending.size() / channels;
					const ma_uint64 count = frames - done < space ? frames - done : space;
					pending.insert(pending.end(), samples + (size_t)done * channels, samples + (size_t)(done + count) * channels);
					done += count;
					if (pending.size() == (size_t)FLAC_BLOCK * channels) flush();
				}
				return failed ? 0 : frames;
			}

			void close()
			{
				if (file == NULL) return;
				if (!pending.empty()) flush();
				FlacBits info;
				info.put(FLAC_BLOCK, 16);
				info.put(FLAC_BLOCK, 16);
				info.put(smallestFrame, 24);
				info.put(largestFrame, 24);
				info.put(sampleRate, 20);
				info.put(channels - 1, 3);
				info.put(15, 5);
				info.put((ma_uint32)(totalFrames >> 32) & 15, 4);
				info.put((ma_uint32)totalFrames, 32);
				unsigned char sum[16];
				digest.finish(sum);
				info.bytes.insert(info.bytes.end(), sum, sum + 16);
				if (fseek(file, 8, SEEK_SET) == 0) fwrite(info.bytes.data(), 1, info.bytes.size(), file);
				fclose(file);
				file = NULL;
			}

		private:
			FILE* file = NULL;
			ma_uint32 channels = 0;
			ma_uint32 sampleRate = 0;
			ma_uint64 totalFrames = 0;
			ma_uint32 frameNumber = 0;
			ma_uint32 smallestFrame = 0;
			ma_uint32 largestFrame = 0;
			bool failed = false;
			FlacMd5 digest;
			std::vector<ma_int16> pending;
			FlacBits output;
			std::vector<unsigned char> raw;
			std::vector<ma_int32> signals[8];
			std::vector<ma_int32> middle;
			std::vector<ma_int32> side;
			std::vector<double> windowed;
			std::vector<double> window;
			FlacSubframe planned[8];
			FlacSubframe plannedMiddle;
			FlacSubframe plannedSide;
			FlacSubframe candidate;

			static ma_uint32 crc(const unsigned char* data, size_t size, ma_uint32 polynomial, int width)
			{
				const ma_uint32 top = 1u << (width - 1);
				const ma_uint32 mask = (top << 1) - 1;
				ma_uint32 table[256];
				for (ma_uint32 i = 0; i < 256; i++)
				{
					ma_uint32 value = i << (width - 8);
					for (int bit = 0; bit < 8; bit++) value = value & top ? (value << 1) ^ polynomial : value << 1;
					table[i] = value & mask;
				}
				ma_uint32 result = 0;
				for (size_t i = 0; i < size; i++) result = ((result << 8) ^ table[((result >> (width - 8)) ^ data[i]) & 255]) & mask;
				return result;
			}

			static void planResidual(const std::vector<ma_int32>& residual, int order, FlacResidual& best)
			{
				const int count = (int)residual.size();
				const int size = count + order;
				int highest = 0;
				while (highest < FLAC_MAX_PARTITION && size % (2 << highest) == 0 && (size >> (highest + 1)) > order) highest++;

				ma_uint64 sums[1 << FLAC_MAX_PARTITION];
				const int length = size >> highest;
				int at = 0;
				for (int part = 0; part < 1 << highest; part++)
				{
					const int end = length * (part + 1) - order;
					ma_uint64 sum = 0;
					for (; at < end; at++) sum += (ma_uint64)(((ma_uint32)residual[at] << 1) ^ (ma_uint32)(residual[at] >> 31));
					sums[part] = sum;
				}

				best.bits = ~(ma_uint64)0;
				for (int level = highest; level >= 0; level--)
				{
					ma_uint64 bits = 6;
					int parameters[1 << FLAC_MAX_PARTITION];
					for (int part = 0; part < 1 << level; part++)
					{
						const ma_uint64 samples = (ma_uint64)(size >> level) - (part == 0 ? order : 0);
						int parameter = 0;
						while (parameter < 14 && (samples << (parameter + 1)) <= sums[part]) parameter++;
						ma_uint64 cost = samples * (parameter + 1) + (sums[part] >> parameter);
						if (parameter < 14)
						{
							const ma_uint64 next = samples * (parameter + 2) + (sums[part] >> (parameter + 1));
							if (next < cost)
							{
								cost = next;
								parameter++;
							}
						}
						parameters[part] = parameter;
						bits += 4 + cost;
					}
					if (bits < best.bits)
					{
						best.bits = bits;
						best.partitionOrder = level;
						memcpy(best.parameters, parameters, sizeof(int) * ((size_t)1 << level));
					}
					for (int part = 0; part < 1 << level; part += 2) sums[part / 2] = sums[part] + (level > 0 ? sums[part + 1] : 0);
				}
			}

			void planSubframe(const std::vector<ma_int32>& signal, int depth, FlacSubframe& best)
			{
				const int size = (int)signal.size();
				best.kind = 1;
				best.order = 0;
				best.residual.clear();
				best.bits = 8 + (ma_uint64)size * depth;

				bool constant = true;
				for (int i = 1; i < size && constant; i++) constant = signal[i] == signal[0];
				if (constant)
				{
					best.kind = 0;
					best.bits = 8 + depth;
					return;
				}
				if (size < 32) return;

				ma_uint64 totals[5] = {0, 0, 0, 0, 0};
				for (int i = 4; i < size; i++)
				{
					const ma_int32 e0 = signal[i];
					const ma_int32 e1 = e0 - signal[i - 1];
					const ma_int32 e2 = e1 - (signal[i - 1] - signal[i - 2]);
					const ma_int32 e3 = e2 - (signal[i - 1] - 2 * signal[i - 2] + signal[i - 3]);
					const ma_int32 e4 = e3 - (signal[i - 1] - 3 * signal[i - 2] + 3 * signal[i - 3] - signal[i - 4]);
					totals[0] += (ma_uint32)std::abs(e0);
					totals[1] += (ma_uint32)std::abs(e1);
					totals[2] += (ma_uint32)std::abs(e2);
					totals[3] += (ma_uint32)std::abs(e3);
					totals[4] += (ma_uint32)std::abs(e4);
				}
				int order = 0;
				for (int i = 1; i < 5; i++) if (totals[i] < totals[order]) order = i;
				candidate.kind = 2;
				candidate.order = order;
				candidate.residual.resize(size - order);
				for (int i = order; i < size; i++)
				{
					const ma_int32* s = &signal[i];
					ma_int32 value = s[0];
					if (order == 1) value = s[0] - s[-1];
					else if (order == 2) value = s[0] - 2 * s[-1] + s[-2];
					else if (order == 3) value = s[0] - 3 * s[-1] + 3 * s[-2] - s[-3];
					else if (order == 4) value = s[0] - 4 * s[-1] + 6 * s[-2] - 4 * s[-3] + s[-4];
					candidate.residual[i - order] = value;
				}
				planResidual(candidate.residual, order, candidate.coding);
				candidate.bits = 8 + (ma_uint64)order * depth + candidate.coding.bits;
				if (candidate.bits < best.bits) std::swap(best, candidate);

				if (size < 256) return;
				planLinear(signal, depth, best);
			}

			void planLinear(const std::vector<ma_int32>& signal, int depth, FlacSubframe& best)
			{
				const int size = (int)signal.size();
				if ((int)window.size() != size)
				{
					window.resize(size);
					const double taper = size * 0.25;
					for (int i = 0; i < size; i++)
					{
						const double edge = i < size - 1 - i ? i : size - 1 - i;
						window[i] = edge >= taper ? 1.0 : 0.5 - 0.5 * std::cos(3.14159265358979323846 * edge / taper);
					}
				}
				windowed.resize(size);
				for (int i = 0; i < size; i++) windowed[i] = signal[i] * window[i];

				double correlation[FLAC_LPC_ORDER + 1];
				for (int lag = 0; lag <= FLAC_LPC_ORDER; lag++)
				{
					double sum = 0;
					for (int i = lag; i < size; i++) sum += windowed[i] * windowed[i - lag];
					correlation[lag] = sum;
				}
				if (correlation[0] <= 0) return;

				double coefficients[FLAC_LPC_ORDER] = {0};
				double levels[FLAC_LPC_ORDER][FLAC_LPC_ORDER];
				double error = correlation[0];
				int order = 0;
				double cheapest = 1e300;
				for (int i = 0; i < FLAC_LPC_ORDER; i++)
				{
					double reflection = -correlation[i + 1];
					for (int j = 0; j < i; j++) reflection -= coefficients[j] * correlation[i - j];
					if (error <= 0) break;
					reflection /= error;
					coefficients[i] = reflection;
					for (int j = 0; j < i / 2; j++)
					{
						const double swap = coefficients[j];
						coefficients[j] += reflection * coefficients[i - 1 - j];
						coefficients[i - 1 - j] += reflection * swap;
					}
					if (i & 1) coefficients[i / 2] += coefficients[i / 2] * reflection;
					error *= 1.0 - reflection * reflection;
					for (int j = 0; j <= i; j++) levels[i][j] = -coefficients[j];
					const double perSample = error > 0 ? 0.5 * std::log2(error * 0.5 / size + 1e-9) : 0;
					const double cost = (perSample > 0 ? perSample : 0) * (size - i - 1) + (double)(i + 1) * (depth + FLAC_LPC_PRECISION);
					if (cost < cheapest)
					{
						cheapest = cost;
						order = i + 1;
					}
				}
				if (order == 0) return;

				double largest = 0;
				for (int i = 0; i < order; i++) largest = (std::max)(largest, std::fabs(levels[order - 1][i]));
				if (largest <= 0) return;
				int exponent = 0;
				std::frexp(largest, &exponent);
				int shift = FLAC_LPC_PRECISION - 1 - exponent;
				if (shift > 15) shift = 15;
				if (shift < 0) return;
				const int limit = 1 << (FLAC_LPC_PRECISION - 1);
				double carry = 0;
				for (int i = 0; i < order; i++)
				{
					carry += levels[order - 1][i] * (1 << shift);
					int value = (int)std::floor(carry + 0.5);
					if (value >= limit) value = limit - 1;
					if (value < -limit) value = -limit;
					candidate.coefficients[i] = value;
					carry -= value;
				}

				candidate.kind = 3;
				candidate.order = order;
				candidate.shift = shift;
				candidate.residual.resize(size - order);
				for (int i = order; i < size; i++)
				{
					ma_int64 sum = 0;
					for (int j = 0; j < order; j++) sum += (ma_int64)candidate.coefficients[j] * signal[i - 1 - j];
					const ma_int64 value = signal[i] - (sum >> shift);
					if (value > 1073741823 || value < -1073741823) return;
					candidate.residual[i - order] = (ma_int32)value;
				}
				planResidual(candidate.residual, order, candidate.coding);
				candidate.bits = 8 + (ma_uint64)order * (depth + FLAC_LPC_PRECISION) + 9 + candidate.coding.bits;
				if (candidate.bits < best.bits) std::swap(best, candidate);
			}

			void writeSubframe(const std::vector<ma_int32>& signal, int depth, const FlacSubframe& plan)
			{
				output.put(plan.kind == 0 ? 0 : plan.kind == 1 ? 2 : plan.kind == 2 ? (8 | plan.order) << 1 : (32 | (plan.order - 1)) << 1, 8);
				if (plan.kind == 0)
				{
					output.putSigned(signal[0], depth);
					return;
				}
				if (plan.kind == 1)
				{
					for (size_t i = 0; i < signal.size(); i++) output.putSigned(signal[i], depth);
					return;
				}
				for (int i = 0; i < plan.order; i++) output.putSigned(signal[i], depth);
				if (plan.kind == 3)
				{
					output.put(FLAC_LPC_PRECISION - 1, 4);
					output.putSigned(plan.shift, 5);
					for (int i = 0; i < plan.order; i++) output.putSigned(plan.coefficients[i], FLAC_LPC_PRECISION);
				}
				output.put(0, 2);
				output.put(plan.coding.partitionOrder, 4);
				const int length = (int)signal.size() >> plan.coding.partitionOrder;
				size_t at = 0;
				for (int part = 0; part < 1 << plan.coding.partitionOrder; part++)
				{
					const int parameter = plan.coding.parameters[part];
					output.put(parameter, 4);
					const size_t end = (size_t)length * (part + 1) - plan.order;
					for (; at < end; at++)
					{
						const ma_uint32 value = ((ma_uint32)plan.residual[at] << 1) ^ (ma_uint32)(plan.residual[at] >> 31);
						output.putUnary(value >> parameter);
						output.put(value, parameter);
					}
				}
			}

			void flush()
			{
				const int size = (int)(pending.size() / channels);
				raw.resize(pending.size() * 2);
				for (size_t i = 0; i < pending.size(); i++)
				{
					raw[i * 2] = (unsigned char)(pending[i] & 255);
					raw[i * 2 + 1] = (unsigned char)((pending[i] >> 8) & 255);
				}
				digest.add(raw.data(), raw.size());

				for (ma_uint32 channel = 0; channel < channels; channel++)
				{
					signals[channel].resize(size);
					for (int i = 0; i < size; i++) signals[channel][i] = pending[(size_t)i * channels + channel];
					planSubframe(signals[channel], 16, planned[channel]);
				}

				int assignment = (int)channels - 1;
				if (channels == 2)
				{
					middle.resize(size);
					side.resize(size);
					for (int i = 0; i < size; i++)
					{
						middle[i] = (signals[0][i] + signals[1][i]) >> 1;
						side[i] = signals[0][i] - signals[1][i];
					}
					planSubframe(middle, 16, plannedMiddle);
					planSubframe(side, 17, plannedSide);
					ma_uint64 cheapest = planned[0].bits + planned[1].bits;
					const ma_uint64 options[3] = {planned[0].bits + plannedSide.bits, plannedSide.bits + planned[1].bits, plannedMiddle.bits + plannedSide.bits};
					for (int i = 0; i < 3; i++)
					{
						if (options[i] >= cheapest) continue;
						cheapest = options[i];
						assignment = 8 + i;
					}
				}

				int rateCode = 0;
				const ma_uint32 rates[12] = {0, 88200, 176400, 192000, 8000, 16000, 22050, 24000, 32000, 44100, 48000, 96000};
				for (int i = 1; i < 12; i++) if (rates[i] == sampleRate) rateCode = i;

				output.clear();
				output.put(0xFFF8, 16);
				output.put(size == FLAC_BLOCK ? 12 : 7, 4);
				output.put(rateCode, 4);
				output.put(assignment, 4);
				output.put(4, 3);
				output.put(0, 1);
				putNumber(frameNumber);
				if (size != FLAC_BLOCK) output.put(size - 1, 16);
				output.put(crc(output.bytes.data(), output.bytes.size(), 0x07, 8), 8);

				if (assignment == 8 || assignment < 8) writeSubframe(signals[0], 16, planned[0]);
				if (assignment == 8 || assignment == 9) writeSubframe(side, 17, plannedSide);
				if (assignment == 9) writeSubframe(signals[1], 16, planned[1]);
				if (assignment == 10)
				{
					writeSubframe(middle, 16, plannedMiddle);
					writeSubframe(side, 17, plannedSide);
				}
				if (assignment < 8) for (ma_uint32 channel = 1; channel < channels; channel++) writeSubframe(signals[channel], 16, planned[channel]);

				output.align();
				output.put(crc(output.bytes.data(), output.bytes.size(), 0x8005, 16), 16);

				const ma_uint32 length = (ma_uint32)output.bytes.size();
				if (fwrite(output.bytes.data(), 1, length, file) != length) failed = true;
				smallestFrame = smallestFrame == 0 || length < smallestFrame ? length : smallestFrame;
				largestFrame = length > largestFrame ? length : largestFrame;
				totalFrames += size;
				frameNumber++;
				pending.clear();
			}

			void putNumber(ma_uint32 value)
			{
				if (value < 0x80)
				{
					output.put(value, 8);
					return;
				}
				int extra = 1;
				while (extra < 5 && value >> (extra * 5 + 6)) extra++;
				output.put(((0xFF00u >> (extra + 1)) & 0xFF) | (value >> (extra * 6)), 8);
				for (int i = extra - 1; i >= 0; i--) output.put(0x80 | ((value >> (i * 6)) & 0x3F), 8);
			}
	};

	class AudioWriter
	{
		public:
			bool open(const char* path, ma_uint32 channels, ma_uint32 sampleRate)
			{
				const size_t length = strlen(path);
				useFlac = length > 5 && path[length - 5] == '.' && tolower((unsigned char)path[length - 4]) == 'f' && tolower((unsigned char)path[length - 3]) == 'l'
					&& tolower((unsigned char)path[length - 2]) == 'a' && tolower((unsigned char)path[length - 1]) == 'c';
				if (useFlac) return flac.open(path, channels, sampleRate);
				ma_encoder_config config = ma_encoder_config_init(ma_encoding_format_wav, ma_format_s16, channels, sampleRate);
				return ma_encoder_init_file(path, &config, &wav) == MA_SUCCESS;
			}

			ma_uint64 write(const ma_int16* samples, ma_uint64 frames)
			{
				if (useFlac) return flac.write(samples, frames);
				ma_uint64 written = 0;
				ma_encoder_write_pcm_frames(&wav, samples, frames, &written);
				return written;
			}

			void close()
			{
				if (useFlac) flac.close();
				else ma_encoder_uninit(&wav);
			}

		private:
			bool useFlac = false;
			ma_encoder wav;
			FlacWriter flac;
	};
}
