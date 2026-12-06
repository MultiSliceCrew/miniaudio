package miniaudio;

enum MiniAudioProbeState
{
	IDLE;
	LISTENING;
	WAITING;
	DONE;
	FAILED(reason:String);
}

class MiniAudioLatencyProbe
{
	public var rounds:Int = 6;
	public var threshold:Float = 0.25;
	public var frequency:Float = 1500;
	public var volume:Float = 0.9;
	public var clickMilliseconds:Float = 30;
	public var gapMilliseconds:Float = 450;
	public var timeoutMilliseconds:Float = 900;
	public var device:Int = -1;

	public var state(default, null):MiniAudioProbeState = IDLE;
	public var results(default, null):Array<Float> = [];
	public var failures(default, null):Int = 0;
	public var noiseFloor(default, null):Float = 0;
	public var onRound:Null<(round:Int, roundTrip:Float) -> Void> = null;
	public var onComplete:Null<MiniAudioLatencyProbe->Void> = null;

	public var roundTrip(get, never):Float;
	public var inputPeriod(get, never):Float;
	public var outputLatency(get, never):Float;
	public var spread(get, never):Float;
	public var running(get, never):Bool;

	var tone:Null<MiniAudioSound> = null;
	var expectedAt:Float = 0;
	var startedAt:Float = 0;
	var round:Int = 0;
	var settle:Float = 0;
	var ownsMicrophone:Bool = false;

	public function new() {}

	public function start():Bool
	{
		#if cpp
		stop();
		results = [];
		failures = 0;
		round = 0;
		noiseFloor = 0;
		if (!MiniAudio.ready && !MiniAudio.init()) return fail('audio engine unavailable');
		if (!MiniAudioMicrophone.active)
		{
			if (!MiniAudioMicrophone.start(null, device, 48000, 1)) return fail('microphone unavailable');
			ownsMicrophone = true;
		}
		tone = MiniAudioSound.tone(frequency, SINE, volume);
		if (tone == null || !tone.valid) return fail('could not create the click');
		state = LISTENING;
		settle = 400;
		startedAt = MiniAudioNative.wallTime();
		return true;
		#else
		return fail('needs a native target');
		#end
	}

	public function stop():Void
	{
		#if cpp
		MiniAudioNative.probeDisarm();
		#end
		if (tone != null)
		{
			tone.destroy();
			tone = null;
		}
		if (ownsMicrophone)
		{
			MiniAudioMicrophone.stop();
			ownsMicrophone = false;
		}
		if (running) state = IDLE;
	}

	public function update():Void
	{
		#if cpp
		switch (state)
		{
			case LISTENING:
				var level:Float = MiniAudioMicrophone.level;
				if (level > noiseFloor) noiseFloor = level;
				if (MiniAudioNative.wallTime() - startedAt < settle) return;
				if (noiseFloor * 2.5 > threshold) threshold = Math.min(0.9, noiseFloor * 2.5);
				next();
			case WAITING:
				var detected:Float = MiniAudioNative.probeResult();
				var now:Float = MiniAudioNative.wallTime();
				if (detected > 0)
				{
					var value:Float = detected - expectedAt;
					if (value > 0 && value < timeoutMilliseconds)
					{
						results.push(value);
						if (onRound != null) onRound(round, value);
					}
					else
						failures++;
					advance();
				}
				else if (now - expectedAt > timeoutMilliseconds)
				{
					MiniAudioNative.probeDisarm();
					failures++;
					advance();
				}
			default:
		}
		#end
	}

	function advance():Void
	{
		round++;
		if (round >= rounds || failures > rounds / 2)
		{
			finish();
			return;
		}
		next();
	}

	function next():Void
	{
		#if cpp
		var at:Float = MiniAudio.time + gapMilliseconds;
		tone.playAt(at);
		tone.stopAt(at + clickMilliseconds, 3);
		expectedAt = MiniAudioNative.engineWallAt(at);
		if (expectedAt <= 0)
		{
			fail('the output clock is not running');
			return;
		}
		MiniAudioNative.probeArm(threshold);
		state = WAITING;
		#end
	}

	function finish():Void
	{
		var success:Bool = results.length >= Math.ceil(rounds / 2);
		stopDevices();
		state = success ? DONE : FAILED('not enough clicks were heard, ${results.length} of $rounds');
		if (onComplete != null) onComplete(this);
	}

	function stopDevices():Void
	{
		#if cpp
		MiniAudioNative.probeDisarm();
		#end
		if (tone != null)
		{
			tone.destroy();
			tone = null;
		}
		if (ownsMicrophone)
		{
			MiniAudioMicrophone.stop();
			ownsMicrophone = false;
		}
	}

	function fail(reason:String):Bool
	{
		stopDevices();
		state = FAILED(reason);
		if (onComplete != null) onComplete(this);
		return false;
	}

	public function toString():String
	{
		return switch (state)
		{
			case DONE: 'round trip ${Math.round(roundTrip)}ms, output about ${Math.round(outputLatency)}ms, spread ${Math.round(spread)}ms, ${results.length} clicks';
			case FAILED(reason): 'failed: $reason';
			case WAITING | LISTENING: 'measuring ${round + 1}/$rounds';
			default: 'idle';
		}
	}

	function get_roundTrip():Float
	{
		if (results.length == 0) return 0;
		var sorted:Array<Float> = results.copy();
		sorted.sort((a, b) -> a < b ? -1 : (a > b ? 1 : 0));
		var middle:Int = Std.int(sorted.length / 2);
		return sorted.length % 2 == 1 ? sorted[middle] : (sorted[middle - 1] + sorted[middle]) / 2;
	}

	function get_inputPeriod():Float
	{
		#if cpp
		return MiniAudioNative.capturePeriod();
		#else
		return 0;
		#end
	}

	function get_outputLatency():Float
	{
		return Math.max(0, roundTrip - inputPeriod);
	}

	function get_spread():Float
	{
		if (results.length < 2) return 0;
		var low:Float = results[0];
		var high:Float = results[0];
		for (value in results)
		{
			if (value < low) low = value;
			if (value > high) high = value;
		}
		return high - low;
	}

	function get_running():Bool
	{
		return state == LISTENING || state == WAITING;
	}
}
