package miniaudio;

enum abstract MiniAudioRoute(Int) from Int to Int
{
	var UNKNOWN = 0;
	var SPEAKER = 1;
	var HEADPHONES = 2;
	var BLUETOOTH = 3;
	var USB = 4;
	var HDMI = 5;
	var EARPIECE = 6;

	public var wireless(get, never):Bool;

	inline function get_wireless():Bool
	{
		return this == BLUETOOTH;
	}

	public function toString():String
	{
		return switch ((cast this : MiniAudioRoute))
		{
			case SPEAKER: "speaker";
			case HEADPHONES: "headphones";
			case BLUETOOTH: "bluetooth";
			case USB: "usb";
			case HDMI: "hdmi";
			case EARPIECE: "earpiece";
			default: "unknown";
		}
	}
}

/**
 * What the phone does around the game: where the sound goes, how late it arrives there, the system volume,
 * silent mode and interruptions such as calls and alarms.
 *
 * With `compensateRoute`, `MiniAudio.outputTime` also subtracts the latency of the route, so visuals stay in sync
 * when Bluetooth headphones connect. iOS reports the real latency; on Android Bluetooth uses `bluetoothLatency`.
 */
class MiniAudioSystem
{
	/**
	 * Milliseconds assumed for Bluetooth headphones on Android, where the system doesn't report them.
	 */
	public static var bluetoothLatency:Float = 180;

	public static var performanceHint(get, never):Bool;

	static function get_performanceHint():Bool
	{
		#if cpp
		return MiniAudioNative.engineHintActive();
		#else
		return false;
		#end
	}

	/**
	 * Called with the new route when the output changes, such as headphones plugged in or Bluetooth connected.
	 */
	public static var onRouteChange:Null<MiniAudioRoute->Void> = null;

	/**
	 * Called with `true` when another app or a call takes the audio and `false` when it comes back.
	 */
	public static var onInterruption:Null<Bool->Void> = null;

	/**
	 * Subtract the route latency from `MiniAudio.outputTime`.
	 */
	public static var compensateRoute(default, set):Bool = false;

	/**
	 * Pause every playing sound during an interruption and resume them after.
	 */
	public static var pauseOnInterruption:Bool = true;

	/**
	 * Seconds between route checks.
	 */
	public static var pollInterval:Float = 1;

	public static var interrupted(get, never):Bool;
	public static var currentRoute(default, null):MiniAudioRoute = UNKNOWN;

	static var started:Bool = false;
	static var sinceCheck:Float = 0;
	static var wasInterrupted:Bool = false;
	static var pausedIds:Array<Int> = [];

	/**
	 * Starts watching routes and interruptions. Called on its own by `compensateRoute`, `onRouteChange` users can call it.
	 */
	public static function watch():Void
	{
		if (started) return;
		started = true;
		currentRoute = route();
		applyLatency();
		MiniAudio.addUpdater(poll);
	}

	public static function route():MiniAudioRoute
	{
		#if (android && lime)
		var manager:Dynamic = audioManager();
		if (manager == null) return UNKNOWN;
		try
		{
			if (callBool(manager, "isBluetoothA2dpOn") || callBool(manager, "isBluetoothScoOn")) return BLUETOOTH;
			if (callBool(manager, "isWiredHeadsetOn")) return HEADPHONES;
			return SPEAKER;
		}
		catch (_:Dynamic) {}
		return UNKNOWN;
		#elseif cpp
		var code:Int = MiniAudioNative.platformRoute(null, 0);
		return code < 0 ? UNKNOWN : code;
		#else
		return UNKNOWN;
		#end
	}

	/**
	 * Name of the output, such as the Bluetooth headphones' name on iOS.
	 */
	public static function routeName():String
	{
		#if (cpp && ios)
		var buffer:haxe.io.Bytes = haxe.io.Bytes.alloc(256);
		if (MiniAudioNative.platformRoute(cast cpp.Pointer.arrayElem(buffer.getData(), 0).raw, 256) < 0) return "";
		var end:Int = 0;
		while (end < 256 && buffer.get(end) != 0)
			end++;
		return buffer.getString(0, end);
		#else
		return route().toString();
		#end
	}

	/**
	 * Total output latency in milliseconds as far as the system knows: device buffers plus the route.
	 */
	public static function outputLatency():Float
	{
		#if (android && lime)
		var base:Float = MiniAudio.latency;
		var manager:Dynamic = audioManager();
		if (manager != null)
		{
			try
			{
				var frames:Null<Int> = Std.parseInt(callString(manager, "getProperty", "android.media.property.OUTPUT_FRAMES_PER_BUFFER"));
				var rate:Null<Int> = Std.parseInt(callString(manager, "getProperty", "android.media.property.OUTPUT_SAMPLE_RATE"));
				if (frames != null && rate != null && rate > 0) base = Math.max(base, frames * 2 * 1000 / rate);
			}
			catch (_:Dynamic) {}
		}
		return base + (route() == BLUETOOTH ? bluetoothLatency : 0);
		#elseif cpp
		var reported:Float = MiniAudioNative.platformOutputLatency();
		return reported >= 0 ? reported : MiniAudio.latency;
		#else
		return 0;
		#end
	}

