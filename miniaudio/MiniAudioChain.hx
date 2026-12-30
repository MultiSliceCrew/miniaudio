package miniaudio;

class MiniAudioChain
{
	public var id(default, null):Int = -1;
	public var sampleRate(default, null):Int;
	public var channels(default, null):Int;
	public var effects(default, null):MiniAudioEffects;
	public var profile(default, null):Null<MiniAudioProfile>;
	public var mix(default, null):Float = 1;
	public var keepLevel(default, set):Bool = true;
	public var levelGain(get, never):Float;
	public var exists(get, never):Bool;

	public function new(sampleRate:Int = 48000, channels:Int = 2)
	{
		this.sampleRate = sampleRate;
		this.channels = channels;
		#if cpp
		id = MiniAudioNative.chainCreate(sampleRate, channels);
		#end
		effects = new MiniAudioEffects(id < -1 ? id : -2);
	}

	public function apply(?profile:MiniAudioProfile, amount:Float = 1):Void
	{
		this.profile = profile;
		if (profile == null) effects.clear();
		else profile.apply(effects, amount);
		resetLevel();
	}

	public function setMix(value:Float, milliseconds:Float = 0):Void
	{
		mix = value < 0 ? 0 : (value > 1 ? 1 : value);
		#if cpp
		if (id < -1) MiniAudioNative.chainSetMix(id, mix, milliseconds);
		#end
	}

	public function resetLevel():Void
	{
		#if cpp
		if (id < -1) MiniAudioNative.chainSetLevel(id, keepLevel);
		#end
	}

	#if cpp
	public extern inline function process(data:cpp.RawPointer<cpp.Float32>, frames:Int):Bool
	{
		return id < -1 && MiniAudioNative.chainProcess(id, data, frames);
	}
	#end

	public function processBytes(data:haxe.io.Bytes, frames:Int, offset:Int = 0):Bool
	{
		#if cpp
		if (data == null || frames <= 0 || offset < 0 || offset + frames * channels * 4 > data.length) return false;
		return process(cast cpp.Pointer.arrayElem(data.getData(), offset).raw, frames);
		#else
		return false;
		#end
	}

	public function release():Void
	{
		#if cpp
		if (id < -1) MiniAudioNative.chainRelease(id);
		#end
		id = -1;
		profile = null;
	}

	function set_keepLevel(value:Bool):Bool
	{
		keepLevel = value;
		resetLevel();
		return value;
	}

	function get_levelGain():Float
	{
		#if cpp
		return id < -1 ? MiniAudioNative.chainLevelGain(id) : 1;
		#else
		return 1;
		#end
	}

	function get_exists():Bool
	{
		#if cpp
		return id < -1 && MiniAudioNative.chainExists(id);
		#else
		return false;
		#end
	}
}
