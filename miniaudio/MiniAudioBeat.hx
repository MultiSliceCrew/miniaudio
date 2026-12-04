package miniaudio;

class MiniAudioBeat
{
	public var sensitivity:Float = 1.4;
	public var minInterval:Float = 250;
	public var lowBands:Int = 3;
	public var bands:Int = 24;
	public var historySize:Int = 43;
	public var energy(default, null):Float = 0;
	public var average(default, null):Float = 0;
	public var beat(default, null):Bool = false;
	public var bpm(default, null):Float = 0;
	public var lastBeat(default, null):Float = -1;
	public var onBeat:Void->Void;

	var history:Array<Float> = [];
	var intervals:Array<Float> = [];
	var spectrum:Array<Float> = [];

	public function new(sensitivity:Float = 1.4, minInterval:Float = 250)
	{
		this.sensitivity = sensitivity;
		this.minInterval = minInterval;
	}

	public function update():Bool
	{
		beat = false;
		spectrum = MiniAudio.spectrum(bands, 20, 20000, spectrum);
		var count:Int = Std.int(Math.max(1, Math.min(lowBands, spectrum.length)));
		var sum:Float = 0;
		for (i in 0...count)
			sum += spectrum[i] * spectrum[i];
		energy = sum / count;
		if (history.length > 0)
		{
			var total:Float = 0;
			for (value in history)
				total += value;
			average = total / history.length;
		}
		var now:Float = haxe.Timer.stamp() * 1000;
		if (history.length >= Std.int(historySize / 4) && energy > average * sensitivity && energy > 0.0001 && (lastBeat < 0 || now - lastBeat >= minInterval))
		{
			if (lastBeat >= 0) addInterval(now - lastBeat);
			lastBeat = now;
			beat = true;
			if (onBeat != null) onBeat();
		}
		history.push(energy);
		while (history.length > historySize)
			history.shift();
		return beat;
	}

	public function reset():Void
	{
		history = [];
		intervals = [];
		energy = average = bpm = 0;
		lastBeat = -1;
		beat = false;
	}

	function addInterval(interval:Float):Void
	{
		if (interval > 2000) return;
		intervals.push(interval);
		while (intervals.length > 8)
			intervals.shift();
		var sorted:Array<Float> = intervals.copy();
		sorted.sort((a, b) -> a < b ? -1 : (a > b ? 1 : 0));
		var median:Float = sorted[Std.int(sorted.length / 2)];
		var value:Float = 60000 / median;
		while (value < 70)
			value *= 2;
		while (value > 200)
			value /= 2;
		bpm = Math.round(value * 10) / 10;
	}
}
