package miniaudio;

import haxe.io.Bytes;

class MiniAudioSound
{
	public var id(default, null):Int = -1;
	public var valid(get, never):Bool;
	public var playing(get, never):Bool;
	public var volume(get, set):Float;
	public var pan(default, set):Float = 0;
	public var pitch(default, set):Float = 1;
	public var looping(get, set):Bool;
	public var time(get, set):Float;
	public var length(get, never):Float;
	public var peak(get, never):Float;
	public var finished(get, never):Bool;
	public var rms(get, never):Float;
	public var sampleRate(get, never):Int;
	public var channels(get, never):Int;
	public var group(default, null):MiniAudioGroup;
	public var voices(get, never):Int;
	public var maxVoices(default, set):Int = 8;
	public var onComplete:Void->Void;
	public var frequency(default, set):Float = 0;
	public var amplitude(default, set):Float = 0;

	/**
	 * Whether the sound is placed in 3D space with `setPosition()`.
	 */
	public var spatial(get, set):Bool;

	/**
	 * Whether the position is relative to the listener instead of the world.
	 */
	public var relative(default, set):Bool = false;

	public var doppler(default, set):Float = 1;

	/**
	 * Playback speed, from `0.25` to `4`. With `preservePitch` the tone stays the same.
	 */
	public var speed(default, set):Float = 1;

	/**
	 * Bytes this sound uses: decoded audio, compressed data kept in memory or its stream buffers.
	 */
	public var memoryBytes(get, never):Float;

	/**
	 * Whether this sound is decoded while it plays instead of kept decoded in memory.
	 */
	public var streamed(get, never):Bool;

	/**
	 * The position that is being heard right now, `time` minus what is still in the output buffer.
	 */
	public var heardTime(get, never):Float;

	/**
	 * Whether changing `speed` keeps the tone (time stretching) instead of making it higher or lower.
	 */
	public var preservePitch(default, set):Bool = true;

	/**
	 * Moves the tone up or down in semitones without changing the speed, from `-24` to `24`.
	 */
	public var pitchShift(default, set):Float = 0;

	/**
	 * How far behind the sound you hear is while time stretching or pitch shifting, in milliseconds. `time` already accounts for it.
	 */
	public var stretchLatency(get, never):Float;

	public var cueCount(get, never):Int;
	public var progress(get, never):Float;
	public var remaining(get, never):Float;

	var completeArmed:Bool = false;
	var cues:Array<MiniAudioCue> = [];
	var lastCueTime:Float = -1;

	function new(id:Int)
	{
		this.id = id;
	}

	public static function fromFile(path:String, stream:Bool = false, ?group:MiniAudioGroup):MiniAudioSound
	{
		#if cpp
		if (path == null || !MiniAudio.init()) return null;
		var id:Int = MiniAudioNative.soundLoadFileEx(untyped __cpp__('{0}.utf8_str()', path), MiniAudio.shouldStream(path, stream), group != null ? group.id : -1);
		return wrap(id, group);
		#else
		return null;
		#end
	}

	public static function fromBytes(bytes:Bytes, ?group:MiniAudioGroup):MiniAudioSound
	{
		#if cpp
		if (bytes == null || bytes.length < 1 || !MiniAudio.init()) return null;
		var id:Int = MiniAudioNative.soundLoadMemoryEx(cpp.Pointer.arrayElem(bytes.getData(), 0).constRaw, bytes.length, group != null ? group.id : -1);
		return wrap(id, group);
		#else
		return null;
		#end
	}

	/**
	 * Plays raw interleaved PCM (8, 16, 24 bit integer or 32 bit float) without a file header.
	 */
	public static function fromPcm(bytes:Bytes, bitsPerSample:Int = 16, channels:Int = 2, sampleRate:Int = 44100, ?group:MiniAudioGroup, offset:Int = 0, ?length:Int):MiniAudioSound
	{
		#if cpp
		if (bytes == null || !MiniAudio.init()) return null;
		var size:Int = length != null ? length : bytes.length - offset;
		if (offset < 0 || size <= 0 || offset + size > bytes.length) return null;
		var id:Int = MiniAudioNative.soundLoadPcm(cpp.Pointer.arrayElem(bytes.getData(), offset).constRaw, size, bitsPerSample, channels, sampleRate, group != null ? group.id : -1);
		return wrap(id, group);
		#else
		return null;
		#end
	}

