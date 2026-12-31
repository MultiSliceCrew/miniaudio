package miniaudio;

import haxe.io.Bytes;

class MiniAudio
{
	public static var available(get, never):Bool;
	public static var ready(get, never):Bool;
	public static var version(get, never):String;
	public static var backend(get, never):String;
	public static var device(get, never):String;
	public static var masterVolume(get, set):Float;
	public static var suspended(get, never):Bool;
	public static var time(get, never):Float;
	public static var latency(get, never):Float;
	public static var peak(get, never):Float;
	public static var soundCount(get, never):Int;
	public static var selectedDevice(get, never):Int;
	public static var recording(get, never):Bool;
	public static var recordingTime(get, never):Float;
	public static var recordingDropped(get, never):Float;
	public static var onDeviceChange:Void->Void;
	public static var autoSuspend:Bool = true;
	public static var autoUpdate:Bool = true;

	/**
	 * Decodes sounds as 16 bit at the file's own sample rate instead of 32 bit float at the engine rate,
	 * which uses half the memory or less. Set it before `init()`.
	 */
	public static var compactMemory(get, set):Bool;

	/**
	 * Files bigger than this many bytes are streamed by `MiniAudioSound.fromFile` and `fromAsset` instead
	 * of decoded into memory. `0` turns it off.
	 */
	public static var streamAboveBytes:Int = 0;

	/**
	 * Backends to try first, such as `["aaudio", "opensl"]` on Android or `["wasapi"]` on Windows.
	 * The rest are tried after them. Set it before `init()`.
	 */
	public static var backends(default, set):Array<String> = [];

	/**
	 * Asks for an exclusive output stream for lower latency (AAudio exclusive, WASAPI exclusive),
	 * falling back to a shared one. Set it before `init()`.
	 */
	public static var exclusive(get, set):Bool;

	public static var smooth(default, set):Bool = true;

	/**
	 * Converts sounds to the sample rate of the device, and changes their speed, with a windowed sinc instead of
	 * linear interpolation. Songs at 44100 Hz sound cleaner on devices at 48000 Hz, which are most phones.
	 * On by default. Set it before `init()`.
	 */
	public static var bestResampling(default, set):Bool = true;

	/**
	 * Whether the running device got the exclusive stream.
	 */
	public static var exclusiveActive(get, never):Bool;

	/**
	 * Milliseconds of audio that is being heard right now: the engine clock minus the output latency,
	 * smoothed between audio callbacks and never going back. Use it to sync visuals to sound.
	 */
	public static var outputTime(get, never):Float;

	/**
	 * Milliseconds added to `outputTime`, for a calibration offset the player picks.
	 */
	public static var outputOffset(get, set):Float;

	/**
	 * Bytes used by decoded sounds, compressed sounds in memory and stream buffers.
	 */
	public static var memoryUsed(get, never):Float;

	/**
	 * Sounds playing right now.
	 */
	public static var voices(get, never):Int;
	public static var masterEffects(default, null):MiniAudioEffects = new MiniAudioEffects(-1);

	static var trackedSounds:Array<MiniAudioSound> = [];
	static var trackedGroups:Array<MiniAudioGroup> = [];

	static var hooked:Bool = false;
	static var delayed:Array<{id:Int, time:Float, callback:Void->Void}> = [];
	static var nextDelayId:Int = 0;
	static var lastDeviceChanges:Int = 0;
	#if cpp
	static var floatBuffer:Array<cpp.Float32> = [];
	#end
	static var focusSuspended:Bool = false;
	static var updaters:Array<Float->Bool> = [];
	static var lastUpdate:Float = -1;

	public static function init(sampleRate:Int = 0, periodMilliseconds:Int = 0, lowLatency:Bool = true):Bool
	{
		#if cpp
		var result:Bool = MiniAudioNative.engineInitEx(sampleRate, periodMilliseconds, lowLatency);
		if (result) hook();
		return result;
		#else
		return false;
		#end
	}

