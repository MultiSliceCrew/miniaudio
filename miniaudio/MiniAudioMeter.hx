package miniaudio;

class MiniAudioMeter
{
	public var attack:Float = 0.01;
	public var release:Float = 0.3;
	public var peakHold:Float = 1.0;
	public var peakFall:Float = 0.6;
	public var floorDb:Float = -60;

	public var level(default, null):Float = 0;
	public var peak(default, null):Float = 0;
	public var clipped(default, null):Bool = false;
	public var levelDb(get, never):Float;
	public var peakDb(get, never):Float;
	public var normalized(get, never):Float;
	public var normalizedPeak(get, never):Float;

	var holdTimer:Float = 0;
	var clipTimer:Float = 0;

	public function new() {}

	public function update(input:Float, elapsed:Float):Float
	{
		final value:Float = Math.isNaN(input) ? 0 : Math.abs(input);
		final time:Float = value > level ? attack : release;
		final factor:Float = time <= 0 ? 1 : 1 - Math.exp(-elapsed / time);
		level += (value - level) * factor;
		if (value >= peak)
		{
			peak = value;
			holdTimer = peakHold;
		}
		else if (holdTimer > 0)
			holdTimer -= elapsed;
		else
			peak = Math.max(level, peak * Math.exp(-elapsed / Math.max(0.0001, peakFall)));
		if (value >= 1)
		{
			clipped = true;
			clipTimer = peakHold * 2;
		}
		else if (clipTimer > 0)
		{
			clipTimer -= elapsed;
			if (clipTimer <= 0)
				clipped = false;
		}
		return level;
	}

	public function reset():Void
	{
		level = 0;
		peak = 0;
		clipped = false;
		holdTimer = 0;
		clipTimer = 0;
	}

	public static inline function toDb(value:Float):Float
	{
		return value <= 0.000001 ? -120 : 20 * Math.log(value) / Math.log(10);
	}

	public function scale(db:Float):Float
	{
		return Math.max(0, Math.min(1, (db - floorDb) / -floorDb));
	}

	function get_levelDb():Float
	{
		return toDb(level);
	}

	function get_peakDb():Float
	{
		return toDb(peak);
	}

	function get_normalized():Float
	{
		return scale(levelDb);
	}

	function get_normalizedPeak():Float
	{
		return scale(peakDb);
	}
}