	/**
	 * Decodes a file on a background thread, so big songs load without freezing the game.
	 */
	public static inline function loadAsync(path:String, onLoad:MiniAudioSound->Void, ?group:MiniAudioGroup):MiniAudioLoad
	{
		return MiniAudioLoad.file(path, onLoad, group);
	}

	public static inline function loadBytesAsync(bytes:Bytes, onLoad:MiniAudioSound->Void, ?group:MiniAudioGroup):MiniAudioLoad
	{
		return MiniAudioLoad.bytes(bytes, onLoad, group);
	}

	public static inline function loadAssetAsync(key:String, onLoad:MiniAudioSound->Void, ?group:MiniAudioGroup):MiniAudioLoad
	{
		return MiniAudioLoad.asset(key, onLoad, group);
	}

	public static function decoded(bytes:Bytes, ?group:MiniAudioGroup):MiniAudioSound
	{
		#if cpp
		if (bytes == null || bytes.length < 1 || !MiniAudio.init()) return null;
		var id:Int = MiniAudioNative.soundLoadMemoryDecoded(cpp.Pointer.arrayElem(bytes.getData(), 0).constRaw, bytes.length, group != null ? group.id : -1);
		return wrap(id, group);
		#else
		return null;
		#end
	}

	public static function decodedAsset(key:String, ?group:MiniAudioGroup):MiniAudioSound
	{
		#if sys
		if (sys.FileSystem.exists(key)) return decoded(sys.io.File.getBytes(key), group);
		#end
		#if openfl
		if (openfl.utils.Assets.exists(key)) return decoded(openfl.utils.Assets.getBytes(key), group);
		#elseif lime
		if (lime.utils.Assets.exists(key)) return decoded(lime.utils.Assets.getBytes(key), group);
		#end
		return null;
	}

	public static function tone(frequency:Float = 440, wave:MiniAudioWave = SINE, amplitude:Float = 0.5, ?group:MiniAudioGroup):MiniAudioSound
	{
		#if cpp
		if (!MiniAudio.init()) return null;
		var sound:MiniAudioSound = wrap(MiniAudioNative.soundCreateTone(wave, frequency, amplitude, group != null ? group.id : -1), group);
		if (sound != null)
		{
			@:bypassAccessor sound.frequency = frequency;
			@:bypassAccessor sound.amplitude = amplitude;
		}
		return sound;
		#else
		return null;
		#end
	}

	public static function noise(type:MiniAudioNoise = WHITE, amplitude:Float = 0.3, ?group:MiniAudioGroup):MiniAudioSound
	{
		#if cpp
		if (!MiniAudio.init()) return null;
		var sound:MiniAudioSound = wrap(MiniAudioNative.soundCreateNoise(type, amplitude, group != null ? group.id : -1), group);
		if (sound != null) @:bypassAccessor sound.amplitude = amplitude;
		return sound;
		#else
		return null;
		#end
	}

	/**
	 * Places the sound in 3D space and turns on `spatial`.
	 */
	public function setPosition(x:Float, y:Float, z:Float):MiniAudioSound
	{
		#if cpp
		if (!spatial) spatial = true;
		MiniAudioNative.soundSetPosition(id, x, y, z);
		#end
		return this;
	}

	public function setVelocity(x:Float, y:Float, z:Float):MiniAudioSound
	{
		#if cpp
		MiniAudioNative.soundSetVelocity(id, x, y, z);
		#end
		return this;
	}

	/**
	 * Sets how the volume drops with distance.
	 *
	 * @param minDistance The distance where the volume starts to drop.
	 * @param maxDistance The distance where it stops dropping, `0` for none.
	 */
	public function setDistance(model:MiniAudioAttenuation = INVERSE, minDistance:Float = 1, maxDistance:Float = 0, rolloff:Float = 1):MiniAudioSound
	{
		#if cpp
		MiniAudioNative.soundSetDistance(id, model, minDistance, maxDistance, rolloff);
		#end
		return this;
	}

