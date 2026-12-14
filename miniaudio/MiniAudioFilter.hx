package miniaudio;

enum abstract MiniAudioFilter(Int) to Int
{
	var PEAK = 0;
	var LOW_SHELF = 1;
	var HIGH_SHELF = 2;
	var LOW_PASS = 3;
	var HIGH_PASS = 4;
	var BAND_PASS = 5;
	var NOTCH = 6;
}
