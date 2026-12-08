package miniaudio;

typedef MiniAudioBankEntry =
{
	var key:String;
	var files:Array<String>;
	var volume:Float;
	var volumeVariance:Float;
	var pitchVariance:Float;
	var cooldownMilliseconds:Float;
	var maxVoices:Int;
	var ?group:MiniAudioGroup;
}

class MiniAudioBank
{
	public var memoryBudget:Int;
	public var memoryUsed(default, null):Int = 0;
	public var resolver:String->Null<haxe.io.Bytes>;
	public var group:Null<MiniAudioGroup>;

	var entries:Map<String, MiniAudioBankEntry> = new Map();
	var cache:Map<String, MiniAudioSound> = new Map();
	var sizes:Map<String, Int> = new Map();
	var lastUsed:Map<String, Float> = new Map();
	var lastPlayed:Map<String, Float> = new Map();
	var lastVariation:Map<String, Int> = new Map();

	public function new(memoryBudgetMegabytes:Float = 32, ?group:MiniAudioGroup)
	{
		memoryBudget = Std.int(memoryBudgetMegabytes * 1024 * 1024);
		this.group = group;
		resolver = defaultResolver;
	}

	public function define(key:String, files:Array<String>, volume:Float = 1, volumeVariance:Float = 0, pitchVariance:Float = 0, cooldownMilliseconds:Float = 0,
			maxVoices:Int = 8, ?group:MiniAudioGroup):MiniAudioBank
	{
		entries.set(key, {
			key: key,
			files: files,
			volume: volume,
			volumeVariance: volumeVariance,
			pitchVariance: pitchVariance,
			cooldownMilliseconds: cooldownMilliseconds,
			maxVoices: maxVoices,
			group: group
		});
		return this;
	}

	public function has(key:String):Bool
	{
		return entries.exists(key);
	}

	public function preload(key:String):Int
	{
		var entry = entries.get(key);
		if (entry == null) return 0;
		var count:Int = 0;
		for (file in entry.files)
			if (load(file, entry) != null) count++;
		return count;
	}

	public function preloadAll():Int
	{
		var count:Int = 0;
		for (key in entries.keys())
			count += preload(key);
		return count;
	}

	public function play(key:String, volume:Float = 1, pitch:Float = 1, pan:Float = 0):Bool
	{
		var entry = entries.get(key);
		if (entry == null || entry.files.length == 0) return false;
		var now:Float = haxe.Timer.stamp() * 1000;
		if (entry.cooldownMilliseconds > 0)
		{
			var last:Null<Float> = lastPlayed.get(key);
			if (last != null && now - last < entry.cooldownMilliseconds) return false;
		}
		var file:String = entry.files[pickVariation(key, entry.files.length)];
		var sound = load(file, entry);
		if (sound == null) return false;
		sound.maxVoices = entry.maxVoices;
		var finalVolume:Float = entry.volume * volume * (1 + randomRange(entry.volumeVariance));
		var finalPitch:Float = pitch * (1 + randomRange(entry.pitchVariance));
		if (!sound.playOneShot(Math.max(0, finalVolume), Math.max(0.01, finalPitch), pan, entry.group != null ? entry.group : group)) return false;
		lastPlayed.set(key, now);
		return true;
	}

	public function unload(key:String):Void
	{
		var entry = entries.get(key);
		if (entry == null) return;
		for (file in entry.files)
			release(file);
	}

	public function clear():Void
	{
		for (file in [for (file in cache.keys()) file])
			release(file);
	}

	public function destroy():Void
	{
		clear();
		entries.clear();
	}

	function load(file:String, entry:MiniAudioBankEntry):Null<MiniAudioSound>
	{
		var sound = cache.get(file);
		var now:Float = haxe.Timer.stamp() * 1000;
		if (sound != null && sound.valid)
		{
			lastUsed.set(file, now);
			return sound;
		}
		var bytes = resolver(file);
		if (bytes == null) return null;
		sound = MiniAudioSound.decoded(bytes, entry.group != null ? entry.group : group);
		if (sound == null || !sound.valid) return null;
		var size:Int = estimateSize(sound, bytes.length);
		cache.set(file, sound);
		sizes.set(file, size);
		lastUsed.set(file, now);
		memoryUsed += size;
		trim(file);
		return sound;
	}

	function trim(keep:String):Void
	{
		while (memoryUsed > memoryBudget)
		{
			var oldest:Null<String> = null;
			var oldestTime:Float = Math.POSITIVE_INFINITY;
			for (file => time in lastUsed)
			{
				if (file == keep) continue;
				var sound = cache.get(file);
				if (sound != null && sound.voices > 0) continue;
				if (time < oldestTime)
				{
					oldestTime = time;
					oldest = file;
				}
			}
			if (oldest == null) return;
			release(oldest);
		}
	}

	function release(file:String):Void
	{
		var sound = cache.get(file);
		if (sound != null) sound.destroy();
		cache.remove(file);
		memoryUsed -= sizes.exists(file) ? sizes.get(file) : 0;
		sizes.remove(file);
		lastUsed.remove(file);
	}

	function pickVariation(key:String, count:Int):Int
	{
		if (count <= 1) return 0;
		var last:Int = lastVariation.exists(key) ? lastVariation.get(key) : -1;
		var index:Int = Std.random(count - (last >= 0 ? 1 : 0));
		if (last >= 0 && index >= last) index++;
		lastVariation.set(key, index);
		return index;
	}

	static function estimateSize(sound:MiniAudioSound, encodedSize:Int):Int
	{
		var seconds:Float = sound.length / 1000;
		var rate:Int = sound.sampleRate > 0 ? sound.sampleRate : 48000;
		var channels:Int = sound.channels > 0 ? sound.channels : 2;
		var size:Float = seconds * rate * channels * 4;
		return size > 0 ? Std.int(size) : encodedSize * 10;
	}

	static inline function randomRange(amount:Float):Float
	{
		return amount <= 0 ? 0 : (Math.random() * 2 - 1) * amount;
	}

	static function defaultResolver(file:String):Null<haxe.io.Bytes>
	{
		#if lime
		if (lime.utils.Assets.exists(file)) return lime.utils.Assets.getBytes(file);
		#end
		#if sys
		if (sys.FileSystem.exists(file)) return sys.io.File.getBytes(file);
		#end
		return null;
	}
}
