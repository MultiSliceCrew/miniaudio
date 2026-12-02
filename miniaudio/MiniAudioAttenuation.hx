package miniaudio;

enum abstract MiniAudioAttenuation(Int) from Int to Int
{
	var NONE = 0;
	var INVERSE = 1;
	var LINEAR = 2;
	var EXPONENTIAL = 3;
}