	public static function shutdown():Void
	{
		trackedSounds = [];
		trackedGroups = [];
		delayed = [];
		#if cpp
		MiniAudioNative.engineShutdown();
		#end
	}

	public static function suspend():Bool
	{
		#if cpp
		return MiniAudioNative.engineSuspend();
		#else
		return false;
		#end
	}

	public static function resume():Bool
	{
		#if cpp
		return MiniAudioNative.engineResume();
		#else
		return false;
		#end
	}

	public static function update():Void
	{
		#if cpp
		if (MiniAudioNative.engineReady())
		{
			MiniAudioNative.engineUpdate();
			var changes:Int = MiniAudioNative.deviceChangeCount();
			if (changes != lastDeviceChanges)
			{
				lastDeviceChanges = changes;
				if (onDeviceChange != null) onDeviceChange();
			}
		}
		#end
		if (trackedGroups.length > 0)
		{
			var now:Float = haxe.Timer.stamp() * 1000;
			var i:Int = trackedGroups.length;
			while (i-- > 0)
				if (!trackedGroups[i].updateFade(now)) trackedGroups.splice(i, 1);
		}
		MiniAudioStability.update();
		MiniAudioTransition.update();
		if (delayed.length > 0)
		{
			var now:Float = haxe.Timer.stamp() * 1000;
			var due:Array<Void->Void> = [];
			var i:Int = delayed.length;
			while (i-- > 0)
			{
				if (delayed[i].time <= now)
				{
					due.unshift(delayed[i].callback);
					delayed.splice(i, 1);
				}
			}
			for (callback in due)
				callback();
		}
		if (trackedSounds.length > 0)
		{
			var i:Int = trackedSounds.length;
			while (i-- > 0)
				if (!trackedSounds[i].checkComplete()) trackedSounds.splice(i, 1);
		}
		if (updaters.length > 0)
		{
			var now:Float = haxe.Timer.stamp() * 1000;
			var elapsed:Float = lastUpdate < 0 ? 0 : now - lastUpdate;
			lastUpdate = now;
			var i:Int = updaters.length;
			while (i-- > 0)
				if (!updaters[i](elapsed)) updaters.splice(i, 1);
		}
	}

	@:allow(miniaudio)
	static function addUpdater(updater:Float->Bool):Void
	{
		if (updaters.indexOf(updater) < 0) updaters.push(updater);
		hook();
	}

	@:allow(miniaudio.MiniAudioSound)
	@:allow(miniaudio.MiniAudioGroup)
	static function track(item:Dynamic):Void
	{
		if (Std.isOfType(item, MiniAudioSound))
		{
			if (trackedSounds.indexOf(item) < 0) trackedSounds.push(item);
		}
		else if (Std.isOfType(item, MiniAudioGroup))
		{
			if (trackedGroups.indexOf(item) < 0) trackedGroups.push(item);
		}
		hook();
	}

	public static function delay(milliseconds:Float, callback:Void->Void):Int
	{
		if (callback == null) return -1;
		var id:Int = nextDelayId++;
		delayed.push({id: id, time: haxe.Timer.stamp() * 1000 + milliseconds, callback: callback});
		hook();
		return id;
	}

	public static function cancelDelay(id:Int):Bool
	{
		for (entry in delayed)
		{
			if (entry.id == id)
			{
				delayed.remove(entry);
				return true;
			}
		}
		return false;
	}

	public static function devices():Array<{name:String, isDefault:Bool}>
	{
		var list:Array<{name:String, isDefault:Bool}> = [];
		#if cpp
		if (!ready) return list;
		for (i in 0...MiniAudioNative.deviceCount())
			list.push({name: untyped __cpp__('::String::create({0})', MiniAudioNative.deviceNameAt(i)), isDefault: MiniAudioNative.deviceIsDefault(i)});
		#end
		return list;
	}

	public static function selectDevice(index:Int):Bool
	{
		#if cpp
		return ready && MiniAudioNative.deviceSelect(index);
		#else
		return false;
		#end
	}

