package miniaudio;

typedef MiniAudioCue =
{
	var time:Float;
	var callback:Void->Void;
	@:optional var name:String;
	@:optional var once:Bool;
}