	public function playAt(engineTime:Float):MiniAudioSound
	{
		#if cpp
		if (valid && MiniAudioNative.soundPlayAt(id, engineTime)) armComplete();
		#end
		return this;
	}

	public function stopAt(engineTime:Float, fadeMilliseconds:Float = 0):MiniAudioSound
	{
		#if cpp
		if (valid) MiniAudioNative.soundStopAt(id, engineTime, fadeMilliseconds);
		#end
		return this;
	}

	public function beep(milliseconds:Float, delay:Float = 0):MiniAudioSound
	{
		var start:Float = MiniAudio.time + (delay > 0 ? delay : 0);
		playAt(start);
		return stopAt(start + milliseconds, milliseconds > 20 ? 5 : 0);
	}

	function set_frequency(value:Float):Float
	{
		#if cpp
		if (valid && value > 0) MiniAudioNative.soundSetToneFrequency(id, value);
		#end
		return frequency = value;
	}

	function set_amplitude(value:Float):Float
	{
		#if cpp
		if (valid) MiniAudioNative.soundSetToneAmplitude(id, value);
		#end
		return amplitude = value;
	}

	public function playOneShot(volume:Float = 1, pitch:Float = 1, pan:Float = 0, ?group:MiniAudioGroup):Bool
	{
		#if cpp
		if (!valid) return false;
		return MiniAudioNative.soundPlayOneShot(id, volume, pitch, pan, group != null ? group.id : -1) >= 0;
		#else
		return false;
		#end
	}

	public function stopVoices():Void
	{
		#if cpp
		if (valid) MiniAudioNative.soundStopVoices(id);
		#end
	}

	function get_voices():Int
	{
		#if cpp
		return valid ? MiniAudioNative.soundVoices(id) : 0;
		#else
		return 0;
		#end
	}

	function set_maxVoices(value:Int):Int
	{
		maxVoices = value < 1 ? 1 : value;
		#if cpp
		if (valid) MiniAudioNative.soundSetMaxVoices(id, maxVoices);
		#end
		return maxVoices;
	}

	@:allow(miniaudio.MiniAudio)
	function checkComplete():Bool
	{
		if (!valid) return false;
		if (cues.length > 0) updateCues();
		if (completeArmed && !looping && !playing)
		{
			completeArmed = false;
			var callback:Void->Void = onComplete;
			if (callback != null) callback();
		}
		return valid && (completeArmed || cues.length > 0);
	}

	function armComplete():Void
	{
		if (onComplete != null) completeArmed = true;
		if (completeArmed || cues.length > 0) MiniAudio.track(this);
	}

	public function addCue(time:Float, callback:Void->Void, ?name:String, once:Bool = false):MiniAudioSound
	{
		if (callback == null) return this;
		var cue:MiniAudioCue = {time: time, callback: callback, name: name, once: once};
		var index:Int = 0;
		while (index < cues.length && cues[index].time <= time)
			index++;
		cues.insert(index, cue);
		if (valid) MiniAudio.track(this);
		return this;
	}

	public function removeCue(name:String):Bool
	{
		var removed:Bool = false;
		var i:Int = cues.length;
		while (i-- > 0)
		{
			if (cues[i].name == name)
			{
				cues.splice(i, 1);
				removed = true;
			}
		}
		return removed;
	}

	public function hasCue(name:String):Bool
	{
		for (cue in cues)
			if (cue.name == name) return true;
		return false;
	}

	public function clearCues():Void
	{
		cues = [];
		lastCueTime = -1;
	}

	function updateCues():Void
	{
		var now:Float = time;
		if (!playing)
		{
			lastCueTime = now - 0.001;
			return;
		}
		if (lastCueTime < 0)
		{
			fireCues(-1, now);
		}
		else if (now < lastCueTime)
		{
			if (looping && lastCueTime - now > length * 0.5)
			{
				fireCues(lastCueTime, Math.POSITIVE_INFINITY);
				fireCues(-1, now);
			}
		}
		else
		{
			fireCues(lastCueTime, now);
		}
		lastCueTime = now;
	}

	function fireCues(from:Float, to:Float):Void
	{
		var due:Array<MiniAudioCue> = [];
		for (cue in cues)
			if (cue.time > from && cue.time <= to) due.push(cue);
		for (cue in due)
		{
			if (cue.once) cues.remove(cue);
			cue.callback();
		}
	}

