package miniaudio;

import haxe.io.Bytes;

/**
 * A sound being decoded on a background thread.
 * `onLoad` is called from `MiniAudio.update()` with the sound, or with `null` if it couldn't be decoded.
 */
class MiniAudioLoad
{
	public var done(default, null):Bool = false;
	public var cancelled(default, null):Bool = false;
	public var sound(default, null):MiniAudioSound;

	var job:Int;
	var group:MiniAudioGroup;
	var onLoad:MiniAudioSound->Void;

	function new(job:Int, group:MiniAudioGroup, onLoad:MiniAudioSound->Void)
	{
		this.job = job;
		this.group = group;
		this.onLoad = onLoad;
		if (job <= 0) finish(null);
		else MiniAudio.addUpdater(poll);
	}

	public static function file(path:String, onLoad:MiniAudioSound->Void, ?group:MiniAudioGroup):MiniAudioLoad
	{
		#if cpp
		if (path == null || !MiniAudio.init()) return new MiniAudioLoad(-1, group, onLoad);
		return new MiniAudioLoad(MiniAudioNative.loadAsyncFile(untyped __cpp__('{0}.utf8_str()', path)), group, onLoad);
		#else
		return new MiniAudioLoad(-1, group, onLoad);
		#end
	}

	public static function bytes(data:Bytes, onLoad:MiniAudioSound->Void, ?group:MiniAudioGroup):MiniAudioLoad
	{
		#if cpp
		if (data == null || data.length == 0 || !MiniAudio.init()) return new MiniAudioLoad(-1, group, onLoad);
		return new MiniAudioLoad(MiniAudioNative.loadAsyncMemory(cpp.Pointer.arrayElem(data.getData(), 0).constRaw, data.length), group, onLoad);
		#else
		return new MiniAudioLoad(-1, group, onLoad);
		#end
	}

	public static function asset(key:String, onLoad:MiniAudioSound->Void, ?group:MiniAudioGroup):MiniAudioLoad
	{
		#if sys
		if (sys.FileSystem.exists(key)) return file(key, onLoad, group);
		#end
		#if openfl
		if (openfl.utils.Assets.exists(key)) return bytes(openfl.utils.Assets.getBytes(key), onLoad, group);
		#elseif lime
		if (lime.utils.Assets.exists(key)) return bytes(lime.utils.Assets.getBytes(key), onLoad, group);
		#end
		return new MiniAudioLoad(-1, group, onLoad);
	}

	public function cancel():Void
	{
		if (done) return;
		cancelled = true;
		done = true;
		onLoad = null;
		#if cpp
		MiniAudioNative.jobCancel(job);
		#end
	}

	function poll(elapsed:Float):Bool
	{
		if (done) return false;
		#if cpp
		var state:Int = MiniAudioNative.jobState(job);
		if (state == 0) return true;
		var id:Int = state == 1 ? MiniAudioNative.jobTake(job, group != null ? group.id : -1) : -1;
		if (state != 1) MiniAudioNative.jobCancel(job);
		finish(MiniAudioSound.wrap(id, group));
		#else
		finish(null);
		#end
		return false;
	}

	function finish(result:MiniAudioSound):Void
	{
		done = true;
		sound = result;
		var callback:MiniAudioSound->Void = onLoad;
		onLoad = null;
		if (callback != null) callback(result);
	}
}
