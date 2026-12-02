package miniaudio;

class MiniAudioEffects
{
	public var target(default, null):Int;
	public var lowPass(default, set):Float = 0;
	public var highPass(default, set):Float = 0;
	public var filterOrder(default, set):Int = 2;
	public var gain(default, set):Float = 1;
	public var echoDelay(default, null):Float = 0;
	public var echoFeedback(default, null):Float = 0;
	public var echoWet(default, null):Float = 0;
	public var drive(default, set):Float = 0;
	public var lowGain(default, null):Float = 0;
	public var midGain(default, null):Float = 0;
	public var highGain(default, null):Float = 0;
	public var reverbRoom(default, null):Float = 0;
	public var reverbDamping(default, null):Float = 0;
	public var reverbWet(default, null):Float = 0;
	public var crushBits(default, null):Int = 0;
	public var crushDownsample(default, null):Int = 1;

	@:allow(miniaudio.MiniAudio)
	@:allow(miniaudio.MiniAudioGroup)
	function new(target:Int)
	{
		this.target = target;
	}

	public function setEcho(delayMilliseconds:Float, feedback:Float = 0.35, wet:Float = 0.4):Bool
	{
		echoDelay = delayMilliseconds;
		echoFeedback = feedback;
		echoWet = wet;
		#if cpp
		return MiniAudioNative.effectSetEcho(target, delayMilliseconds, feedback, wet);
		#else
		return false;
		#end
	}

	public inline function clearEcho():Bool
	{
		return setEcho(0, 0, 0);
	}

	/**
	 * Boosts or cuts the bass, mids and treble, in decibels.
	 * Set all three to `0` to turn the equalizer off.
	 */
	public function setEqualizer(lowDb:Float, midDb:Float, highDb:Float, lowHz:Float = 200, midHz:Float = 1000, highHz:Float = 5000):Bool
	{
		lowGain = lowDb;
		midGain = midDb;
		highGain = highDb;
		#if cpp
		return MiniAudioNative.effectSetEqualizer(target, lowDb, midDb, highDb, lowHz, midHz, highHz);
		#else
		return false;
		#end
	}

	public inline function clearEqualizer():Bool
	{
		return setEqualizer(0, 0, 0);
	}

	/**
	 * Adds room reverb.
	 *
	 * @param roomSize From `0` (small room) to `1` (hall).
	 * @param damping From `0` (bright) to `1` (dark).
	 * @param wet How loud the reverb is, from `0` to `1`. `0` turns it off.
	 */
	public function setReverb(roomSize:Float = 0.5, damping:Float = 0.5, wet:Float = 0.3):Bool
	{
		reverbRoom = roomSize;
		reverbDamping = damping;
		reverbWet = wet;
		#if cpp
		return MiniAudioNative.effectSetReverb(target, roomSize, damping, wet);
		#else
		return false;
		#end
	}

	public inline function clearReverb():Bool
	{
		return setReverb(0, 0, 0);
	}

	/**
	 * Lowers the bit depth and the sample rate for a retro sound.
	 *
	 * @param bits From `1` to `15`, or `0` to keep the bit depth.
	 * @param downsample Keeps every sample this many times, `1` to keep the sample rate.
	 */
	public function setBitcrush(bits:Int, downsample:Int = 1):Void
	{
		crushBits = bits;
		crushDownsample = downsample < 1 ? 1 : downsample;
		#if cpp
		MiniAudioNative.effectSetBitcrush(target, bits, crushDownsample);
		#end
	}

	public inline function clearBitcrush():Void
	{
		setBitcrush(0, 1);
	}

	/**
	 * Makes the sound like a radio or a phone call.
	 */
	public function radio(amount:Float = 1):Void
	{
		var clamped:Float = amount < 0 ? 0 : (amount > 1 ? 1 : amount);
		highPass = clamped <= 0 ? 0 : 300 + 400 * clamped;
		lowPass = clamped <= 0 ? 0 : 6000 - 3000 * clamped;
		drive = clamped * 0.3;
	}

	public function muffle(amount:Float):Void
	{
		var clamped:Float = amount < 0 ? 0 : (amount > 1 ? 1 : amount);
		lowPass = clamped <= 0 ? 0 : 20000 * Math.pow(0.0075, clamped);
	}

	public function clear():Void
	{
		@:bypassAccessor lowPass = 0;
		@:bypassAccessor highPass = 0;
		@:bypassAccessor gain = 1;
		echoDelay = 0;
		echoFeedback = 0;
		echoWet = 0;
		@:bypassAccessor drive = 0;
		lowGain = 0;
		midGain = 0;
		highGain = 0;
		reverbRoom = 0;
		reverbDamping = 0;
		reverbWet = 0;
		crushBits = 0;
		crushDownsample = 1;
		#if cpp
		MiniAudioNative.effectClear(target);
		#end
	}

	function set_lowPass(value:Float):Float
	{
		lowPass = value;
		#if cpp
		MiniAudioNative.effectSetLowPass(target, value, filterOrder);
		#end
		return value;
	}

	function set_highPass(value:Float):Float
	{
		highPass = value;
		#if cpp
		MiniAudioNative.effectSetHighPass(target, value, filterOrder);
		#end
		return value;
	}

	function set_filterOrder(value:Int):Int
	{
		filterOrder = value < 1 ? 1 : (value > 8 ? 8 : value);
		if (lowPass > 0) set_lowPass(lowPass);
		if (highPass > 0) set_highPass(highPass);
		return filterOrder;
	}

	function set_gain(value:Float):Float
	{
		gain = value < 0 ? 0 : value;
		#if cpp
		MiniAudioNative.effectSetGain(target, gain);
		#end
		return gain;
	}

	function set_drive(value:Float):Float
	{
		drive = value < 0 ? 0 : (value > 1 ? 1 : value);
		#if cpp
		MiniAudioNative.effectSetDrive(target, drive);
		#end
		return drive;
	}
}
