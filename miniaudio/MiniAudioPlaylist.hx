package miniaudio;

class MiniAudioPlaylist
{
	public var tracks(get, never):Array<String>;
	public var index(default, null):Int = -1;
	public var current(default, null):MiniAudioSound;
	public var currentTrack(get, never):String;
	public var length(get, never):Int;
	public var playing(get, never):Bool;
	public var crossfade:Float = 0;
	public var shuffle(default, set):Bool = false;
	public var repeat:MiniAudioRepeat = ALL;
	public var volume(default, set):Float = 1;
	public var stream:Bool = true;
	public var fromAssets:Bool = true;
	public var group(default, null):MiniAudioGroup;
	public var onTrackChange:Int->String->Void;
	public var onFinish:Void->Void;

	var list:Array<String> = [];
	var order:Array<Int> = [];
	var position:Int = -1;
	var history:Array<Int> = [];

	public function new(?tracks:Array<String>, ?group:MiniAudioGroup)
	{
		this.group = group;
		if (tracks != null) for (track in tracks)
			add(track);
	}

	public function add(track:String):MiniAudioPlaylist
	{
		if (track == null || track.length == 0) return this;
		list.push(track);
		order.push(list.length - 1);
		if (shuffle) reshuffle();
		return this;
	}

	public function remove(track:String):Bool
	{
		var at:Int = list.indexOf(track);
		if (at < 0) return false;
		if (at == index) stop();
		list.splice(at, 1);
		if (index > at) index--;
		rebuildOrder();
		return true;
	}

	public function clear():Void
	{
		stop();
		list = [];
		order = [];
		history = [];
		position = -1;
		index = -1;
	}

	public function play(?at:Int):Bool
	{
		if (list.length == 0) return false;
		var target:Int = at != null ? at : (index >= 0 ? index : order[0]);
		if (target < 0 || target >= list.length) return false;
		position = order.indexOf(target);
		return start(target, true);
	}

	public function playTrack(track:String):Bool
	{
		var at:Int = list.indexOf(track);
		return at >= 0 && play(at);
	}

	public function next():Bool
	{
		if (list.length == 0) return false;
		var nextPosition:Int = position + 1;
		if (nextPosition >= order.length)
		{
			if (repeat != ALL) return false;
			if (shuffle) reshuffle();
			nextPosition = 0;
		}
		position = nextPosition;
		return start(order[position], true);
	}

	public function previous():Bool
	{
		if (list.length == 0) return false;
		if (current != null && current.time > 3000)
		{
			current.restart();
			return true;
		}
		if (history.length > 1)
		{
			history.pop();
			var target:Int = history.pop();
			position = order.indexOf(target);
			return start(target, true);
		}
		var previousPosition:Int = position - 1;
		if (previousPosition < 0) previousPosition = repeat == ALL ? order.length - 1 : 0;
		position = previousPosition;
		return start(order[position], true);
	}

	public function pause():Void
	{
		if (current != null) current.pause();
	}

	public function resume():Void
	{
		if (current != null) current.resume();
	}

	public function stop(fadeMilliseconds:Float = 0):Void
	{
		if (current == null) return;
		var sound:MiniAudioSound = current;
		current = null;
		sound.onComplete = null;
		sound.clearCues();
		if (fadeMilliseconds > 0)
		{
			sound.fadeOut(fadeMilliseconds);
			MiniAudio.delay(fadeMilliseconds + 50, sound.destroy);
		}
		else
		{
			sound.stop();
			sound.destroy();
		}
	}

	public function destroy():Void
	{
		clear();
		onTrackChange = null;
		onFinish = null;
		group = null;
	}

	function start(target:Int, manual:Bool):Bool
	{
		var track:String = list[target];
		var sound:MiniAudioSound = fromAssets ? MiniAudioSound.fromAsset(track, stream, group) : MiniAudioSound.fromFile(track, stream, group);
		if (sound == null) return false;
		var fade:Float = current != null ? crossfade : 0;
		stop(fade);
		current = sound;
		index = target;
		history.push(target);
		if (history.length > 64) history.shift();
		sound.looping = repeat == ONE;
		sound.onComplete = finished;
		var total:Float = sound.length;
		if (crossfade > 0 && repeat != ONE && total > crossfade * 2) sound.addCue(total - crossfade, advance, '__playlist', true);
		if (fade > 0) sound.fadeIn(fade, volume);
		else
		{
			sound.volume = volume;
			sound.play();
		}
		if (onTrackChange != null) onTrackChange(target, track);
		return true;
	}

	function advance():Void
	{
		if (current == null) return;
		current.onComplete = null;
		if (!next()) finishAll();
	}

	function finished():Void
	{
		if (current == null) return;
		if (!next()) finishAll();
	}

	function finishAll():Void
	{
		if (current != null && !current.playing)
		{
			current.destroy();
			current = null;
		}
		if (onFinish != null) onFinish();
	}

	function rebuildOrder():Void
	{
		order = [for (i in 0...list.length) i];
		if (shuffle) reshuffle();
		position = index >= 0 ? order.indexOf(index) : -1;
	}

	function reshuffle():Void
	{
		var i:Int = order.length;
		while (i > 1)
		{
			var j:Int = Std.random(i);
			i--;
			var swap:Int = order[i];
			order[i] = order[j];
			order[j] = swap;
		}
		if (index >= 0)
		{
			order.remove(index);
			order.unshift(index);
			position = 0;
		}
	}

	function set_shuffle(value:Bool):Bool
	{
		shuffle = value;
		rebuildOrder();
		return value;
	}

	function set_volume(value:Float):Float
	{
		volume = value < 0 ? 0 : value;
		if (current != null) current.volume = volume;
		return volume;
	}

	function get_tracks():Array<String>
	{
		return list.copy();
	}

	function get_currentTrack():String
	{
		return index >= 0 && index < list.length ? list[index] : null;
	}

	function get_length():Int
	{
		return list.length;
	}

	function get_playing():Bool
	{
		return current != null && current.playing;
	}
}
