package miniaudio;

class MiniAudioCalibrator
{
	public var capacity(default, null):Int;
	public var tolerance:Float = 4;
	public var minSamples:Int = 24;
	public var outlierLimit:Float = 120;

	public var offset(default, null):Float = 0;
	public var jitter(default, null):Float = 0;
	public var confidence(default, null):Float = 0;
	public var calibrated(default, null):Bool = false;
	public var count(get, never):Int;
	public var last(default, null):Float = 0;
	public var rejected(default, null):Int = 0;
	public var onCalibrated:Null<MiniAudioCalibrator->Void> = null;

	var samples:Array<Float> = [];
	var head:Int = 0;
	var filled:Int = 0;

	public function new(capacity:Int = 120)
	{
		this.capacity = capacity < 8 ? 8 : capacity;
	}

	public function add(drift:Float):Bool
	{
		if (Math.isNaN(drift))
			return false;
		if (filled >= minSamples && Math.abs(drift - offset) > outlierLimit)
		{
			rejected++;
			return false;
		}
		last = drift;
		if (filled < capacity)
		{
			samples.push(drift);
			filled++;
		}
		else
		{
			samples[head] = drift;
			head = (head + 1) % capacity;
		}
		solve();
		return true;
	}

	public function history():Array<Float>
	{
		if (filled < capacity)
			return samples.copy();
		return [for (i in 0...capacity) samples[(head + i) % capacity]];
	}

	public function reset():Void
	{
		samples.resize(0);
		head = 0;
		filled = 0;
		offset = 0;
		jitter = 0;
		confidence = 0;
		calibrated = false;
		rejected = 0;
		last = 0;
	}

	function solve():Void
	{
		final sorted:Array<Float> = samples.copy();
		sorted.sort((a, b) -> a < b ? -1 : (a > b ? 1 : 0));
		offset = median(sorted);
		final deviations:Array<Float> = [for (value in sorted) Math.abs(value - offset)];
		deviations.sort((a, b) -> a < b ? -1 : (a > b ? 1 : 0));
		jitter = median(deviations) * 1.4826;
		final fill:Float = Math.min(1, filled / minSamples);
		final steadiness:Float = 1 / (1 + jitter / Math.max(0.001, tolerance));
		confidence = fill * steadiness;
		final was:Bool = calibrated;
		calibrated = filled >= minSamples && jitter <= tolerance;
		if (calibrated && !was && onCalibrated != null)
			onCalibrated(this);
	}

	static function median(sorted:Array<Float>):Float
	{
		if (sorted.length == 0)
			return 0;
		final middle:Int = sorted.length >> 1;
		return sorted.length % 2 == 1 ? sorted[middle] : (sorted[middle - 1] + sorted[middle]) / 2;
	}

	function get_count():Int
	{
		return filled;
	}
}