	public static function selectDeviceByName(name:String):Bool
	{
		var list = devices();
		for (i in 0...list.length)
			if (list[i].name == name) return selectDevice(i);
		return false;
	}

	public static inline function useDefaultDevice():Bool
	{
		return selectDevice(-1);
	}

	public static function spectrum(bands:Int = 32, minFrequency:Float = 20, maxFrequency:Float = 20000, ?into:Array<Float>):Array<Float>
	{
		var result:Array<Float> = into != null ? into : [];
		if (bands < 1) bands = 1;
		#if cpp
		fillBuffer(bands);
		MiniAudioNative.engineSpectrum(cpp.Pointer.ofArray(floatBuffer).raw, bands, minFrequency, maxFrequency);
		for (i in 0...bands)
			result[i] = floatBuffer[i];
		#else
		for (i in 0...bands)
			result[i] = 0;
		#end
		if (result.length > bands) result.resize(bands);
		return result;
	}

	public static function waveform(samples:Int = 512, ?into:Array<Float>):Array<Float>
	{
		var result:Array<Float> = into != null ? into : [];
		if (samples < 1) samples = 1;
		if (samples > 4096) samples = 4096;
		#if cpp
		fillBuffer(samples);
		MiniAudioNative.engineWaveform(cpp.Pointer.ofArray(floatBuffer).raw, samples);
		for (i in 0...samples)
			result[i] = floatBuffer[i];
		#else
		for (i in 0...samples)
			result[i] = 0;
		#end
		if (result.length > samples) result.resize(samples);
		return result;
	}

	/**
	 * Moves the listener used by spatial sounds.
	 */
	public static function setListenerPosition(x:Float, y:Float, z:Float):Void
	{
		#if cpp
		if (ready) MiniAudioNative.listenerSetPosition(x, y, z);
		#end
	}

	/**
	 * Points the listener, `0, 0, -1` by default.
	 */
	public static function setListenerDirection(x:Float, y:Float, z:Float):Void
	{
		#if cpp
		if (ready) MiniAudioNative.listenerSetDirection(x, y, z);
		#end
	}

	public static function setListenerVelocity(x:Float, y:Float, z:Float):Void
	{
		#if cpp
		if (ready) MiniAudioNative.listenerSetVelocity(x, y, z);
		#end
	}

	public static function setListenerUp(x:Float, y:Float, z:Float):Void
	{
		#if cpp
		if (ready) MiniAudioNative.listenerSetWorldUp(x, y, z);
		#end
	}

	public static function startRecording(path:String):Bool
	{
		#if cpp
		if (path == null || !ready) return false;
		return MiniAudioNative.recordStart(untyped __cpp__('{0}.utf8_str()', path));
		#else
		return false;
		#end
	}

	public static function stopRecording():Float
	{
		#if cpp
		return MiniAudioNative.recordStop();
		#else
		return 0;
		#end
	}

	#if cpp
	static function fillBuffer(size:Int):Void
	{
		while (floatBuffer.length < size)
			floatBuffer.push(0);
	}
	#end

	public static function sampleRate():Int
	{
		#if cpp
		return MiniAudioNative.engineSampleRate();
		#else
		return 0;
		#end
	}

	public static function channels():Int
	{
		#if cpp
		return MiniAudioNative.engineChannels();
		#else
		return 0;
		#end
	}

	public static var outputPeriod(get, never):Float;

	static function get_outputPeriod():Float
	{
		#if cpp
		return MiniAudioNative.playbackPeriod();
		#else
		return 0;
		#end
	}

	public static function playTogether(sounds:Array<MiniAudioSound>, delayMilliseconds:Float = 30):Float
	{
		var at:Float = time + Math.max(0, delayMilliseconds);
		for (sound in sounds)
			if (sound != null && sound.valid) sound.playAt(at);
		return at;
	}

