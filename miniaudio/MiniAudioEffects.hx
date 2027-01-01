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
	public var centerCut(default, null):Float = 0;
	public var virtualBass(default, null):Float = 0;
	public var crossfeed(default, null):Float = 0;
	public var orbit(default, null):Float = 0;
	public var orbitAngle(get, never):Float;
	public var reduction(get, never):Float;
	public var bandCount(get, never):Int;
	public var gateThreshold(default, null):Float = 0;
	public var distortion(default, null):MiniAudioDistortion = SOFT;
	public var distortionAmount(default, null):Float = 0;
	public var distortionMix(default, null):Float = 0;

	/**
	 * Moves the tone up or down in semitones without changing the speed, from `-24` to `24`. Adds about 60 to 80 ms of delay while it's on.
	 */
	public var pitchShift(default, set):Float = 0;

	public var autoPanRate(default, null):Float = 0;
	public var autoPanDepth(default, null):Float = 0;
	public var phaserMix(default, null):Float = 0;

	var bands:Array<Bool> = [for (i in 0...MAX_BANDS) false];

	public static inline var MAX_BANDS:Int = 8;
	public static inline var GRAPHIC_BANDS:Int = 10;

	/**
	 * Gains in dB of the ten band graphic equalizer, from 31 Hz to 16 kHz.
	 */
	public var graphicEq(default, null):Array<Float> = [for (_ in 0...10) 0.0];

	public var lookaheadOn(default, null):Bool = false;
	public var convolutionOn(default, null):Bool = false;
	public var convolutionWet(default, null):Float = 0;
	public var convolutionDry(default, null):Float = 1;

	@:allow(miniaudio.MiniAudio)
	@:allow(miniaudio.MiniAudioGroup)
	@:allow(miniaudio.MiniAudioChain)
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

	/**
	 * Sets one band of the parametric equalizer, from `0` to `7`. Bands run after the three band equalizer.
	 *
	 * @param gainDb Boost or cut for `PEAK`, `LOW_SHELF` and `HIGH_SHELF`. Those turn off at `0`.
	 * @param q How narrow the band is. `0.707` is a gentle curve, higher is narrower.
	 */
	public function setBand(index:Int, type:MiniAudioFilter, frequency:Float, gainDb:Float = 0, q:Float = 0.707):Bool
	{
		if (index < 0 || index >= MAX_BANDS) return false;
		var on:Bool = !((type == PEAK || type == LOW_SHELF || type == HIGH_SHELF) && gainDb == 0);
		bands[index] = on;
		#if cpp
		return MiniAudioNative.effectSetBand(target, index, type, frequency, gainDb, q);
		#else
		return false;
		#end
	}

	public function clearBand(index:Int):Bool
	{
		if (index < 0 || index >= MAX_BANDS) return false;
		bands[index] = false;
		#if cpp
		return MiniAudioNative.effectSetBand(target, index, -1, 0, 0, 1);
		#else
		return false;
		#end
	}

	public function clearBands():Void
	{
		for (i in 0...MAX_BANDS)
			bands[i] = false;
		#if cpp
		MiniAudioNative.effectClearBands(target);
		#end
	}

	/**
	 * Mutes the sound while it's quieter than the threshold, to cut hiss and room noise from a microphone or vocals.
	 *
	 * @param rangeDb How much the gate lowers the sound when closed. `-80` or lower silences it.
	 * @param holdMilliseconds How long the gate stays open after the sound drops.
	 */
	public function setGate(thresholdDb:Float = -40, rangeDb:Float = -80, attackMilliseconds:Float = 2, holdMilliseconds:Float = 50, releaseMilliseconds:Float = 120):Bool
	{
		gateThreshold = thresholdDb > 0 ? 0 : thresholdDb;
		#if cpp
		return MiniAudioNative.effectSetGate(target, gateThreshold, rangeDb, attackMilliseconds, holdMilliseconds, releaseMilliseconds);
		#else
		return false;
		#end
	}

	public inline function clearGate():Void
	{
		setGate(0, 0, 0, 0, 0);
	}

	/**
	 * Distorts the sound. `SOFT` is like `drive`, `HARD` clips, `FOLD` folds the wave back, `FUZZ` is asymmetric and buzzy, `TUBE` is warm.
	 *
	 * @param amount From `0` to `1`.
	 * @param mix How much of the distorted sound is heard, from `0` to `1`.
	 */
	public function setDistortion(mode:MiniAudioDistortion, amount:Float = 0.5, mix:Float = 1):Void
	{
		distortion = mode;
		distortionAmount = amount < 0 ? 0 : (amount > 1 ? 1 : amount);
		distortionMix = mix < 0 ? 0 : (mix > 1 ? 1 : mix);
		#if cpp
		MiniAudioNative.effectSetDistortion(target, mode, distortionAmount, distortionMix);
		#end
	}

	public inline function clearDistortion():Void
	{
		setDistortion(SOFT, 0, 0);
	}

	public function setCenterCut(amount:Float = 1, lowHz:Float = 120, highHz:Float = 9000):Void
	{
		centerCut = amount < 0 ? 0 : (amount > 1 ? 1 : amount);
		#if cpp
		MiniAudioNative.effectSetCenterCut(target, centerCut, lowHz, highHz);
		#end
	}

	public inline function clearCenterCut():Void
	{
		setCenterCut(0);
	}

	public function setVirtualBass(amount:Float = 1, cutoffHz:Float = 150, cut:Bool = true):Void
	{
		virtualBass = amount < 0 ? 0 : (amount > 2 ? 2 : amount);
		#if cpp
		MiniAudioNative.effectSetVirtualBass(target, virtualBass, cutoffHz, cut);
		#end
	}

	public inline function clearVirtualBass():Void
	{
		setVirtualBass(0);
	}

	public function setCrossfeed(amount:Float = 0.6, cutoffHz:Float = 700):Void
	{
		crossfeed = amount < 0 ? 0 : (amount > 1 ? 1 : amount);
		#if cpp
		MiniAudioNative.effectSetCrossfeed(target, crossfeed, cutoffHz);
		#end
	}

	public inline function clearCrossfeed():Void
	{
		setCrossfeed(0);
	}

	public function setOrbit(secondsPerTurn:Float = 8, amount:Float = 1):Void
	{
		orbit = secondsPerTurn == 0 || amount <= 0 ? 0 : (amount > 1 ? 1 : amount);
		#if cpp
		MiniAudioNative.effectSetOrbit(target, orbit, 0, secondsPerTurn == 0 ? 0 : 360 / secondsPerTurn);
		#end
	}

	public function setDirection(degrees:Float, amount:Float = 1):Void
	{
		orbit = amount < 0 ? 0 : (amount > 1 ? 1 : amount);
		#if cpp
		MiniAudioNative.effectSetOrbit(target, orbit, degrees, 0);
		#end
	}

	public inline function clearOrbit():Void
	{
		setOrbit(0, 0);
	}

	function get_orbitAngle():Float
	{
		#if cpp
		final angle:Float = MiniAudioNative.effectOrbitAngle(target) % 360;
		return angle < 0 ? angle + 360 : angle;
		#else
		return 0;
		#end
	}

	public function adaptTo(route:MiniAudioSystem.MiniAudioRoute, amount:Float = 1):Void
	{
		setVirtualBass(route == SPEAKER || route == EARPIECE ? amount : 0, route == EARPIECE ? 260 : 170);
		setCrossfeed(route == HEADPHONES || route == USB ? 0.6 * amount : 0);
	}

	/**
	 * Moves the sound from left to right and back.
	 */
	public function setAutoPan(rateHz:Float = 0.5, depth:Float = 1):Void
	{
		autoPanRate = rateHz < 0 ? 0 : rateHz;
		autoPanDepth = depth < 0 ? 0 : (depth > 1 ? 1 : depth);
		#if cpp
		MiniAudioNative.effectSetAutoPan(target, autoPanRate, autoPanDepth);
		#end
	}

	public inline function clearAutoPan():Void
	{
		setAutoPan(0, 0);
	}

	/**
	 * A six stage phaser that sweeps notches through the sound.
	 */
	public function setPhaser(rateHz:Float = 0.4, depth:Float = 0.7, feedback:Float = 0.5, mix:Float = 0.6):Void
	{
		phaserMix = mix < 0 ? 0 : (mix > 1 ? 1 : mix);
		#if cpp
		MiniAudioNative.effectSetPhaser(target, rateHz, depth, feedback, phaserMix);
		#end
	}

	public inline function clearPhaser():Void
	{
		setPhaser(0, 0, 0, 0);
	}

	/**
	 * Cuts the lows and highs and boosts the middle, like an old telephone.
	 */
	public function telephone(amount:Float = 1):Void
	{
		var clamped:Float = amount < 0 ? 0 : (amount > 1 ? 1 : amount);
		if (clamped <= 0)
		{
			clearBand(6);
			clearBand(7);
			clearDistortion();
			return;
		}
		setBand(6, BAND_PASS, 1500, 0, 0.5 + clamped);
		setBand(7, PEAK, 1800, 6 * clamped, 1.2);
		setDistortion(HARD, 0.3 * clamped, 0.5);
	}

	/**
	 * A higher, faster sounding voice without changing the speed.
	 */
	public inline function chipmunk(semitones:Float = 7):Void
	{
		pitchShift = semitones;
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
		centerCut = 0;
		virtualBass = 0;
		crossfeed = 0;
		orbit = 0;
		for (i in 0...MAX_BANDS)
			bands[i] = false;
		gateThreshold = 0;
		distortion = SOFT;
		distortionAmount = 0;
		distortionMix = 0;
		@:bypassAccessor pitchShift = 0;
		autoPanRate = 0;
		autoPanDepth = 0;
		phaserMix = 0;
		for (i in 0...GRAPHIC_BANDS)
			graphicEq[i] = 0;
		lookaheadOn = false;
		convolutionOn = false;
		convolutionWet = 0;
		convolutionDry = 1;
		#if cpp
		MiniAudioNative.effectClear(target);
		for (i in 0...GRAPHIC_BANDS)
			MiniAudioNative.effectSetGraphicBand(target, i, 0);
		MiniAudioNative.effectSetLookaheadLimiter(target, 0, 0, 0);
		MiniAudioNative.effectSetConvolution(target, null, 0, 0, 1, 0);
		#end
	}

	/**
	 * The centre frequency of a graphic equalizer band.
	 */
	public static function graphicFrequency(index:Int):Float
	{
		return index >= 0 && index < GRAPHIC_BANDS ? 31.25 * Math.pow(2, index) : 0;
	}

	/**
	 * Sets one band of the ten band graphic equalizer (31 Hz, 62 Hz, 125 Hz ... 16 kHz) in dB.
	 */
	public function setGraphicBand(index:Int, gainDb:Float):Bool
	{
		if (index < 0 || index >= GRAPHIC_BANDS) return false;
		graphicEq[index] = gainDb;
		#if cpp
		return MiniAudioNative.effectSetGraphicBand(target, index, gainDb);
		#else
		return false;
		#end
	}

	/**
	 * Sets all ten graphic equalizer bands at once.
	 */
	public function setGraphicEq(gainsDb:Array<Float>):Bool
	{
		var ok:Bool = true;
		for (i in 0...GRAPHIC_BANDS)
			ok = setGraphicBand(i, gainsDb != null && i < gainsDb.length ? gainsDb[i] : 0) && ok;
		return ok;
	}

	/**
	 * A limiter that looks `lookaheadMilliseconds` ahead, so it turns the volume down before a peak arrives
	 * instead of clipping it. The output is delayed by the lookahead. `lookaheadMilliseconds` 0 turns it off.
	 */
	public function setLookaheadLimiter(ceilingDb:Float = -1, lookaheadMilliseconds:Float = 5, releaseMilliseconds:Float = 120):Bool
	{
		lookaheadOn = lookaheadMilliseconds > 0 && releaseMilliseconds > 0;
		#if cpp
		return MiniAudioNative.effectSetLookaheadLimiter(target, ceilingDb, lookaheadMilliseconds, releaseMilliseconds);
		#else
		return false;
		#end
	}

	/**
	 * The delay the lookahead limiter adds, in milliseconds.
	 */
	public var lookaheadLatency(get, never):Float;

	function get_lookaheadLatency():Float
	{
		#if cpp
		return MiniAudioNative.effectLookaheadLatency(target);
		#else
		return 0;
		#end
	}

	/**
	 * Convolution reverb from an impulse response file (WAV, FLAC, MP3 or OGG): a recording of a real room,
	 * hall or spring. The response is cut at `maxSeconds`. `wet` 0 turns it off.
	 */
	public function setConvolution(impulse:haxe.io.Bytes, wet:Float = 0.35, dry:Float = 1, maxSeconds:Float = 2):Bool
	{
		#if cpp
		var ok:Bool = impulse != null && impulse.length > 0 && wet > 0
			? MiniAudioNative.effectSetConvolution(target, cpp.Pointer.arrayElem(impulse.getData(), 0).constRaw, impulse.length, wet, dry, maxSeconds)
			: MiniAudioNative.effectSetConvolution(target, null, 0, 0, 1, 0);
		convolutionOn = ok && impulse != null && wet > 0;
		convolutionWet = convolutionOn ? wet : 0;
		convolutionDry = convolutionOn ? dry : 1;
		return ok;
		#else
		return false;
		#end
	}

	/**
	 * Convolution reverb with a generated room of `seconds` length. `damping` from 0 to 1 darkens the tail.
	 */
	public function setConvolutionRoom(seconds:Float = 1.6, damping:Float = 0.5, wet:Float = 0.3, dry:Float = 1, seed:Int = 1):Bool
	{
		#if cpp
		var ok:Bool = MiniAudioNative.effectSetConvolutionRoom(target, seconds, damping, wet, dry, seed);
		convolutionOn = ok && seconds > 0 && wet > 0;
		convolutionWet = convolutionOn ? wet : 0;
		convolutionDry = convolutionOn ? dry : 1;
		return ok;
		#else
		return false;
		#end
	}

	/**
	 * Changes the mix of the loaded convolution reverb without loading it again.
	 */
	public function setConvolutionMix(wet:Float, dry:Float = 1):Bool
	{
		#if cpp
		var ok:Bool = MiniAudioNative.effectSetConvolutionMix(target, wet, dry);
		if (ok)
		{
			convolutionWet = wet;
			convolutionDry = dry;
		}
		return ok;
		#else
		return false;
		#end
	}

	public function clearConvolution():Bool
	{
		return setConvolution(null, 0);
	}

	/**
	 * Length in milliseconds of the loaded impulse response.
	 */
	public var convolutionLength(get, never):Float;

	function get_convolutionLength():Float
	{
		#if cpp
		return MiniAudioNative.effectConvolutionLength(target);
		#else
		return 0;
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

	function set_pitchShift(value:Float):Float
	{
		pitchShift = value < -24 ? -24 : (value > 24 ? 24 : value);
		#if cpp
		MiniAudioNative.effectSetPitchShift(target, pitchShift);
		#end
		return pitchShift;
	}

	function get_bandCount():Int
	{
		var count:Int = 0;
		for (on in bands)
			if (on) count++;
		return count;
	}
}
