package miniaudio;

class MiniAudioMixer
{
	public var current(default, null):Null<String> = null;
	public var onChange:Null<String->Void> = null;

	var groups:Map<String, MiniAudioGroup> = new Map();
	var snapshots:Map<String, Map<String, Float>> = new Map();
	var stack:Array<String> = [];

	public function new() {}

	public function addGroup(name:String, group:MiniAudioGroup):MiniAudioMixer
	{
		groups.set(name, group);
		return this;
	}

	public function group(name:String):Null<MiniAudioGroup>
	{
		return groups.get(name);
	}

	public function define(snapshot:String, volumes:Map<String, Float>):MiniAudioMixer
	{
		snapshots.set(snapshot, volumes);
		return this;
	}

	public function capture(snapshot:String):MiniAudioMixer
	{
		var volumes:Map<String, Float> = new Map();
		for (name => group in groups)
			if (group.valid) volumes.set(name, group.volume);
		snapshots.set(snapshot, volumes);
		return this;
	}

	public function apply(snapshot:String, milliseconds:Float = 250, ?onComplete:Void->Void):Bool
	{
		var volumes = snapshots.get(snapshot);
		if (volumes == null) return false;
		var pending:Int = 0;
		var finish = function()
		{
			pending--;
			if (pending == 0 && onComplete != null) onComplete();
		};
		for (name => volume in volumes)
		{
			var target = groups.get(name);
			if (target == null || !target.valid) continue;
			pending++;
			target.fade(volume, milliseconds, finish);
		}
		current = snapshot;
		if (onChange != null) onChange(snapshot);
		if (pending == 0 && onComplete != null) onComplete();
		return true;
	}

	public function push(snapshot:String, milliseconds:Float = 250):Bool
	{
		if (!snapshots.exists(snapshot)) return false;
		var previous:String = '__mixer_stack_' + stack.length;
		capture(previous);
		stack.push(previous);
		return apply(snapshot, milliseconds);
	}

	public function pop(milliseconds:Float = 250):Bool
	{
		if (stack.length == 0) return false;
		var previous:String = stack.pop();
		var done:Bool = apply(previous, milliseconds);
		snapshots.remove(previous);
		current = stack.length > 0 ? stack[stack.length - 1] : null;
		return done;
	}

	public function names():Array<String>
	{
		return [for (name in snapshots.keys()) if (!StringTools.startsWith(name, '__mixer_stack_')) name];
	}
}
