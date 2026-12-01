package;

import miniaudio.MiniAudio;
import miniaudio.MiniAudioGroup;
import miniaudio.MiniAudioSound;
import miniaudio.MiniAudioWave;

class Main
{
	static function main():Void
	{
		if (!MiniAudio.init())
		{
			Sys.println('MiniAudio: failed to start');
			return;
		}

		Sys.println('MiniAudio ${MiniAudio.version} on ${MiniAudio.backend} (${MiniAudio.device})');
		Sys.println('Rate ${MiniAudio.sampleRate()} Hz, ${MiniAudio.channels()} channels, latency ${MiniAudio.latency} ms');

		var args:Array<String> = Sys.args();

		if (args.length > 0 && args[0] == '--check')
		{
			Sys.exit(check() ? 0 : 1);
			return;
		}

		if (args.length > 0)
		{
			var music:MiniAudioGroup = MiniAudioGroup.create();
			var sound:MiniAudioSound = MiniAudioSound.fromFile(args[0], true, music);

			if (sound != null)
			{
				sound.play();

				while (sound.playing)
				{
					MiniAudio.update();
					Sys.sleep(0.05);
				}

				sound.destroy();
			}

			if (music != null) music.destroy();
		}

		MiniAudio.shutdown();
	}

	static function check():Bool
	{
		var ok:Bool = true;
		var path:String = 'sample_check.wav';
		ok = MiniAudio.startRecording(path) && ok;
		var tone:MiniAudioSound = MiniAudioSound.tone(1000, MiniAudioWave.SINE, 0.5);
		ok = tone != null && ok;
		tone.beep(300);
		wait(200);
		var bands:Array<Float> = MiniAudio.spectrum(16);
		var wave:Array<Float> = MiniAudio.waveform(256);
		var loudest:Int = 0;
		for (i in 0...bands.length)
			if (bands[i] > bands[loudest]) loudest = i;
		var peak:Float = 0;
		for (value in wave)
			peak = Math.max(peak, Math.abs(value));
		ok = bands.length == 16 && wave.length == 256 && peak > 0.1 && loudest > 8 && ok;
		tone.frequency = 440;
		wait(200);
		ok = !tone.playing && ok;
		var recorded:Float = MiniAudio.stopRecording();
		ok = recorded > 300 && sys.FileSystem.exists(path) && ok;
		if (sys.FileSystem.exists(path)) sys.FileSystem.deleteFile(path);
		ok = MiniAudio.selectDevice(0) && MiniAudio.selectedDevice == 0 && MiniAudio.useDefaultDevice() && ok;
		var changed:Bool = false;
		MiniAudio.onDeviceChange = function() changed = true;
		MiniAudio.update();
		ok = changed && ok;
		tone.destroy();
		MiniAudio.shutdown();
		Sys.println(ok ? 'check ok' : 'check failed peak=$peak loudest=$loudest recorded=$recorded');
		return ok;
	}

	static function wait(milliseconds:Int):Void
	{
		var end:Float = haxe.Timer.stamp() + milliseconds / 1000;
		while (haxe.Timer.stamp() < end)
		{
			MiniAudio.update();
			Sys.sleep(0.01);
		}
	}
}
