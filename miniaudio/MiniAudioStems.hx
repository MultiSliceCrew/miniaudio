package miniaudio;

import haxe.io.Bytes;

/**
 * Several sounds that play as one song, like an instrumental and vocals.
 * Play, pause and seek start and stop every stem on the same sample, and stems that drift apart are put back in sync.
 */
class MiniAudioStems
{
	public var group(default, null):MiniAudioGroup;
	public var playing(default, null):Bool = false;
	public var time(get, set):Float;
	public var length(get, never):Float;
	public var finished(get, never):Bool;
	public var count(get, never):Int;
	public var volume(get, set):Float;
	public var speed(default, set):Float = 1;
	public var preservePitch(default, set):Bool = true;
	public var pitchShift(default, set):Float = 0;
	public var looping(default, set):Bool = false;

	/**
	 * Stems further apart than this, in milliseconds, are put back in sync. `0` turns it off.
	 */
	public var resyncThreshold:Float = 20;

	public var resyncs(default, null):Int = 0;
	public var onComplete:Void->Void;

	var names:Array<String> = [];
	var stems:Array<MiniAudioSound> = [];
	var ids:Array<Int> = [];
	var pausedAt:Float = 0;
	var checkTimer:Float = 0;
	var ownsGroup:Bool;
	var updater:Float->Bool;
	var hooked:Bool = false;

	public function new(?parent:MiniAudioGroup)
	{
		group = MiniAudioGroup.create(parent);
		ownsGroup = group != null;
		updater = update;
	}

	public function add(name:String, sound:MiniAudioSound):MiniAudioSound
	{
		if (sound == null || !sound.valid) return null;
		remove(name);
		names.push(name);
		stems.push(sound);
		sound.looping = looping;
		sound.speed = speed;
		sound.preservePitch = preservePitch;
		sound.pitchShift = pitchShift;
		refreshIds();
		if (playing)
		{
			var at:Float = time;
			play(at);
		}
		else sound.time = pausedAt;
		return sound;
	}

	public inline function addFile(name:String, path:String, stream:Bool = true):MiniAudioSound
	{
		return add(name, MiniAudioSound.fromFile(path, stream, group));
	}

	public inline function addBytes(name:String, bytes:Bytes):MiniAudioSound
	{
		return add(name, MiniAudioSound.fromBytes(bytes, group));
	}

	public inline function addAsset(name:String, key:String, stream:Bool = true):MiniAudioSound
	{
		return add(name, MiniAudioSound.fromAsset(key, stream, group));
	}

	public function get(name:String):MiniAudioSound
	{
		var index:Int = names.indexOf(name);
		return index < 0 ? null : stems[index];
	}

	public function has(name:String):Bool
	{
		return names.indexOf(name) >= 0;
	}

	/**
	 * Removes a stem and destroys its sound.
	 */
	public function remove(name:String):Bool
	{
		var index:Int = names.indexOf(name);
		if (index < 0) return false;
		var sound:MiniAudioSound = stems[index];
		names.splice(index, 1);
		stems.splice(index, 1);
		refreshIds();
		if (sound != null) sound.destroy();
		return true;
	}

	/**
	 * Silences a stem without stopping it, like when the player misses a note.
	 */
	public function mute(name:String, muted:Bool = true, volume:Float = 1):Void
	{
		var sound:MiniAudioSound = get(name);
		if (sound != null) sound.volume = muted ? 0 : volume;
	}

	/**
	 * Starts every stem on the same sample, from `from` milliseconds or from where they were paused.
	 * Returns the engine time when they start.
	 */
	public function play(from:Float = -1, delayMilliseconds:Float = 0):Float
	{
		if (ids.length == 0) return -1;
		var start:Float = from >= 0 ? from : pausedAt;
		playing = true;
		checkTimer = 0;
		if (!hooked)
		{
			hooked = true;
			MiniAudio.addUpdater(updater);
		}
		#if cpp
		return MiniAudioNative.soundsPlayTogether(cpp.Pointer.ofArray(ids).constRaw, ids.length, start, delayMilliseconds);
		#else
		return -1;
		#end
	}

