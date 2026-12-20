package miniaudio;

typedef MiniAudioLoudness =
{
	/**
	 * Integrated loudness of the whole file in LUFS (EBU R128 / ITU-R BS.1770).
	 */
	var integrated:Float;

	/**
	 * Loudness range in LU: how much the loudness moves between quiet and loud parts.
	 */
	var range:Float;

	var shortTermMax:Float;
	var momentaryMax:Float;
	var samplePeak:Float;

	/**
	 * Peak between samples in dBTP, what a converter really outputs.
	 */
	var truePeak:Float;
}

typedef MiniAudioKey =
{
	/**
	 * Tonic from 0 (C) to 11 (B).
	 */
	var tonic:Int;

	var minor:Bool;

	/**
	 * Such as "A minor" or "F# major".
	 */
	var name:String;

	/**
	 * Camelot wheel code used by DJs, such as "8A".
	 */
	var camelot:String;

	/**
	 * Correlation with the key profile, from -1 to 1. Above 0.7 is a clear key.
	 */
	var confidence:Float;
}

typedef MiniAudioTempoInfo =
{
	var bpm:Float;

	/**
	 * How much the best tempo stands out from the others. Above 2 is a clear beat.
	 */
	var confidence:Float;

	/**
	 * Milliseconds of the first beat, within the first beat period.
	 */
	var firstBeat:Float;
}

typedef MiniAudioSilence =
{
	var start:Float;
	var end:Float;
	var length:Float;
}

/**
 * Offline analysis of music files: loudness, key, tempo and silence, plus loudness normalization
 * and silence trimming. Every function also has an async version that runs on a background thread and
 * calls back on the main thread from `MiniAudio.update()`.
 */
