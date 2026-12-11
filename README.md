# miniaudio

Haxe/C++ bindings for [miniaudio](https://miniaud.io) focused on low latency playback for games on desktop and mobile.

## Features

- Thread safe sound and group handles with generation ids, so stale handles never touch freed memory.
- Low latency device setup with a custom sample rate and period size.
- Sound groups with volume, pitch and pan, nested groups.
- Fades, fade out on stop, delayed playback, accurate seek and time.
- Loop points in milliseconds.
- Peak and RMS meters for every sound and the master output, plus a fast peak scan over raw PCM buffers.
- Suspends the device when the window loses focus and resumes it when focus comes back (Lime).
- Playback device and backend names, plus a list of output devices.
- Decoded sounds: short effects are decoded once into memory, so nothing is decoded on the audio thread while playing.
- One shots with voice limits: fire and forget copies that share the decoded audio and release themselves when done; the oldest voice is cut when the limit is reached.
- Effects on every group and on the master output: low pass, high pass, echo and gain, changed live without clicks or locks on the audio thread.
- Group fades, ducking and `onComplete` callbacks for sounds.
- Output device switching while playing, with a callback when the system changes the output.
- Spectrum and waveform of the master output for visualizers.
- Recording of the master output to a WAV file, written from the main thread so the audio thread never touches the disk.
- Tone and noise generators, and sample accurate `playAt` and `stopAt` on the engine clock.
- Three band equalizer, room reverb, drive and bitcrush on groups and the master output.
- 3D spatial sounds with position, velocity, distance attenuation, doppler and a movable listener.
- Microphone input with device selection, a level meter and recording to WAV.
- Time cues on sounds, pause, resume, restart and crossfades.
- Playlists with crossfade, shuffle, repeat modes and track history.
- Beat detection with a BPM estimate from the master output.
- Delayed callbacks on the update loop (`MiniAudio.delay`).
- `MiniAudioMeter` with attack and release ballistics, peak hold, clip detection and a decibel scale for VU meters.
- `MiniAudioTempo`, offline tempo and first beat detection from a `MiniAudioAnalysis`.
- `MiniAudioCalibrator`, a robust drift estimate (median offset and jitter) with confidence and a calibrated callback for audio sync.
- OGG Vorbis decoding (stb_vorbis, kept in its own namespace so it never clashes with other copies), next to WAV, MP3 and FLAC.
- Compressor with soft knee and makeup gain, a peak limiter, chorus and flanger, tremolo and stereo width on groups and the master output, with a gain reduction readout for meters.
- `master()` and `underwater()` presets.
- `MiniAudioRender`, offline mixing of files with offsets, volume and pan into a WAV, through a group's effects and with peak normalization, plus convert, reverse and trim with fades, all with async versions.

## Platforms

Windows, macOS, Linux, Android and iOS on hxcpp. Other targets compile, with every call returning a neutral value.

## Installation

```
haxelib git miniaudio https://github.com/MultiSliceCrew/miniaudio
```

Add `-lib miniaudio` to your hxml, or `<haxelib name="miniaudio"/>` to your Lime project.

## Usage

```haxe
import miniaudio.MiniAudio;
import miniaudio.MiniAudioGroup;
import miniaudio.MiniAudioSound;

MiniAudio.init();

var music:MiniAudioGroup = MiniAudioGroup.create();
var song:MiniAudioSound = MiniAudioSound.fromFile('assets/music/song.ogg', true, music);
song.looping = true;
song.setLoopPoints(4000);
song.play();

var hit:MiniAudioSound = MiniAudioSound.fromAsset('assets/sounds/hit.ogg');
hit.playDelayed(120);

music.volume = 0.8;
song.fade(1, 0, 2000);
```

Hit sounds and other short effects:

```haxe
var hit:MiniAudioSound = MiniAudioSound.decodedAsset('assets/sounds/hitsound.ogg');
hit.maxVoices = 6;
hit.playOneShot(0.8, FlxG.random.float(0.95, 1.05));
```

Effects:

```haxe
music.effects.lowPass = 900;
music.effects.muffle(0.6);
music.effects.setEcho(180, 0.35, 0.4);
music.effects.clear();
MiniAudio.masterEffects.highPass = 60;
music.duck(0.3, 150);
music.unduck(400);
song.onComplete = function() endSong();
```

Devices, visualizers and recording:

```haxe
for (device in MiniAudio.devices()) Sys.println(device.name);
MiniAudio.selectDeviceByName('Headphones');
MiniAudio.onDeviceChange = function() Sys.println(MiniAudio.device);

var bands:Array<Float> = [];
MiniAudio.spectrum(32, 20, 16000, bands);
var wave:Array<Float> = MiniAudio.waveform(512);

MiniAudio.startRecording('gameplay.wav');
var milliseconds:Float = MiniAudio.stopRecording();
```

`spectrum` returns values from 0 to 1 on a decibel scale (-60 dB to 0 dB), with bands spaced logarithmically between the two frequencies.

Generators and scheduling:

```haxe
var metronome:MiniAudioSound = MiniAudioSound.tone(1000, SQUARE, 0.3);
metronome.beep(40);

var start:Float = MiniAudio.time + 500;
song.playAt(start);
song.stopAt(start + 10000, 300);
```

More effects:

```haxe
MiniAudio.masterEffects.setEqualizer(4, 0, -2);
music.effects.setReverb(0.8, 0.4, 0.35);
music.effects.drive = 0.4;
music.effects.setBitcrush(6, 3);
voice.effects.radio(0.8);
```

3D sounds:

```haxe
var engine:MiniAudioSound = MiniAudioSound.fromAsset('assets/sounds/engine.ogg');
engine.setPosition(5, 0, -3).setDistance(LINEAR, 1, 30);
engine.looping = true;
engine.play();
MiniAudio.setListenerPosition(camera.x, camera.y, camera.z);
MiniAudio.setListenerDirection(0, 0, -1);
```

Microphone:

```haxe
MiniAudioMicrophone.start('take.wav');
var meter:Float = MiniAudioMicrophone.level;
var milliseconds:Float = MiniAudioMicrophone.stop();
```

On Android and iOS the game must ask for the microphone permission before `MiniAudioMicrophone.start()`.

Cues and crossfades:

```haxe
var song:MiniAudioSound = MiniAudioSound.fromAsset('assets/music/song.ogg', true);
song.addCue(12000, () -> trace('drop'), 'drop');
song.play();
song.crossfade(MiniAudioSound.fromAsset('assets/music/next.ogg', true), 2000);
```

Playlists:

```haxe
var playlist:MiniAudioPlaylist = new MiniAudioPlaylist(['assets/music/a.ogg', 'assets/music/b.ogg']);
playlist.crossfade = 1500;
playlist.shuffle = true;
playlist.repeat = ALL;
playlist.onTrackChange = (index, track) -> trace(track);
playlist.play();
```

Beat detection:

```haxe
var beats:MiniAudioBeat = new MiniAudioBeat();
beats.onBeat = () -> camera.zoom += 0.02;
beats.update();
var bpm:Float = beats.bpm;
```

Meters and calibration:

```haxe
var meter:MiniAudioMeter = new MiniAudioMeter();
meter.update(MiniAudio.peak, elapsed);
var bar:Float = meter.normalized;

var calibrator:MiniAudioCalibrator = new MiniAudioCalibrator();
calibrator.onCalibrated = c -> offset = c.offset;
calibrator.add(conductorTime - musicTime);
```

Dynamics and modulation:

```haxe
MiniAudio.masterEffects.master();
music.effects.setCompressor(-18, 4, 10, 120, 3);
music.effects.setLimiter(-1);
vocals.effects.setChorus(1.2, 3, 15, 0.1, 0.4);
pause.effects.underwater(0.8);
music.effects.width = 1.4;
var gainReductionDb:Float = music.effects.reduction;
```

Offline rendering, for exporting a song or a chart preview:

```haxe
MiniAudioRender.mix('export/song.wav', [
	{path: 'assets/songs/bopeebo/Inst.ogg'},
	{path: 'assets/songs/bopeebo/Voices.ogg', volume: 0.9},
	{path: 'assets/sounds/hit.ogg', offset: 1500, pan: -0.5}
], {normalize: -1, effects: music.effects});

MiniAudioRender.convertAsync('song.ogg', 'song.wav', 44100, 2, length -> trace(length));
MiniAudioRender.reverse('scratch.ogg', 'scratch-reversed.wav');
MiniAudioRender.trim('song.ogg', 'preview.wav', 30000, 45000, 500, 1500);
```

Render through a group that isn't playing, since the offline pass shares its effect state.

With Lime, `MiniAudio.update()` runs every frame and the device follows the window focus. Set `MiniAudio.autoUpdate` or `MiniAudio.autoSuspend` to `false` to drive them yourself. Without Lime, call `MiniAudio.update()` from your loop.

Check out the [sample](sample/) folder for a command line player.

## License

The bindings are MIT. miniaudio is public domain or MIT-0, see [project/include/LICENSE-miniaudio](project/include/LICENSE-miniaudio). stb_vorbis is public domain or MIT, see the end of [project/include/stb_vorbis.c](project/include/stb_vorbis.c); its `extern "C"` block can be turned off with `STB_VORBIS_NO_EXTERN_C`.