	/**
	 * Stops every stem on the same sample and keeps the position.
	 */
	public function pause():Void
	{
		if (!playing) return;
		pausedAt = time;
		playing = false;
		#if cpp
		if (ids.length > 0) MiniAudioNative.soundsStopTogether(cpp.Pointer.ofArray(ids).constRaw, ids.length, 0);
		#end
	}

	public inline function resume():Float
	{
		return playing ? -1 : play(pausedAt);
	}

	public function stop():Void
	{
		pause();
		pausedAt = 0;
	}

	public function seek(milliseconds:Float):Void
	{
		var target:Float = milliseconds < 0 ? 0 : milliseconds;
		if (playing) play(target);
		else
		{
			pausedAt = target;
			for (sound in stems)
				sound.time = target;
		}
	}

	/**
	 * How far apart the stems are right now, in milliseconds.
	 */
	public function drift():Float
	{
		#if cpp
		return ids.length > 1 ? MiniAudioNative.soundsDrift(cpp.Pointer.ofArray(ids).constRaw, ids.length) : 0;
		#else
		return 0;
		#end
	}

	public function fade(to:Float, milliseconds:Float, ?onComplete:Void->Void):Void
	{
		if (group != null) group.fade(to, milliseconds, onComplete);
	}

	public function destroy():Void
	{
		playing = false;
		onComplete = null;
		for (sound in stems)
			sound.destroy();
		stems = [];
		names = [];
		ids = [];
		if (ownsGroup && group != null) group.destroy();
		group = null;
	}

	function update(elapsed:Float):Bool
	{
		if (!playing)
		{
			hooked = false;
			return false;
		}
		var i:Int = stems.length;
		var changed:Bool = false;
		while (i-- > 0)
		{
			if (stems[i].valid) continue;
			stems.splice(i, 1);
			names.splice(i, 1);
			changed = true;
		}
		if (changed) refreshIds();
		if (stems.length == 0)
		{
			playing = false;
			hooked = false;
			return false;
		}
		if (!looping && finished)
		{
			playing = false;
			hooked = false;
			pausedAt = 0;
			var callback:Void->Void = onComplete;
			if (callback != null) callback();
			return false;
		}
		checkTimer += elapsed;
		if (resyncThreshold > 0 && checkTimer >= 250)
		{
			checkTimer = 0;
			if (drift() > resyncThreshold)
			{
				resyncs++;
				play(time);
			}
		}
		return true;
	}

	function refreshIds():Void
	{
		ids = [for (sound in stems) sound.id];
	}

	function get_time():Float
	{
		if (!playing) return pausedAt;
		var latest:Float = 0;
		for (sound in stems)
			if (!sound.finished && sound.time > latest) latest = sound.time;
		return latest;
	}

	inline function set_time(value:Float):Float
	{
		seek(value);
		return value;
	}

	function get_length():Float
	{
		var longest:Float = 0;
		for (sound in stems)
			if (sound.length > longest) longest = sound.length;
		return longest;
	}

	function get_finished():Bool
	{
		for (sound in stems)
			if (!sound.finished) return false;
		return true;
	}

	inline function get_count():Int
		return stems.length;

	function get_volume():Float
	{
		return group != null ? group.volume : 1;
	}

	function set_volume(value:Float):Float
	{
		if (group != null) group.volume = value;
		return value;
	}

	function set_speed(value:Float):Float
	{
		speed = value < 0.25 ? 0.25 : (value > 4 ? 4 : value);
		for (sound in stems)
			sound.speed = speed;
		return speed;
	}

	function set_preservePitch(value:Bool):Bool
	{
		preservePitch = value;
		for (sound in stems)
			sound.preservePitch = value;
		return value;
	}

	function set_pitchShift(value:Float):Float
	{
		pitchShift = value;
		for (sound in stems)
			sound.pitchShift = value;
		return value;
	}

	function set_looping(value:Bool):Bool
	{
		looping = value;
		for (sound in stems)
			sound.looping = value;
		return value;
	}
}
