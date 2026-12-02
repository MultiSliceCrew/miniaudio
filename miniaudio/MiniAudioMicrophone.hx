package miniaudio;

/**
 * Listens to a microphone, shows its level and records it to a WAV file.
 * On Android and iOS the app needs the microphone permission first.
 */
class MiniAudioMicrophone
{
	public static var active(get, never):Bool;

	/**
	 * The loudest level since the last read, from `0` to `1`.
	 */
	public static var level(get, never):Float;

	/**
	 * How long the current recording is, in milliseconds.
	 */
	public static var time(get, never):Float;

	public static function devices():Array<{name:String, isDefault:Bool}>
	{
		var result:Array<{name:String, isDefault:Bool}> = [];
		#if cpp
		for (index in 0...MiniAudioNative.captureDeviceCount())
			result.push({name: cast MiniAudioNative.captureDeviceNameAt(index), isDefault: MiniAudioNative.captureDeviceIsDefault(index)});
		#end
		return result;
	}

	/**
	 * Starts listening.
	 *
	 * @param path The WAV file to record to, or `null` to only read the level.
	 * @param device The index from `devices()`, or `-1` for the default microphone.
	 */
	public static function start(?path:String, device:Int = -1, sampleRate:Int = 44100, channels:Int = 1):Bool
	{
		#if cpp
		var target:String = path == null ? "" : path;
		return MiniAudioNative.captureStart(untyped __cpp__('{0}.utf8_str()', target), device, sampleRate, channels);
		#else
		return false;
		#end
	}

	/**
	 * Stops listening.
	 *
	 * @return How long the recording is, in milliseconds.
	 */
	public static function stop():Float
	{
		#if cpp
		return MiniAudioNative.captureStop();
		#else
		return 0;
		#end
	}

	static function get_active():Bool
	{
		#if cpp
		return MiniAudioNative.captureActive();
		#else
		return false;
		#end
	}

	static function get_level():Float
	{
		#if cpp
		return MiniAudioNative.captureLevel();
		#else
		return 0;
		#end
	}

	static function get_time():Float
	{
		#if cpp
		return MiniAudioNative.captureTime();
		#else
		return 0;
		#end
	}
}
