package miniaudio;

typedef MiniAudioStats =
{
	var backend:String;
	var device:String;
	var sampleRate:Int;
	var latency:Float;
	var period:Float;
	var exclusive:Bool;
	var compactMemory:Bool;
	var load:Float;
	var loadPeak:Float;
	var longestCallback:Float;
	var callbacks:Int;
	var overloads:Int;
	var lateCallbacks:Int;
	var voices:Int;
	var sounds:Int;
	var memoryUsed:Float;
}

/**
 * What the audio engine is doing: how busy the audio thread is, callbacks that ran too long or came late,
 * playing voices and memory. Show `text()` in a debug overlay.
 */
class MiniAudioDebug
{
	public static function stats():MiniAudioStats
	{
		#if cpp
		return {
			backend: MiniAudio.backend,
			device: MiniAudio.device,
			sampleRate: MiniAudio.ready ? MiniAudio.sampleRate() : 0,
			latency: MiniAudio.latency,
			period: MiniAudio.outputPeriod,
			exclusive: MiniAudio.exclusiveActive,
			compactMemory: MiniAudio.compactMemory,
			load: MiniAudioNative.engineLoad(),
			loadPeak: MiniAudioNative.engineLoadPeak(),
			longestCallback: MiniAudioNative.engineLongestCallback(),
			callbacks: MiniAudioNative.engineCallbacks(),
			overloads: MiniAudioNative.engineOverloads(),
			lateCallbacks: MiniAudioNative.engineLateCallbacks(),
			voices: MiniAudioNative.engineVoices(),
			sounds: MiniAudioNative.soundCount(),
			memoryUsed: MiniAudioNative.engineMemoryBytes()
		};
		#else
		return {
			backend: "",
			device: "",
			sampleRate: 0,
			latency: 0,
			period: 0,
			exclusive: false,
			compactMemory: false,
			load: 0,
			loadPeak: 0,
			longestCallback: 0,
			callbacks: 0,
			overloads: 0,
			lateCallbacks: 0,
			voices: 0,
			sounds: 0,
			memoryUsed: 0
		};
		#end
	}

	/**
	 * Clears the peaks and counters.
	 */
	public static function reset():Void
	{
		#if cpp
		MiniAudioNative.engineResetStats();
		#end
	}

	/**
	 * Ids of the sounds playing right now.
	 */
	public static function playingIds(limit:Int = 256):Array<Int>
	{
		#if cpp
		var ids:Array<Int> = [for (_ in 0...limit) 0];
		var count:Int = MiniAudioNative.soundPlayingIds(cpp.Pointer.ofArray(ids).raw, limit);
		ids.resize(count < limit ? count : limit);
		return ids;
		#else
		return [];
		#end
	}

	/**
	 * A few lines that sum up the engine, for an overlay.
	 */
	public static function text():String
	{
		var s:MiniAudioStats = stats();
		var lines:Array<String> = [];
		lines.push('${s.backend}${s.exclusive ? " exclusive" : ""} ${s.sampleRate} Hz, latency ${round(s.latency)} ms');
		lines.push('audio thread ${Math.round(s.load * 100)}% (peak ${Math.round(s.loadPeak * 100)}%, longest ${round(s.longestCallback)} ms)');
		lines.push('overloads ${s.overloads}, late ${s.lateCallbacks}, callbacks ${s.callbacks}');
		lines.push('voices ${s.voices}/${s.sounds}, memory ${megabytes(s.memoryUsed)} MB${s.compactMemory ? " compact" : ""}');
		return lines.join("\n");
	}

	static inline function round(value:Float):Float
	{
		return Math.round(value * 10) / 10;
	}

	static inline function megabytes(bytes:Float):Float
	{
		return Math.round(bytes / 1048576 * 10) / 10;
	}
}