	public function pause():MiniAudioSound
	{
		return stop();
	}

	public function resume():MiniAudioSound
	{
		return play();
	}

	public function restart():MiniAudioSound
	{
		time = 0;
		lastCueTime = -1;
		return play();
	}

	public function crossfade(next:MiniAudioSound, milliseconds:Float, volume:Float = 1):MiniAudioSound
	{
		fadeOut(milliseconds);
		if (next != null) next.fadeIn(milliseconds, volume);
		return next;
	}

	function get_cueCount():Int
	{
		return cues.length;
	}

	function get_progress():Float
	{
		var total:Float = length;
		return total > 0 ? Math.min(1, time / total) : 0;
	}

	function get_remaining():Float
	{
		return Math.max(0, length - time);
	}

	@:allow(miniaudio)
	static function wrap(id:Int, group:MiniAudioGroup):MiniAudioSound
	{
		if (id < 0) return null;
		var sound:MiniAudioSound = new MiniAudioSound(id);
		sound.group = group;
		return sound;
	}

	public function clone(?group:MiniAudioGroup):MiniAudioSound
	{
		#if cpp
		if (!valid) return null;
		var target:MiniAudioGroup = group != null ? group : this.group;
		return wrap(MiniAudioNative.soundClone(id, target != null ? target.id : -1), target);
		#else
		return null;
		#end
	}

	public static function fromAsset(key:String, stream:Bool = false, ?group:MiniAudioGroup):MiniAudioSound
	{
		#if sys
		if (sys.FileSystem.exists(key)) return MiniAudio.shouldStream(key, stream) ? fromFile(key, true, group) : fromBytes(sys.io.File.getBytes(key), group);
		#end
		#if openfl
		if (openfl.utils.Assets.exists(key)) return fromBytes(openfl.utils.Assets.getBytes(key), group);
		#elseif lime
		if (lime.utils.Assets.exists(key)) return fromBytes(lime.utils.Assets.getBytes(key), group);
		#end
		return null;
	}

	public function setLoopPoints(start:Float, end:Float = -1):Bool
	{
		#if cpp
		return valid && MiniAudioNative.soundSetLoopPoints(id, start, end);
		#else
		return false;
		#end
	}

	public function play():MiniAudioSound
	{
		#if cpp
		if (valid && MiniAudioNative.soundPlay(id)) armComplete();
		#end
		return this;
	}

	public function playDelayed(milliseconds:Float):MiniAudioSound
	{
		#if cpp
		if (valid && MiniAudioNative.soundPlayDelayed(id, milliseconds)) armComplete();
		#end
		return this;
	}

	public function fade(from:Float, to:Float, milliseconds:Float):MiniAudioSound
	{
		#if cpp
		if (valid) MiniAudioNative.soundFade(id, from, to, milliseconds);
		#end
		return this;
	}

	public function fadeIn(milliseconds:Float, to:Float = 1):MiniAudioSound
	{
		play();
		return fade(0, to, milliseconds);
	}

	public function fadeOut(milliseconds:Float):MiniAudioSound
	{
		#if cpp
		if (valid) MiniAudioNative.soundStopFade(id, milliseconds);
		#end
		return this;
	}

	public function stop():MiniAudioSound
	{
		#if cpp
		if (valid) MiniAudioNative.soundStop(id);
		#end
		return this;
	}

	public function destroy():Void
	{
		completeArmed = false;
		onComplete = null;
		cues = [];
		#if cpp
		if (valid) MiniAudioNative.soundRelease(id);
		#end
		id = -1;
		group = null;
	}

	inline function get_valid():Bool
		return id > -1;

	function get_playing():Bool
	{
		#if cpp
		return valid && MiniAudioNative.soundIsPlaying(id);
		#else
		return false;
		#end
	}

	function get_volume():Float
	{
		#if cpp
		return valid ? MiniAudioNative.soundGetVolume(id) : 0;
		#else
		return 0;
		#end
	}

	function set_volume(value:Float):Float
	{
		#if cpp
		if (valid) MiniAudioNative.soundSetVolume(id, value);
		#end
		return value;
	}

