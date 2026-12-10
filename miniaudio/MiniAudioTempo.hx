package miniaudio;

typedef MiniAudioTempoResult =
{
	var bpm:Float;
	var offset:Float;
	var confidence:Float;
}

class MiniAudioTempo
{
	public static function detect(lows:Array<Float>, highs:Array<Float>, lengthMilliseconds:Float, minBpm:Float = 70, maxBpm:Float = 210):Null<MiniAudioTempoResult>
	{
		var count:Int = Std.int(Math.min(lows.length, highs.length));
		if (count < 64 || lengthMilliseconds <= 0)
			return null;
		var step:Float = lengthMilliseconds / count;
		var onsets:Array<Float> = onsetCurve(lows, highs, count, step);
		var best:Float = 0;
		var bestScore:Float = -1;
		var total:Float = 0;
		var samples:Int = 0;
		var bpm:Float = minBpm;
		while (bpm <= maxBpm)
		{
			var score:Float = weighted(onsets, bpm, step);
			total += score;
			samples++;
			if (score > bestScore)
			{
				bestScore = score;
				best = bpm;
			}
			bpm += 0.5;
		}
		if (bestScore <= 0)
			return null;
		var fine:Float = best;
		var fineScore:Float = bestScore;
		var candidate:Float = best - 0.5;
		while (candidate <= best + 0.5)
		{
			var score:Float = weighted(onsets, candidate, step);
			if (score > fineScore)
			{
				fineScore = score;
				fine = candidate;
			}
			candidate += 0.01;
		}
		var rounded:Float = Math.round(fine);
		if (Math.abs(rounded - fine) <= 0.2 && weighted(onsets, rounded, step) >= fineScore * 0.95)
			fine = rounded;
		else
			fine = Math.round(fine * 100) / 100;
		var mean:Float = total / Math.max(1, samples);
		return {
			bpm: fine,
			offset: phase(onsets, fine, step),
			confidence: Math.max(0, Math.min(1, 1 - mean / fineScore))
		};
	}

	public static function onsetCurve(lows:Array<Float>, highs:Array<Float>, count:Int, step:Float):Array<Float>
	{
		var envelope:Array<Float> = [for (i in 0...count) Math.log(1 + 100 * Math.max(0, highs[i] - lows[i]))];
		var raw:Array<Float> = [0.0];
		for (i in 1...count)
			raw.push(Math.max(0, envelope[i] - envelope[i - 1]));
		var window:Int = Std.int(Math.max(1, 100 / step));
		var result:Array<Float> = [for (_ in 0...count) 0.0];
		var sum:Float = 0;
		for (i in 0...count)
		{
			sum += raw[i];
			if (i >= window * 2 + 1)
				sum -= raw[i - window * 2 - 1];
			var span:Int = Std.int(Math.min(i + 1, window * 2 + 1));
			var center:Int = i - window;
			if (center >= 0)
				result[center] = Math.max(0, raw[center] - sum / span);
		}
		return result;
	}

	static function correlation(onsets:Array<Float>, lag:Float):Float
	{
		var whole:Int = Std.int(lag);
		var fraction:Float = lag - whole;
		var sum:Float = 0;
		var limit:Int = onsets.length - whole - 1;
		for (i in 0...limit)
		{
			var value:Float = onsets[i];
			if (value <= 0)
				continue;
			sum += value * (onsets[i + whole] * (1 - fraction) + onsets[i + whole + 1] * fraction);
		}
		return limit > 0 ? sum / limit : 0;
	}

	static function weighted(onsets:Array<Float>, bpm:Float, step:Float):Float
	{
		var lag:Float = 60000 / bpm / step;
		var score:Float = correlation(onsets, lag) + 0.5 * correlation(onsets, lag * 2) + 0.25 * correlation(onsets, lag * 4);
		var octave:Float = Math.log(bpm / 125) / Math.log(2);
		return score * Math.exp(-0.5 * octave * octave / 0.8);
	}

	static function phase(onsets:Array<Float>, bpm:Float, step:Float):Float
	{
		var period:Float = 60000 / bpm / step;
		var bestPhase:Float = 0;
		var bestSum:Float = -1;
		var phaseStep:Float = Math.max(0.25, period / 200);
		var current:Float = 0;
		while (current < period)
		{
			var sum:Float = 0;
			var position:Float = current;
			while (position < onsets.length - 1)
			{
				var index:Int = Std.int(position);
				var fraction:Float = position - index;
				sum += onsets[index] * (1 - fraction) + onsets[index + 1] * fraction;
				position += period;
			}
			if (sum > bestSum)
			{
				bestSum = sum;
				bestPhase = current;
			}
			current += phaseStep;
		}
		return bestPhase * step;
	}
}
