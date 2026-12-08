package miniaudio;

class MiniAudioSidechain
{
	public var target(default, null):MiniAudioGroup;
	public var triggers(default, null):Array<MiniAudioSound> = [];
	public var thresholdDb:Float = -36;
	public var depthDb:Float = -10;
	public var attackMilliseconds:Float = 40;
	public var releaseMilliseconds:Float = 350;
	public var holdMilliseconds:Float = 80;
	public var enabled:Bool = true;
	public var reduction(default, null):Float = 0;
	public var active(default, null):Bool = false;

	var baseVolume:Float;
	var holdLeft:Float = 0;
	var running:Bool = false;
	var updater:Float->Bool;

	public function new(target:MiniAudioGroup, ?triggers:Array<MiniAudioSound>)
	{
		this.target = target;
		baseVolume = target.volume;
		if (triggers != null)
			for (sound in triggers)
				add(sound);
		updater = step;
		start();
	}

	public function add(sound:MiniAudioSound):MiniAudioSidechain
	{
		if (sound != null && triggers.indexOf(sound) < 0) triggers.push(sound);
		return this;
	}

	public function remove(sound:MiniAudioSound):MiniAudioSidechain
	{
		triggers.remove(sound);
		return this;
	}

	public function setBaseVolume(volume:Float):MiniAudioSidechain
	{
		baseVolume = volume;
		apply();
		return this;
	}

	public function start():Void
	{
		if (running) return;
		running = true;
		MiniAudio.addUpdater(updater);
	}

	public function stop():Void
	{
		running = false;
		reduction = 0;
		active = false;
		apply();
	}

	public function destroy():Void
	{
		stop();
		triggers = [];
	}

	function step(elapsed:Float):Bool
	{
		if (!running || !target.valid) return false;
		var level:Float = 0;
		if (enabled)
		{
			var i:Int = triggers.length;
			while (i-- > 0)
			{
				var sound = triggers[i];
				if (!sound.valid)
				{
					triggers.splice(i, 1);
					continue;
				}
				if (sound.playing) level = Math.max(level, sound.rms);
			}
		}
		var levelDb:Float = level > 0 ? 20 * Math.log(level) / Math.log(10) : -120;
		var above:Bool = enabled && levelDb >= thresholdDb;
		if (above) holdLeft = holdMilliseconds;
		else holdLeft = Math.max(0, holdLeft - elapsed);
		active = above || holdLeft > 0;
		var goal:Float = active ? 1 : 0;
		var time:Float = goal > reduction ? attackMilliseconds : releaseMilliseconds;
		var blend:Float = time <= 0 ? 1 : 1 - Math.exp(-elapsed / time);
		reduction += (goal - reduction) * blend;
		apply();
		return true;
	}

	function apply():Void
	{
		if (!target.valid) return;
		var gain:Float = Math.pow(10, depthDb * reduction / 20);
		target.volume = baseVolume * gain;
	}
}