	public static function bufferPeak(bytes:Bytes, offset:Int, length:Int, bitsPerSample:Int, channels:Int, startFrame:Int, frameCount:Int, channel:Int = -1):Float
	{
		if (bytes == null || length <= 0 || channels <= 0 || frameCount <= 0) return 0;
		if (offset < 0 || offset + length > bytes.length) return 0;
		#if cpp
		var pointer = cpp.Pointer.arrayElem(bytes.getData(), offset).constRaw;
		return MiniAudioNative.bufferPeak(pointer, length, bitsPerSample, channels, startFrame, frameCount, channel);
		#else
		return softwarePeak(bytes, offset, length, bitsPerSample, channels, startFrame, frameCount, channel);
		#end
	}

	public static function softwarePeak(bytes:Bytes, offset:Int, length:Int, bitsPerSample:Int, channels:Int, startFrame:Int, frameCount:Int, channel:Int = -1):Float
	{
		var bytesPerSample:Int = Std.int(bitsPerSample / 8);
		if (bytesPerSample <= 0) return 0;
		var totalFrames:Int = Std.int(length / (bytesPerSample * channels));
		var start:Int = startFrame < 0 ? 0 : startFrame;
		var end:Int = start + frameCount > totalFrames ? totalFrames : start + frameCount;
		var step:Int = Std.int(Math.max(1, (end - start) / 256));
		var peak:Float = 0;
		var frame:Int = start;
		while (frame < end)
		{
			for (c in 0...channels)
			{
				if (channel >= 0 && c != channel) continue;
				var position:Int = offset + (frame * channels + c) * bytesPerSample;
				var value:Float = switch (bytesPerSample)
				{
					case 1: (bytes.get(position) - 128) / 128;
					case 2:
						var raw:Int = bytes.getUInt16(position);
						(raw > 32767 ? raw - 65536 : raw) / 32768;
					case 3:
						var raw:Int = bytes.get(position) | (bytes.get(position + 1) << 8) | (bytes.get(position + 2) << 16);
						(raw > 8388607 ? raw - 16777216 : raw) / 8388608;
					case 4: bytes.getFloat(position);
					default: 0;
				}
				if (value < 0) value = -value;
				if (value > peak) peak = value;
			}
			frame += step;
		}
		return peak > 1 ? 1 : peak;
	}

	public static function focusLost():Void
	{
		if (!autoSuspend || suspended) return;
		focusSuspended = suspend();
	}

	public static function focusGained():Void
	{
		if (!focusSuspended) return;
		focusSuspended = false;
		resume();
	}

	static function hook():Void
	{
		if (hooked) return;
		hooked = true;
		#if lime
		var app:lime.app.Application = lime.app.Application.current;
		if (app == null) return;
		app.onUpdate.add(function(_)
		{
			if (autoUpdate) update();
		});
		var window:lime.ui.Window = app.window;
		if (window != null)
		{
			window.onFocusOut.add(focusLost);
			window.onFocusIn.add(focusGained);
		}
		#end
	}

	static function get_available():Bool
	{
		#if cpp
		return true;
		#else
		return false;
		#end
	}

	static function get_ready():Bool
	{
		#if cpp
		return MiniAudioNative.engineReady();
		#else
		return false;
		#end
	}

	static function get_version():String
	{
		#if cpp
		return untyped __cpp__('::String::create({0})', MiniAudioNative.version());
		#else
		return 'unavailable';
		#end
	}

	static function get_backend():String
	{
		#if cpp
		return untyped __cpp__('::String::create({0})', MiniAudioNative.backendName());
		#else
		return 'none';
		#end
	}

	static function get_device():String
	{
		#if cpp
		return untyped __cpp__('::String::create({0})', MiniAudioNative.deviceName());
		#else
		return '';
		#end
	}

	static function get_masterVolume():Float
	{
		#if cpp
		return MiniAudioNative.getMasterVolume();
		#else
		return 0;
		#end
	}

	static function set_masterVolume(value:Float):Float
	{
		#if cpp
		MiniAudioNative.setMasterVolume(value);
		#end
		return value;
	}

