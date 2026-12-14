package miniaudio;

enum abstract MiniAudioDistortion(Int) to Int
{
	var SOFT = 0;
	var HARD = 1;
	var FOLD = 2;
	var FUZZ = 3;
	var TUBE = 4;
}
