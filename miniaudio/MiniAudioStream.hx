package miniaudio;

import haxe.io.Bytes;

/**
 * A sound fed with PCM from code: network audio, voice chat, emulators, video decoders or generated audio.
 * Push audio while it plays; when the queue runs dry it plays silence and counts an underrun.
 */
class MiniAudioStream
{
	public var sound(default, null):MiniAudioSound;
	public var channels(default, null):Int;
	public var sampleRate(default, null):Int;
	public var valid(get, never):Bool;
	public var queued(get, never):Float;
	public var space(get, never):Float;
	public var underruns(get, never):Int;

	#if cpp
	var floats:Array<cpp.Float32> = [];
	#end

	function new(sound:MiniAudioSound, channels:Int, sampleRate:Int)
	{
		this.sound = sound;
		this.channels = channels;
		this.sampleRate = sampleRate;
	}

	/**
	 * @param bufferMilliseconds How much audio the queue can hold.
	 */
	public static function create(channels:Int = 2, sampleRate:Int = 44100, bufferMilliseconds:Float = 500, ?group:MiniAudioGroup):MiniAudioStream
	{
		#if cpp
		if (!MiniAudio.init()) return null;
		var sound:MiniAudioSound = MiniAudioSound.wrap(MiniAudioNative.streamCreate(channels, sampleRate, bufferMilliseconds, group != null ? group.id : -1), group);
		return sound != null ? new MiniAudioStream(sound, channels, sampleRate) : null;
		#else
		return null;
		#end
	}

	/**
	 * Queues interleaved PCM (8, 16, 24 bit integer or 32 bit float). Returns the frames queued, fewer when the queue is full.
	 */
	public function push(bytes:Bytes, bitsPerSample:Int = 16, offset:Int = 0, ?length:Int):Int
	{
		if (!valid || bytes == null) return 0;
		var size:Int = length != null ? length : bytes.length - offset;
		if (offset < 0 || size <= 0 || offset + size > bytes.length) return 0;
		#if cpp
		return MiniAudioNative.streamPush(sound.id, cpp.Pointer.arrayElem(bytes.getData(), offset).constRaw, size, bitsPerSample);
		#else
		return 0;
		#end
	}

	/**
	 * Queues interleaved samples from `-1` to `1`.
	 */
	public function pushSamples(samples:Array<Float>):Int
	{
		if (!valid || samples == null || samples.length < channels) return 0;
		#if cpp
		var frames:Int = Std.int(samples.length / channels);
		var count:Int = frames * channels;
		if (floats.length < count) floats.resize(count);
		for (i in 0...count)
			floats[i] = samples[i];
		return MiniAudioNative.streamPushFloat(sound.id, cpp.Pointer.ofArray(floats).constRaw, frames);
		#else
		return 0;
		#end
	}

	public function play():MiniAudioStream
	{
		if (valid) sound.play();
		return this;
	}

	public function stop():MiniAudioStream
	{
		if (valid) sound.stop();
		return this;
	}

	/**
	 * Drops everything queued.
	 */
	public function clear():Void
	{
		#if cpp
		if (valid) MiniAudioNative.streamClear(sound.id);
		#end
	}

	public function destroy():Void
	{
		if (sound != null) sound.destroy();
		sound = null;
		#if cpp
		floats = [];
		#end
	}

	inline function get_valid():Bool
		return sound != null && sound.valid;

	function get_queued():Float
	{
		#if cpp
		return valid ? MiniAudioNative.streamQueued(sound.id) : 0;
		#else
		return 0;
		#end
	}

	function get_space():Float
	{
		#if cpp
		return valid ? MiniAudioNative.streamSpace(sound.id) : 0;
		#else
		return 0;
		#end
	}

	function get_underruns():Int
	{
		#if cpp
		return valid ? MiniAudioNative.streamUnderruns(sound.id) : 0;
		#else
		return 0;
		#end
	}
}
