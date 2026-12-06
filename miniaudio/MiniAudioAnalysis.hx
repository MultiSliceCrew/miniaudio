package miniaudio;

import haxe.io.Bytes;

class MiniAudioAnalysis
{
	public var frames(default, null):Int = 0;
	public var length(default, null):Float = 0;
	public var peak(default, null):Float = 0;
	public var rms(default, null):Float = 0;
	public var loudness(default, null):Float = 0;
	public var sampleRate(default, null):Int = 0;
	public var channels(default, null):Int = 0;
	public var min(default, null):Array<Float> = [];
	public var max(default, null):Array<Float> = [];

	public var peakDb(get, never):Float;
	public var rmsDb(get, never):Float;
	public var loudnessDb(get, never):Float;
	public var crestDb(get, never):Float;
	public var clipping(get, never):Bool;

	function new() {}

	public static function file(path:String, points:Int = 512):Null<MiniAudioAnalysis>
	{
		#if cpp
		if (path == null) return null;
		var result:MiniAudioAnalysis = new MiniAudioAnalysis();
		var lows:Array<cpp.Float32> = result.buffer(points);
		var highs:Array<cpp.Float32> = result.buffer(points);
		var stats:Array<Float> = [for (_ in 0...6) 0.0];
		var count:Int = MiniAudioNative.fileAnalyze(path, pointer(lows), pointer(highs), points, cpp.Pointer.ofArray(stats).raw);
		if (count < 0) return null;
		result.fill(count, stats, lows, highs);
		return result;
		#else
		return null;
		#end
	}

	public static function encoded(bytes:Bytes, points:Int = 512):Null<MiniAudioAnalysis>
	{
		#if cpp
		if (bytes == null || bytes.length == 0) return null;
		var result:MiniAudioAnalysis = new MiniAudioAnalysis();
		var lows:Array<cpp.Float32> = result.buffer(points);
		var highs:Array<cpp.Float32> = result.buffer(points);
		var stats:Array<Float> = [for (_ in 0...6) 0.0];
		var data = cpp.Pointer.arrayElem(bytes.getData(), 0).constRaw;
		var count:Int = MiniAudioNative.memoryAnalyze(data, bytes.length, pointer(lows), pointer(highs), points, cpp.Pointer.ofArray(stats).raw);
		if (count < 0) return null;
		result.fill(count, stats, lows, highs);
		return result;
		#else
		return null;
		#end
	}

	public static function pcm(bytes:Bytes, bitsPerSample:Int, channels:Int, sampleRate:Int, points:Int = 512, offset:Int = 0, ?length:Int):Null<MiniAudioAnalysis>
	{
		if (bytes == null || channels <= 0 || bitsPerSample <= 0) return null;
		var size:Int = length != null ? length : bytes.length - offset;
		if (offset < 0 || size <= 0 || offset + size > bytes.length) return null;
		var result:MiniAudioAnalysis = new MiniAudioAnalysis();
		#if cpp
		var lows:Array<cpp.Float32> = result.buffer(points);
		var highs:Array<cpp.Float32> = result.buffer(points);
		var stats:Array<Float> = [for (_ in 0...6) 0.0];
		var data = cpp.Pointer.arrayElem(bytes.getData(), offset).constRaw;
		var count:Int = MiniAudioNative.bufferAnalyze(data, size, bitsPerSample, channels, sampleRate, pointer(lows), pointer(highs), points, cpp.Pointer.ofArray(stats).raw);
		result.fill(count, stats, lows, highs);
		#else
		result.software(bytes, offset, size, bitsPerSample, channels, sampleRate, points);
		#end
		return result;
	}

	public function gainTo(targetDb:Float = -14, maxGainDb:Float = 12, peakCeilingDb:Float = -1):Float
	{
		if (loudness <= 0) return 1;
		var gainDb:Float = Math.min(targetDb - loudnessDb, maxGainDb);
		if (peak > 0) gainDb = Math.min(gainDb, peakCeilingDb - peakDb);
		return Math.pow(10, gainDb / 20);
	}

	public function toString():String
	{
		return 'length ${Math.round(length)}ms, peak ${round(peakDb)}dB, rms ${round(rmsDb)}dB, loudness ${round(loudnessDb)}dB, ${sampleRate}Hz x$channels';
	}

