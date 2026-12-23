package miniaudio;

typedef MiniAudioGrid =
{
	var bpm:Float;
	@:optional var offset:Float;
	@:optional var beatsPerBar:Int;
}

typedef MiniAudioTransitionOptions =
{
	@:optional var beats:Float;
	@:optional var align:Int;
	@:optional var volume:Float;
	@:optional var startAt:Float;
	@:optional var matchTempo:Bool;
	@:optional var maxStretch:Float;
	@:optional var onComplete:Void->Void;
}

class MiniAudioTransition
{
	public static var active(get, never):Int;

	static var running:Array<MiniAudioTransition> = [];

	public var from(default, null):MiniAudioSound;
	public var to(default, null):MiniAudioSound;
	public var startsAt(default, null):Float;
	public var milliseconds(default, null):Float;
	public var finished(default, null):Bool = false;

	var speed:Float;
	var onComplete:Void->Void;

	function new(from:MiniAudioSound, to:MiniAudioSound, startsAt:Float, milliseconds:Float, speed:Float, onComplete:Void->Void)
	{
		this.from = from;
		this.to = to;
		this.startsAt = startsAt;
		this.milliseconds = milliseconds;
		this.speed = speed;
		this.onComplete = onComplete;
	}

	public static function nextBeat(time:Float, grid:MiniAudioGrid, beats:Int = 1, margin:Float = 0):Float
	{
		if (grid == null || grid.bpm <= 0) return time + margin;
		var length:Float = 60000 / grid.bpm * Math.max(1, beats);
		var offset:Float = grid.offset ?? 0;
		return offset + Math.ceil((time + margin - offset) / length - 0.000001) * length;
	}

	public static function tempoRatio(from:MiniAudioGrid, to:MiniAudioGrid, maxStretch:Float = 0.12):Float
	{
		if (from == null || to == null || from.bpm <= 0 || to.bpm <= 0) return 1;
		var best:Float = 1;
		var distance:Float = Math.POSITIVE_INFINITY;
		for (multiple in [0.5, 1.0, 2.0])
		{
			var ratio:Float = from.bpm * multiple / to.bpm;
			if (Math.abs(ratio - 1) < distance)
			{
				distance = Math.abs(ratio - 1);
				best = ratio;
			}
		}
		return distance <= maxStretch ? best : 1;
	}

	public static function start(from:MiniAudioSound, to:MiniAudioSound, fromGrid:MiniAudioGrid, ?toGrid:MiniAudioGrid, ?options:MiniAudioTransitionOptions):MiniAudioTransition
	{
		if (to == null) return null;
		var beats:Float = options?.beats ?? 4;
		var volume:Float = options?.volume ?? 1;
		var rate:Float = from != null && from.playing ? from.speed * from.pitch : 0;
		var beat:Float = fromGrid != null && fromGrid.bpm > 0 ? 60000 / fromGrid.bpm : 500;
		var length:Float = Math.max(1, beats * beat / (rate > 0 ? rate : 1));
		var now:Float = MiniAudio.time;
		var at:Float = now + 30;
		if (rate > 0)
		{
			var position:Float = from.time;
			var align:Int = options?.align ?? fromGrid?.beatsPerBar ?? 4;
			at = now + (nextBeat(position, fromGrid, align, 30 * rate) - position) / rate;
		}

		var ratio:Float = options?.matchTempo ?? true ? tempoRatio(fromGrid, toGrid, options?.maxStretch ?? 0.12) * (rate > 0 ? rate : 1) : 1;
		to.time = options?.startAt ?? Math.max(0, toGrid?.offset ?? 0);
		to.speed = ratio;
		to.playAt(at);
		to.fade(0, volume, length);
		if (rate > 0) from.stopAt(at + length, length);

		var transition:MiniAudioTransition = new MiniAudioTransition(from, to, at, length, ratio, options?.onComplete);
		running.push(transition);
		return transition;
	}

	public function cancel():Void
	{
		finished = true;
		running.remove(this);
	}

	@:allow(miniaudio.MiniAudio)
	static function update():Void
	{
		if (running.length == 0) return;
		var now:Float = MiniAudio.time;
		for (transition in running.copy())
			transition.advance(now);
	}

	function advance(now:Float):Void
	{
		var done:Float = (now - startsAt) / milliseconds;
		if (done < 1) return;
		if (speed != 1 && to.valid)
		{
			var settle:Float = Math.min(1, done - 1);
			to.speed = speed + (1 - speed) * settle;
			if (settle < 1) return;
		}
		finished = true;
		running.remove(this);
		if (onComplete != null) onComplete();
	}

	static inline function get_active():Int
	{
		return running.length;
	}
}
