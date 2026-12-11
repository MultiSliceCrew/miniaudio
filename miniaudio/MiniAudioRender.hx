package miniaudio;

typedef MiniAudioTrack =
{
	var path:String;
	@:optional var offset:Float;
	@:optional var volume:Float;
	@:optional var pan:Float;
}

typedef MiniAudioRenderOptions =
{
	@:optional var sampleRate:Int;
	@:optional var channels:Int;
	@:optional var length:Float;
	@:optional var normalize:Float;
	@:optional var effects:MiniAudioEffects;
}

class MiniAudioRender
{
	#if (cpp && !macro)
	static var mutex:sys.thread.Mutex = new sys.thread.Mutex();
	static var finished:Array<Void->Void> = [];
	static var polling:Bool = false;
	#end

	public static function mix(outPath:String, tracks:Array<MiniAudioTrack>, ?options:MiniAudioRenderOptions):Float
	{
		if (outPath == null || tracks == null || tracks.length == 0) return -1;
		#if cpp
		var paths:Array<String> = [];
		var offsets:Array<Float> = [];
		var volumes:Array<Float> = [];
		var pans:Array<Float> = [];
		for (track in tracks)
		{
			if (track == null || track.path == null || track.path.indexOf('\n') >= 0) return -1;
			paths.push(track.path);
			offsets.push(track.offset ?? 0);
			volumes.push(track.volume ?? 1);
			pans.push(track.pan ?? 0);
		}
		var effectsTarget:Int = options?.effects != null ? options.effects.target : -2;
		return MiniAudioNative.renderMixList(outPath, paths.join('\n'), cpp.Pointer.ofArray(offsets).raw, cpp.Pointer.ofArray(volumes).raw, cpp.Pointer.ofArray(pans).raw,
			tracks.length, options?.sampleRate ?? 44100, options?.channels ?? 2, options?.length ?? 0, options?.normalize ?? 0, effectsTarget);
		#else
		return -1;
		#end
	}

	public static function convert(inPath:String, outPath:String, sampleRate:Int = 0, channels:Int = 0):Float
	{
		#if cpp
		if (inPath == null || outPath == null) return -1;
		return MiniAudioNative.fileConvert(inPath, outPath, sampleRate, channels);
		#else
		return -1;
		#end
	}

	public static function reverse(inPath:String, outPath:String):Float
	{
		#if cpp
		if (inPath == null || outPath == null) return -1;
		return MiniAudioNative.fileReverse(inPath, outPath);
		#else
		return -1;
		#end
	}

	public static function trim(inPath:String, outPath:String, startMilliseconds:Float, endMilliseconds:Float = 0, fadeInMilliseconds:Float = 0,
			fadeOutMilliseconds:Float = 0):Float
	{
		#if cpp
		if (inPath == null || outPath == null) return -1;
		return MiniAudioNative.fileTrim(inPath, outPath, startMilliseconds, endMilliseconds, fadeInMilliseconds, fadeOutMilliseconds);
		#else
		return -1;
		#end
	}

	public static function mixAsync(outPath:String, tracks:Array<MiniAudioTrack>, ?options:MiniAudioRenderOptions, onComplete:Float->Void):Void
	{
		run(() -> mix(outPath, tracks, options), onComplete);
	}

	public static function convertAsync(inPath:String, outPath:String, sampleRate:Int = 0, channels:Int = 0, onComplete:Float->Void):Void
	{
		run(() -> convert(inPath, outPath, sampleRate, channels), onComplete);
	}

	public static function reverseAsync(inPath:String, outPath:String, onComplete:Float->Void):Void
	{
		run(() -> reverse(inPath, outPath), onComplete);
	}

	static function run(job:Void->Float, onComplete:Float->Void):Void
	{
		#if (cpp && !macro)
		sys.thread.Thread.create(function():Void
		{
			var result:Float = -1;
			try
			{
				result = job();
			}
			catch (e:Dynamic) {}
			mutex.acquire();
			finished.push(() -> if (onComplete != null) onComplete(result));
			mutex.release();
		});
		if (!polling)
		{
			polling = true;
			MiniAudio.addUpdater(poll);
		}
		#else
		var result:Float = job();
		if (onComplete != null) onComplete(result);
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