	#if cpp
	static inline function pointer(array:Array<cpp.Float32>):cpp.RawPointer<cpp.Float32>
	{
		return array.length > 0 ? cpp.Pointer.ofArray(array).raw : null;
	}
	#end

	function buffer(points:Int):Array<#if cpp cpp.Float32 #else Float #end>
	{
		return [for (_ in 0...(points > 0 ? points : 0)) 0.0];
	}

	function fill(count:Int, stats:Array<Float>, lows:Array<#if cpp cpp.Float32 #else Float #end>, highs:Array<#if cpp cpp.Float32 #else Float #end>):Void
	{
		frames = count;
		length = stats[0];
		peak = stats[1];
		rms = stats[2];
		sampleRate = Std.int(stats[3]);
		channels = Std.int(stats[4]);
		loudness = stats[5];
		min = [for (value in lows) value];
		max = [for (value in highs) value];
	}

	function software(bytes:Bytes, offset:Int, size:Int, bits:Int, channelCount:Int, rate:Int, points:Int):Void
	{
		var bytesPerSample:Int = Std.int(bits / 8);
		var total:Int = Std.int(size / (bytesPerSample * channelCount));
		var mono:Array<Float> = [];
		var sum:Float = 0;
		for (frame in 0...total)
		{
			var value:Float = 0;
			for (c in 0...channelCount)
			{
				var sample:Float = read(bytes, offset + (frame * channelCount + c) * bytesPerSample, bits);
				if (Math.abs(sample) > peak) peak = Math.abs(sample);
				sum += sample * sample / channelCount;
				value += sample;
			}
			mono.push(value / channelCount);
		}
		frames = total;
		sampleRate = rate;
		channels = channelCount;
		length = rate > 0 ? total * 1000 / rate : 0;
		rms = total > 0 ? Math.sqrt(sum / total) : 0;
		var window:Int = rate > 0 ? Std.int(rate * 0.4) : 4096;
		var gated:Float = 0;
		var gatedFrames:Float = 0;
		var start:Int = 0;
		while (start < total)
		{
			var end:Int = Std.int(Math.min(total, start + window));
			var part:Float = 0;
			for (i in start...end)
				part += mono[i] * mono[i];
			if (part / (end - start) > 1e-7)
			{
				gated += part;
				gatedFrames += end - start;
			}
			start = end;
		}
		loudness = gatedFrames > 0 ? Math.sqrt(gated / gatedFrames) : 0;
		min = [];
		max = [];
		for (i in 0...points)
		{
			var from:Int = Std.int(total * i / points);
			var to:Int = Std.int(Math.max(from + 1, total * (i + 1) / points));
			var low:Float = 0;
			var high:Float = 0;
			for (j in from...Std.int(Math.min(to, total)))
			{
				if (j == from || mono[j] < low) low = mono[j];
				if (j == from || mono[j] > high) high = mono[j];
			}
			min.push(low);
			max.push(high);
		}
	}

	static function read(bytes:Bytes, position:Int, bits:Int):Float
	{
		return switch (bits)
		{
			case 8: (bytes.get(position) - 128) / 128;
			case 16:
				var value:Int = bytes.getUInt16(position);
				(value >= 32768 ? value - 65536 : value) / 32768;
			case 24:
				var value:Int = bytes.get(position) | (bytes.get(position + 1) << 8) | (bytes.get(position + 2) << 16);
				(value >= 0x800000 ? value - 0x1000000 : value) / 8388608;
			case 32: bytes.getFloat(position);
			default: 0;
		}
	}

	static inline function toDb(value:Float):Float
	{
		return value > 0 ? 20 * Math.log(value) / Math.log(10) : -120;
	}

	static inline function round(value:Float):Float
	{
		return Math.round(value * 10) / 10;
	}

	function get_peakDb():Float
		return toDb(peak);

	function get_rmsDb():Float
		return toDb(rms);

	function get_loudnessDb():Float
		return toDb(loudness);

	function get_crestDb():Float
		return peakDb - rmsDb;

	function get_clipping():Bool
		return peak >= 0.999;
}