	/**
	 * Media volume of the system from 0 to 1, or -1 when it can't be read.
	 */
	public static function volume():Float
	{
		#if (android && lime)
		var manager:Dynamic = audioManager();
		if (manager == null) return -1;
		try
		{
			var current:Int = lime.system.JNI.createMemberMethod("android/media/AudioManager", "getStreamVolume", "(I)I")(manager, 3);
			var max:Int = lime.system.JNI.createMemberMethod("android/media/AudioManager", "getStreamMaxVolume", "(I)I")(manager, 3);
			return max > 0 ? current / max : -1;
		}
		catch (_:Dynamic) {}
		return -1;
		#elseif cpp
		return MiniAudioNative.platformVolume();
		#else
		return -1;
		#end
	}

	/**
	 * Whether the phone is on silent or vibrate (Android). iOS doesn't tell apps; use `respectSilentSwitch` there.
	 */
	public static function silent():Bool
	{
		#if (android && lime)
		var manager:Dynamic = audioManager();
		if (manager == null) return false;
		try
		{
			var mode:Int = lime.system.JNI.createMemberMethod("android/media/AudioManager", "getRingerMode", "()I")(manager);
			return mode != 2;
		}
		catch (_:Dynamic) {}
		#end
		return false;
	}

	/**
	 * On iOS, `true` makes the game quiet when the silent switch is on and lets music from other apps keep playing.
	 * `false` (the default for games) plays even on silent.
	 */
	public static function respectSilentSwitch(respect:Bool):Bool
	{
		#if cpp
		return MiniAudioNative.platformRespectSilentSwitch(respect);
		#else
		return false;
		#end
	}

	static function get_interrupted():Bool
	{
		#if cpp
		return MiniAudioNative.engineInterrupted();
		#else
		return false;
		#end
	}

	static function set_compensateRoute(value:Bool):Bool
	{
		compensateRoute = value;
		if (value) watch();
		applyLatency();
		return value;
	}

	static function applyLatency():Void
	{
		#if cpp
		var extra:Float = 0;
		if (compensateRoute)
		{
			#if (android && lime)
			extra = currentRoute == BLUETOOTH ? bluetoothLatency : 0;
			#else
			var reported:Float = MiniAudioNative.platformOutputLatency();
			extra = reported >= 0 ? Math.max(0, reported - MiniAudio.latency) : 0;
			#end
		}
		MiniAudioNative.engineSetRouteLatency(extra);
		#end
	}

	static function poll(elapsed:Float):Bool
	{
		#if cpp
		var now:Bool = MiniAudioNative.engineInterrupted();
		if (now != wasInterrupted)
		{
			wasInterrupted = now;
			if (pauseOnInterruption) handleInterruption(now);
			if (onInterruption != null) onInterruption(now);
		}
		#end
		sinceCheck += elapsed;
		if (sinceCheck >= pollInterval)
		{
			sinceCheck = 0;
			var next:MiniAudioRoute = route();
			if (next != currentRoute)
			{
				currentRoute = next;
				applyLatency();
				if (onRouteChange != null) onRouteChange(next);
			}
		}
		return true;
	}

	static function handleInterruption(began:Bool):Void
	{
		#if cpp
		if (began)
		{
			pausedIds = MiniAudioDebug.playingIds();
			for (id in pausedIds)
				MiniAudioNative.soundStop(id);
		}
		else
		{
			for (id in pausedIds)
				MiniAudioNative.soundPlay(id);
			pausedIds = [];
		}
		#end
	}

	#if (android && lime)
	static var manager:Dynamic = null;

	static function audioManager():Dynamic
	{
		if (manager != null) return manager;
		try
		{
			var context:Dynamic = lime.system.JNI.createStaticField("org/haxe/extension/Extension", "mainContext", "Landroid/content/Context;").get();
			if (context == null) return null;
			manager = lime.system.JNI.createMemberMethod("android/content/Context", "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;")(context, "audio");
		}
		catch (_:Dynamic)
		{
			manager = null;
		}
		return manager;
	}

	static function callBool(target:Dynamic, method:String):Bool
	{
		return lime.system.JNI.createMemberMethod("android/media/AudioManager", method, "()Z")(target) == true;
	}

	static function callString(target:Dynamic, method:String, argument:String):String
	{
		var value:Dynamic = lime.system.JNI.createMemberMethod("android/media/AudioManager", method, "(Ljava/lang/String;)Ljava/lang/String;")(target, argument);
		return value != null ? Std.string(value) : "";
	}
	#end
}