	function set_pan(value:Float):Float
	{
		#if cpp
		if (valid) MiniAudioNative.soundSetPan(id, value);
		#end
		return pan = value;
	}

	function set_pitch(value:Float):Float
	{
		#if cpp
		if (valid) MiniAudioNative.soundSetPitch(id, value);
		#end
		return pitch = value;
	}

	function get_looping():Bool
	{
		#if cpp
		return valid && MiniAudioNative.soundIsLooping(id);
		#else
		return false;
		#end
	}

	function set_looping(value:Bool):Bool
	{
		#if cpp
		if (valid) MiniAudioNative.soundSetLooping(id, value);
		#end
		return value;
	}

	function get_time():Float
	{
		#if cpp
		return valid ? MiniAudioNative.soundGetTime(id) : 0;
		#else
		return 0;
		#end
	}

	function set_time(value:Float):Float
	{
		#if cpp
		if (valid) MiniAudioNative.soundSeek(id, value);
		#end
		return value;
	}

	function get_length():Float
	{
		#if cpp
		return valid ? MiniAudioNative.soundGetLength(id) : 0;
		#else
		return 0;
		#end
	}

	function get_peak():Float
	{
		#if cpp
		return valid ? MiniAudioNative.soundGetPeak(id) : 0;
		#else
		return 0;
		#end
	}

	function get_rms():Float
	{
		#if cpp
		return valid ? MiniAudioNative.soundGetRms(id) : 0;
		#else
		return 0;
		#end
	}

	function get_sampleRate():Int
	{
		#if cpp
		return valid ? MiniAudioNative.soundSampleRate(id) : 0;
		#else
		return 0;
		#end
	}

	function get_channels():Int
	{
		#if cpp
		return valid ? MiniAudioNative.soundChannels(id) : 0;
		#else
		return 0;
		#end
	}

	function get_finished():Bool
	{
		#if cpp
		return !valid || MiniAudioNative.soundAtEnd(id);
		#else
		return true;
		#end
	}

	function get_spatial():Bool
	{
		#if cpp
		return MiniAudioNative.soundIsSpatial(id);
		#else
		return false;
		#end
	}

	function set_spatial(value:Bool):Bool
	{
		#if cpp
		MiniAudioNative.soundSetSpatial(id, value);
		#end
		return value;
	}

	function set_relative(value:Bool):Bool
	{
		relative = value;
		#if cpp
		MiniAudioNative.soundSetRelative(id, value);
		#end
		return value;
	}

	function set_speed(value:Float):Float
	{
		speed = value < 0.25 ? 0.25 : (value > 4 ? 4 : value);
		#if cpp
		if (valid) MiniAudioNative.soundSetSpeed(id, speed, preservePitch);
		#end
		return speed;
	}

	function set_preservePitch(value:Bool):Bool
	{
		preservePitch = value;
		#if cpp
		if (valid) MiniAudioNative.soundSetSpeed(id, speed, preservePitch);
		#end
		return value;
	}

	function set_pitchShift(value:Float):Float
	{
		pitchShift = value < -24 ? -24 : (value > 24 ? 24 : value);
		#if cpp
		if (valid) MiniAudioNative.soundSetPitchShift(id, pitchShift);
		#end
		return pitchShift;
	}

	function get_stretchLatency():Float
	{
		#if cpp
		return valid ? MiniAudioNative.soundGetStretchLatency(id) : 0;
		#else
		return 0;
		#end
	}

	function set_doppler(value:Float):Float
	{
		doppler = value < 0 ? 0 : value;
		#if cpp
		MiniAudioNative.soundSetDoppler(id, doppler);
		#end
		return doppler;
	}

	function get_memoryBytes():Float
	{
		#if cpp
		return valid ? MiniAudioNative.soundMemoryBytes(id) : 0;
		#else
		return 0;
		#end
	}

	function get_streamed():Bool
	{
		#if cpp
		return valid && MiniAudioNative.soundIsStreamed(id);
		#else
		return false;
		#end
	}

	function get_heardTime():Float
	{
		final ahead:Float = Math.max(0, MiniAudio.time - MiniAudio.outputTime);
		return Math.max(0, time - ahead * pitch * speed);
	}
}
