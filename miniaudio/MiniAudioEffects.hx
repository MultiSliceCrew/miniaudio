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
	public var compressorThreshold(default, null):Float = 0;
	public var compressorRatio(default, null):Float = 1;
	public var limiterCeiling(default, null):Float = 0;
	public var limiterOn(default, null):Bool = false;
	public var chorusMix(default, null):Float = 0;
	public var tremoloRate(default, null):Float = 0;
	public var tremoloDepth(default, null):Float = 0;
	public var width(default, set):Float = 1;
	public var reduction(get, never):Float;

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

	public function setCompressor(thresholdDb:Float = -18, ratio:Float = 4, attackMilliseconds:Float = 10, releaseMilliseconds:Float = 120, makeupDb:Float = 0, kneeDb:Float = 6):Bool
	{
		compressorThreshold = thresholdDb > 0 ? 0 : thresholdDb;
		compressorRatio = ratio < 1 ? 1 : ratio;
		#if cpp
		return MiniAudioNative.effectSetCompressor(target, compressorThreshold, compressorRatio, attackMilliseconds, releaseMilliseconds, makeupDb, kneeDb);
		#else
		return false;
		#end
	}

	public inline function clearCompressor():Void
	{
		setCompressor(0, 1, 0, 0, 0, 0);
	}

	public function setLimiter(ceilingDb:Float = -1, releaseMilliseconds:Float = 80):Bool
	{
		limiterCeiling = ceilingDb > 0 ? 0 : ceilingDb;
		limiterOn = releaseMilliseconds > 0;
		#if cpp
		return MiniAudioNative.effectSetLimiter(target, limiterCeiling, releaseMilliseconds);
		#else
		return false;
		#end
	}

	public inline function clearLimiter():Void
	{
		setLimiter(0, 0);
	}

	public function setChorus(rateHz:Float = 1.2, depthMilliseconds:Float = 3, delayMilliseconds:Float = 15, feedback:Float = 0.1, mix:Float = 0.5):Bool
	{
		chorusMix = mix < 0 ? 0 : (mix > 1 ? 1 : mix);
		#if cpp
		return MiniAudioNative.effectSetChorus(target, rateHz, depthMilliseconds, delayMilliseconds, feedback, chorusMix);
		#else
		return false;
		#end
	}

	public inline function flanger(rateHz:Float = 0.25, feedback:Float = 0.6, mix:Float = 0.5):Bool
	{
		return setChorus(rateHz, 2.5, 1, feedback, mix);
	}

	public inline function clearChorus():Void
	{
		setChorus(0, 0, 0, 0, 0);
	}

	public function setTremolo(rateHz:Float, depth:Float = 0.5):Void
	{
		tremoloRate = rateHz < 0 ? 0 : rateHz;
		tremoloDepth = depth < 0 ? 0 : (depth > 1 ? 1 : depth);
		#if cpp
		MiniAudioNative.effectSetTremolo(target, tremoloRate, tremoloDepth);
		#end
	}

	public inline function clearTremolo():Void
	{
		setTremolo(0, 0);
	}

	public function master(loudness:Float = 1):Void
	{
		var amount:Float = loudness < 0 ? 0 : (loudness > 1 ? 1 : loudness);
		setCompressor(-24 + 12 * (1 - amount), 2 + 2 * amount, 15, 150, 4 * amount, 8);
		setLimiter(-1, 60);
	}

	public function underwater(amount:Float = 1):Void
	{
		var clamped:Float = amount < 0 ? 0 : (amount > 1 ? 1 : amount);
		muffle(clamped * 0.85);
		if (clamped <= 0) clearChorus();
		else setChorus(0.6, 4 * clamped, 18, 0.3, 0.5 * clamped);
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
		compressorThreshold = 0;
		compressorRatio = 1;
		limiterCeiling = 0;
		limiterOn = false;
		chorusMix = 0;
		tremoloRate = 0;
		tremoloDepth = 0;
		@:bypassAccessor width = 1;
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

	function set_width(value:Float):Float
	{
		width = value < 0 ? 0 : (value > 3 ? 3 : value);
		#if cpp
		MiniAudioNative.effectSetWidth(target, width);
		#end
		return width;
	}

	function get_reduction():Float
	{
		#if cpp
		return MiniAudioNative.effectGetReduction(target);
		#else
		return 0;
		#end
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
