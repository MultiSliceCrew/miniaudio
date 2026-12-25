package miniaudio;

/**
 * Gives the audio device a bigger buffer when the sound crackles, so each phone or computer ends up with the
 * smallest delay it can handle. The sounds keep playing, with a gap of a few milliseconds when it changes.
 *
 * It is off by default. Set `enabled` after `MiniAudio.init()`.
 */
class MiniAudioStability
{
	public static var enabled(default, set):Bool = false;

	/**
	 * The biggest buffer it may ask for, in milliseconds.
	 */
	public static var maxPeriod:Int = 40;

	/**
	 * How many problems within `window` seconds make it change the buffer. A problem is a block of sound that was
	 * asked for too late, or that took longer to make than to play.
	 */
	public static var tolerance:Int = 3;

	public static var window:Float = 5;

	/**
	 * How many times the buffer grew.
	 */
	public static var changes(default, null):Int = 0;

	/**
	 * Called with the new size of the buffer in milliseconds, for example to save it for the next start, or to
	 * change the offset of a rhythm game.
	 */
	public static var onChange:Null<Int->Void> = null;

	static var started:Float = 0;
	static var problems:Int = 0;

	/**
	 * Changes the size of the buffer while everything keeps playing. 0 leaves it to the system.
	 *
	 * @return Whether the device accepted it
	 */
	public static function setPeriod(milliseconds:Int):Bool
	{
		#if cpp
		if (!MiniAudio.ready) return false;
		final done:Bool = MiniAudioNative.deviceSetPeriod(milliseconds);
		restart();
		return done;
		#else
		return false;
		#end
	}

	/**
	 * The size that would follow the current one, or 0 if it can't grow more.
	 */
	public static function nextPeriod():Int
	{
		final current:Float = MiniAudio.outputPeriod;
		if (current <= 0 || current >= maxPeriod) return 0;
		final wanted:Int = Math.ceil(Math.max(current * 1.5, current + 3));
		return wanted > maxPeriod ? maxPeriod : wanted;
	}

	@:allow(miniaudio.MiniAudio)
	static function update():Void
	{
		#if cpp
		if (!enabled || !MiniAudio.ready || MiniAudio.suspended) return;
		final now:Float = haxe.Timer.stamp();
		final total:Int = count();
		if (total < problems)
		{
			restart();
			return;
		}
		if (total - problems >= tolerance)
		{
			final next:Int = nextPeriod();
			if (next > 0 && setPeriod(next))
			{
				changes++;
				if (onChange != null) onChange(next);
			}
			else restart();
			return;
		}
		if (now - started > window) restart();
		#end
	}

	static function restart():Void
	{
		started = haxe.Timer.stamp();
		problems = count();
	}

	static function count():Int
	{
		#if cpp
		return MiniAudio.ready ? MiniAudioNative.engineOverloads() + MiniAudioNative.engineLateCallbacks() : 0;
		#else
		return 0;
		#end
	}

	static function set_enabled(value:Bool):Bool
	{
		if (value && !enabled) restart();
		return enabled = value;
	}
}