	static function get_suspended():Bool
	{
		#if cpp
		return MiniAudioNative.engineSuspended();
		#else
		return false;
		#end
	}

	static function get_time():Float
	{
		#if cpp
		return MiniAudioNative.engineTime();
		#else
		return 0;
		#end
	}

	static function get_latency():Float
	{
		#if cpp
		return MiniAudioNative.engineLatency();
		#else
		return 0;
		#end
	}

	static function get_peak():Float
	{
		#if cpp
		return MiniAudioNative.enginePeak();
		#else
		return 0;
		#end
	}

	static function get_soundCount():Int
	{
		#if cpp
		return MiniAudioNative.soundCount();
		#else
		return 0;
		#end
	}

	static function get_selectedDevice():Int
	{
		#if cpp
		return MiniAudioNative.deviceSelected();
		#else
		return -1;
		#end
	}

	static function get_recording():Bool
	{
		#if cpp
		return MiniAudioNative.recordActive();
		#else
		return false;
		#end
	}

	static function get_recordingTime():Float
	{
		#if cpp
		return MiniAudioNative.recordTime();
		#else
		return 0;
		#end
	}

	static function get_recordingDropped():Float
	{
		#if cpp
		return MiniAudioNative.recordDropped();
		#else
		return 0;
		#end
	}

	static function get_compactMemory():Bool
	{
		#if cpp
		return MiniAudioNative.engineCompactMemory();
		#else
		return false;
		#end
	}

	static function set_compactMemory(value:Bool):Bool
	{
		#if cpp
		MiniAudioNative.engineSetCompactMemory(value);
		#end
		return value;
	}

	static function set_backends(value:Array<String>):Array<String>
	{
		backends = value != null ? value : [];
		#if cpp
		MiniAudioNative.engineSetBackends(untyped __cpp__('{0}.utf8_str()', backends.join(",")));
		#end
		return backends;
	}

	static function get_exclusive():Bool
	{
		return exclusiveWanted;
	}

	static var exclusiveWanted:Bool = false;

	static function set_exclusive(value:Bool):Bool
	{
		exclusiveWanted = value;
		#if cpp
		MiniAudioNative.engineSetExclusive(value);
		#end
		return value;
	}

	static function set_smooth(value:Bool):Bool
	{
		#if cpp
		MiniAudioNative.engineSetSmooth(value);
		#end
		return smooth = value;
	}

	static function set_bestResampling(value:Bool):Bool
	{
		#if cpp
		MiniAudioNative.engineSetBestResampling(value);
		#end
		return bestResampling = value;
	}

	static function get_exclusiveActive():Bool
	{
		#if cpp
		return MiniAudioNative.engineExclusive();
		#else
		return false;
		#end
	}

	static function get_outputTime():Float
	{
		#if cpp
		return MiniAudioNative.engineOutputTime();
		#else
		return 0;
		#end
	}

	static function get_outputOffset():Float
	{
		#if cpp
		return MiniAudioNative.engineOutputOffset();
		#else
		return 0;
		#end
	}

	static function set_outputOffset(value:Float):Float
	{
		#if cpp
		MiniAudioNative.engineSetOutputOffset(value);
		#end
		return value;
	}

	static function get_memoryUsed():Float
	{
		#if cpp
		return MiniAudioNative.engineMemoryBytes();
		#else
		return 0;
		#end
	}

	static function get_voices():Int
	{
		#if cpp
		return MiniAudioNative.engineVoices();
		#else
		return 0;
		#end
	}

	@:allow(miniaudio)
	static function shouldStream(path:String, stream:Bool):Bool
	{
		if (stream || streamAboveBytes <= 0 || path == null) return stream;
		#if sys
		try
		{
			return sys.FileSystem.exists(path) && sys.FileSystem.stat(path).size > streamAboveBytes;
		}
		catch (_:Dynamic) {}
		#end
		return false;
	}
}
