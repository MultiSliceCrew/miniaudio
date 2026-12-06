package miniaudio;

class MiniAudioSync
{
	public var master:MiniAudioSound;
	public var followers(default, null):Array<MiniAudioSound> = [];
	public var tolerance:Float = 25;
	public var interval:Float = 250;
	public var corrections(default, null):Int = 0;
	public var lastDrift(default, null):Float = 0;
	public var worstDrift(default, null):Float = 0;
	public var onCorrect:Null<(sound:MiniAudioSound, drift:Float) -> Void> = null;

	var waited:Float = 0;

	public function new(master:MiniAudioSound, ?followers:Array<MiniAudioSound>)
	{
		this.master = master;
		if (followers != null)
			for (sound in followers)
				add(sound);
	}

	public function add(sound:MiniAudioSound):MiniAudioSync
	{
		if (sound != null && sound != master && followers.indexOf(sound) < 0) followers.push(sound);
		return this;
	}

	public function remove(sound:MiniAudioSound):MiniAudioSync
	{
		followers.remove(sound);
		return this;
	}

	public function play(delayMilliseconds:Float = 30):Float
	{
		return MiniAudio.playTogether([master].concat(followers), delayMilliseconds);
	}

	public function stop():Void
	{
		if (master != null) master.stop();
		for (sound in followers)
			sound.stop();
	}

	public function seek(time:Float):Void
	{
		if (master != null) master.time = time;
		for (sound in followers)
			sound.time = time;
	}

	public function drift(sound:MiniAudioSound):Float
	{
		if (master == null || sound == null || !master.valid || !sound.valid) return 0;
		return sound.time - master.time;
	}

	public function update(elapsedMilliseconds:Float):Int
	{
		waited += elapsedMilliseconds;
		if (waited < interval) return 0;
		waited = 0;
		return check();
	}

	public function check():Int
	{
		if (master == null || !master.valid || !master.playing) return 0;
		var fixed:Int = 0;
		var masterTime:Float = master.time;
		lastDrift = 0;
		for (sound in followers)
		{
			if (sound == null || !sound.valid || !sound.playing) continue;
			if (sound.length > 0 && masterTime >= sound.length) continue;
			var offset:Float = sound.time - masterTime;
			if (Math.abs(offset) > Math.abs(lastDrift)) lastDrift = offset;
			if (Math.abs(offset) > worstDrift) worstDrift = Math.abs(offset);
			if (Math.abs(offset) <= tolerance) continue;
			sound.time = masterTime;
			corrections++;
			fixed++;
			if (onCorrect != null) onCorrect(sound, offset);
		}
		return fixed;
	}

	public function toString():String
	{
		return 'sync: ${followers.length} followers, drift ${Math.round(lastDrift)}ms (worst ${Math.round(worstDrift)}ms), $corrections corrections';
	}
}
