package miniaudio;

import haxe.io.Bytes;

class MiniAudioTone
{
	public var bass(default, null):Float = 0;
	public var treble(default, null):Float = 0;
	public var air(default, null):Float = 0;
	public var width(default, null):Float = 0;
	public var loudness(default, null):Float = 0;
	public var punch(default, null):Float = 0;
	public var range(default, null):Float = 0;

	public var depth(get, never):Float;
	public var brightness(get, never):Float;
	public var density(get, never):Float;
	public var openness(get, never):Float;
	public var motion(get, never):Float;

	public function new(bass:Float = 0.62, treble:Float = 0.065, air:Float = 0.015, width:Float = 0.05, loudness:Float = -14, punch:Float = 13.2, range:Float = 10)
	{
		this.bass = bass;
		this.treble = treble;
		this.air = air;
		this.width = width;
		this.loudness = loudness;
		this.punch = punch;
		this.range = range;
	}

	public static function fromPcm(data:Bytes, bits:Int, channels:Int, sampleRate:Int, isFloat:Bool = false):Null<MiniAudioTone>
	{
		#if cpp
		if (data == null || data.length == 0) return null;
		var values:Array<Float> = [for (_ in 0...7) 0.0];
		var source:cpp.RawConstPointer<cpp.UInt8> = cpp.Pointer.arrayElem(data.getData(), 0).constRaw;
		if (!MiniAudioNative.toneAnalyze(source, data.length, bits, isFloat, channels, sampleRate, cpp.Pointer.ofArray(values).raw)) return null;
		return new MiniAudioTone(values[0], values[1], values[2], values[3], values[4], values[5], values[6]);
		#else
		return null;
		#end
	}

	public function toString():String
	{
		return 'bass ${percent(bass)}, treble ${percent(treble)}, air ${percent(air)}, width ${percent(width)}, loudness ${Math.round(loudness * 10) / 10} dB, punch ${Math.round(punch * 10) / 10} dB, range ${Math.round(range * 10) / 10} dB';
	}

	inline function get_depth():Float return place((bass - 0.62) / 0.52);

	inline function get_brightness():Float return place((treble - 0.065) / 0.14);

	inline function get_density():Float return place((13.2 - punch) / 9);

	inline function get_openness():Float return place((width - 0.05) / 0.17);

	inline function get_motion():Float return place((range - 10) / 14);

	static function place(value:Float):Float
	{
		return value < -0.5 ? 0 : (value > 0.5 ? 1 : value + 0.5);
	}

	static inline function percent(value:Float):String
	{
		return Math.round(value * 100) + '%';
	}
}
