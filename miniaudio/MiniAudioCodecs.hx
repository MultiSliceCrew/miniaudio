package miniaudio;

typedef MiniAudioFileInfo =
{
	var format:MiniAudioFormat;
	var channels:Int;
	var sampleRate:Int;
	var bits:Int;

	var length:Float;
}

class MiniAudioCodecs
{
	public static var name(get, never):String;

	public static var enabled(get, set):Bool;

	public static function supports(format:MiniAudioFormat):Bool
	{
		return switch (format)
		{
			case WAV | MP3 | FLAC | VORBIS: MiniAudio.available;
			case AIFF: native(1);
			case AAC: native(2);
			case MP4: native(3);
			case OPUS: native(4);
			case CAF: native(5);
			case WMA: native(6);
			case AMR: native(7);
			case AC3: native(8);
			case MATROSKA: native(9);
			default: false;
		}
	}

	public static function extensions():Array<String>
	{
		var result:Array<String> = ["ogg", "mp3", "wav", "flac"];
		if (supports(AIFF)) for (extension in ["aiff", "aif", "aifc"]) result.push(extension);
		if (supports(MP4)) for (extension in ["m4a", "mp4", "m4b"]) result.push(extension);
		if (supports(AAC)) result.push("aac");
		if (supports(OPUS)) result.push("opus");
		if (supports(CAF)) result.push("caf");
		if (supports(WMA)) result.push("wma");
		if (supports(AMR)) result.push("amr");
		if (supports(AC3)) result.push("ac3");
		if (supports(MATROSKA)) for (extension in ["mka", "webm"]) result.push(extension);
		return result;
	}

	public static function info(path:String):Null<MiniAudioFileInfo>
	{
		#if cpp
		var out:Array<Float> = [0.0, 0.0, 0.0, 0.0];
		if (!MiniAudioNative.codecInfo(path, cpp.Pointer.ofArray(out).raw)) return null;
		return {
			format: MiniAudioFormat.detectFile(path),
			channels: Std.int(out[0]),
			sampleRate: Std.int(out[1]),
			bits: Std.int(out[3]),
			length: out[2]
		};
		#else
		return null;
		#end
	}

	static inline function native(kind:Int):Bool
	{
		#if cpp
		return MiniAudioNative.codecSupports(kind);
		#else
		return false;
		#end
	}

	static function get_name():String
	{
		#if cpp
		return (MiniAudioNative.codecName() : String);
		#else
		return "";
		#end
	}

	static function get_enabled():Bool
	{
		#if cpp
		return MiniAudioNative.codecEnabled();
		#else
		return false;
		#end
	}

	static function set_enabled(value:Bool):Bool
	{
		#if cpp
		MiniAudioNative.codecSetEnabled(value);
		#end
		return value;
	}
}