class MiniAudioMusic
{
	static final NOTES:Array<String> = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];
	static final CAMELOT_MAJOR:Array<Int> = [8, 3, 10, 5, 12, 7, 2, 9, 4, 11, 6, 1];
	static final CAMELOT_MINOR:Array<Int> = [5, 12, 7, 2, 9, 4, 11, 6, 1, 8, 3, 10];

	public static function loudness(path:String):Null<MiniAudioLoudness>
	{
		#if cpp
		if (path == null) return null;
		var out:Array<Float> = [for (_ in 0...6) 0.0];
		if (MiniAudioNative.musicLoudness(path, cpp.Pointer.ofArray(out).raw) != 1) return null;
		return {
			integrated: out[0],
			range: out[1],
			shortTermMax: out[2],
			momentaryMax: out[3],
			samplePeak: out[4],
			truePeak: out[5]
		};
		#else
		return null;
		#end
	}

	/**
	 * Writes a copy at `targetLufs` loudness, turned down if needed so the true peak stays under `truePeakDb`.
	 * Returns the gain applied in dB, or `null` when it failed. Streaming platforms use about -14 LUFS.
	 */
	public static function normalize(inPath:String, outPath:String, targetLufs:Float = -14, truePeakDb:Float = -1):Null<Float>
	{
		#if cpp
		if (inPath == null || outPath == null) return null;
		var gain:Float = MiniAudioNative.musicNormalize(inPath, outPath, targetLufs, truePeakDb);
		return gain <= -999 ? null : gain;
		#else
		return null;
		#end
	}

	public static function key(path:String):Null<MiniAudioKey>
	{
		#if cpp
		if (path == null) return null;
		var out:Array<Float> = [for (_ in 0...4) 0.0];
		if (MiniAudioNative.musicKey(path, cpp.Pointer.ofArray(out).raw) != 1) return null;
		var tonic:Int = Std.int(out[0]);
		var minor:Bool = out[1] == 1;
		return {
			tonic: tonic,
			minor: minor,
			name: NOTES[tonic] + (minor ? " minor" : " major"),
			camelot: (minor ? CAMELOT_MINOR[tonic] : CAMELOT_MAJOR[tonic]) + (minor ? "A" : "B"),
			confidence: out[2]
		};
		#else
		return null;
		#end
	}

	/**
	 * Finds the tempo and where the first beat falls. A track with a clear beat is accurate to about 0.1 BPM.
	 */
	public static function tempo(path:String, minBpm:Float = 60, maxBpm:Float = 220):Null<MiniAudioTempoInfo>
	{
		#if cpp
		if (path == null) return null;
		var out:Array<Float> = [for (_ in 0...3) 0.0];
		if (MiniAudioNative.musicTempo(path, minBpm, maxBpm, cpp.Pointer.ofArray(out).raw) != 1) return null;
		return {bpm: Math.round(out[0] * 100) / 100, confidence: out[1], firstBeat: out[2]};
		#else
		return null;
		#end
	}

	/**
	 * Where the sound starts and ends, ignoring anything quieter than `thresholdDb`.
	 */
	public static function silence(path:String, thresholdDb:Float = -50):Null<MiniAudioSilence>
	{
		#if cpp
		if (path == null) return null;
		var out:Array<Float> = [for (_ in 0...3) 0.0];
		if (MiniAudioNative.musicSilence(path, thresholdDb, cpp.Pointer.ofArray(out).raw) != 1) return null;
		return {start: out[0], end: out[1], length: out[2]};
		#else
		return null;
		#end
	}

	/**
	 * Writes a copy without the silence at the start and end, keeping `paddingMilliseconds` around the sound
	 * and fading the edges. Returns the new length in milliseconds, or -1.
	 */
	public static function trimSilence(inPath:String, outPath:String, thresholdDb:Float = -50, paddingMilliseconds:Float = 20,
			fadeMilliseconds:Float = 5):Float
	{
		var bounds:Null<MiniAudioSilence> = silence(inPath, thresholdDb);
		if (bounds == null || bounds.end <= bounds.start) return -1;
		var start:Float = Math.max(0, bounds.start - paddingMilliseconds);
		var end:Float = Math.min(bounds.length, bounds.end + paddingMilliseconds);
		return MiniAudioRender.trim(inPath, outPath, start, end, fadeMilliseconds, fadeMilliseconds);
	}

	public static function loudnessAsync(path:String, onDone:Null<MiniAudioLoudness>->Void):Void
	{
		run(() -> loudness(path), onDone);
	}

	public static function keyAsync(path:String, onDone:Null<MiniAudioKey>->Void):Void
	{
		run(() -> key(path), onDone);
	}

	public static function tempoAsync(path:String, onDone:Null<MiniAudioTempoInfo>->Void, minBpm:Float = 60, maxBpm:Float = 220):Void
	{
		run(() -> tempo(path, minBpm, maxBpm), onDone);
	}

	public static function normalizeAsync(inPath:String, outPath:String, onDone:Null<Float>->Void, targetLufs:Float = -14, truePeakDb:Float = -1):Void
	{
		run(() -> normalize(inPath, outPath, targetLufs, truePeakDb), onDone);
	}

	public static function trimSilenceAsync(inPath:String, outPath:String, onDone:Float->Void, thresholdDb:Float = -50):Void
	{
		run(() -> trimSilence(inPath, outPath, thresholdDb), onDone);
	}

	#if (cpp && !macro)
	static var mutex:sys.thread.Mutex = new sys.thread.Mutex();
	static var finished:Array<Void->Void> = [];
	static var polling:Bool = false;
	#end

	static function run<T>(job:Void->T, onDone:T->Void):Void
	{
		#if (cpp && !macro)
		sys.thread.Thread.create(function():Void
		{
			var result:Null<T> = null;
			try
			{
				result = job();
			}
			catch (e:Dynamic) {}
			mutex.acquire();
			finished.push(() -> if (onDone != null) onDone(result));
			mutex.release();
		});
		if (!polling)
		{
			polling = true;
			MiniAudio.addUpdater(poll);
		}
		#else
		var result:T = job();
		if (onDone != null) onDone(result);
		#end
	}

	#if (cpp && !macro)
	static function poll(elapsed:Float):Bool
	{
		mutex.acquire();
		var ready:Array<Void->Void> = finished;
		finished = [];
		mutex.release();
		for (callback in ready) callback();
		return true;
	}
	#end
}
