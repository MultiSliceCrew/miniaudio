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
- OGG Vorbis decoding (stb_vorbis, kept in its own namespace so it never clashes with other copies), next to WAV, MP3, FLAC and AIFF.
- Compressor with soft knee and makeup gain, a peak limiter, chorus and flanger, tremolo and stereo width on groups and the master output, with a gain reduction readout for meters.
- `master()` and `underwater()` presets.
- Speed from 0.25x to 4x with time stretching that keeps the tone (WSOLA), and a pitch shift in semitones that keeps the speed. `time` accounts for the stretcher's delay.
- `MiniAudioStems`: an instrumental and vocals (or any number of stems) that play, pause and seek on the same sample, mute stems, and resync themselves when they drift.
- Raw PCM sounds from `Bytes`, `MiniAudioStream` push streams for audio generated or received at runtime, and `MiniAudioLoad` for decoding big files on a background thread.
- An eight band parametric equalizer (peak, shelves, low and high pass, band pass, notch), a noise gate, five distortion modes, a pitch shifter, auto pan and a phaser, plus `telephone()` and `chipmunk()` presets.
- `MiniAudioRender`, offline mixing of files with offsets, volume and pan into a WAV, through a group's effects and with peak normalization, plus convert, reverse and trim with fades, all with async versions.
- Compact memory: 16 bit decoding at the file's own sample rate, streaming above a file size and memory used per sound and in total.
- A smoothed `outputTime` of what is being heard, with a calibration offset, and `heardTime` per sound.
- Backend order and exclusive output streams for lower latency.
- `MiniAudioDebug` with audio thread load, overruns, late callbacks, voices and memory.
- `MiniAudioFormat` detection from file headers and `MiniAudioArchive` for sounds inside zip files.
- Convolution reverb from impulse responses or a generated room, a ten band graphic equalizer and a lookahead limiter.
- `MiniAudioMusic`: EBU R128 loudness and normalization, key (with Camelot codes), tempo with the first beat, and silence trimming.
- No clicks when a sound stops, pauses, seeks or changes its volume. `MiniAudio.smooth` turns it off.
- Voice cut (`effects.setCenterCut`) for songs without a separate instrumental.
- Bass for small speakers (`effects.setVirtualBass`): notes over the bass that make it heard on a phone, and the part that the speaker can't play goes away.
- Headphones (`effects.setCrossfeed`): both ears hear the bass of what is only on one side, as with speakers in a room. What is in the middle keeps its tone.
- Sound around the head (`effects.setOrbit` and `effects.setDirection`) for headphones, with the delay and the shadow of the head for each ear.
- `effects.adaptTo(route)` picks the bass or the headphones for a `MiniAudioRoute`.
- Clean sample rate conversion (windowed sinc) for songs whose rate is not the one of the device, and for speed changes. `MiniAudio.bestResampling` turns it off.
- `MiniAudioStability`: a bigger buffer when the sound crackles, without stopping what is playing, so every device gets the smallest delay it can handle.
- `MiniAudioCodecs`: M4A, AAC, Opus, AMR, WMA and more through the decoder of the system (MediaCodec, AudioToolbox, Media Foundation), and AIFF everywhere.
- `MiniAudioChain`: the effects of the library on sound that another engine plays, with the volume kept and a mix that moves without clicks.
- `MiniAudioProfile`: 23 named sounds (hall, club, street, vinyl, pixel, haunted, radio, around and more), read from JSON, blended, picked for a song with `match` and adjusted to it with `tailor`, using what `MiniAudioTone` measures.
- `MiniAudioSystem`: output route, system latency, volume, silent mode, interruptions and route latency compensation on phones.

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

A sound of its own for each song:

```haxe
var tone:MiniAudioTone = MiniAudioTone.fromPcm(pcm, 16, 2, 44100);
var profile:MiniAudioProfile = MiniAudioProfile.match(tone).tailor(tone);
profile.apply(music.effects);

MiniAudioProfile.register(new MiniAudioProfile('basement', {low: 4, lowPass: 6000, reverbRoom: 0.4, reverbWet: 0.25}));
MiniAudioProfile.get('basement').blend(MiniAudioProfile.get('hall'), 0.5).apply(music.effects);
```

Effects on the sound of another engine, one block at a time:

```haxe
var chain:MiniAudioChain = new MiniAudioChain(48000, 2);
chain.apply(MiniAudioProfile.get('club'));
chain.processBytes(floatSamples, frames);
chain.setMix(0, 500);
chain.release();
```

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
music.effects.setCenterCut(0.8);
var gainReductionDb:Float = music.effects.reduction;
```

Speed and pitch:

```haxe
song.speed = 1.5;
song.preservePitch = true;
song.pitchShift = -2;
var heard:Float = song.time;
```

Instrumental and vocals in sync:

```haxe
var stems:MiniAudioStems = new MiniAudioStems(music);
stems.addFile('inst', 'assets/songs/bopeebo/Inst.ogg');
stems.addFile('player', 'assets/songs/bopeebo/Voices-bf.ogg');
stems.addFile('opponent', 'assets/songs/bopeebo/Voices-dad.ogg');
stems.onComplete = endSong;
stems.play(0);
stems.mute('player');
stems.speed = 0.75;
stems.pause();
stems.seek(30000);
stems.resume();
```

Sounds from memory and code:

```haxe
var raw:MiniAudioSound = MiniAudioSound.fromPcm(bytes, 16, 2, 44100);

var voice:MiniAudioStream = MiniAudioStream.create(1, 48000, 300);
voice.push(packet, 16);
voice.play();

MiniAudioSound.loadAsync('mods/song/Inst.ogg', sound -> if (sound != null) sound.play());
var load:MiniAudioLoad = MiniAudioSound.loadBytesAsync(zipEntry, onLoaded);
load.cancel();
```

More effects:

```haxe
music.effects.setBand(0, LOW_SHELF, 120, 4);
music.effects.setBand(1, PEAK, 2500, -3, 1.4);
music.effects.setBand(2, HIGH_PASS, 40);
mic.effects.setGate(-45);
guitar.effects.setDistortion(FUZZ, 0.6, 0.8);
vocals.effects.pitchShift = 5;
pads.effects.setAutoPan(0.25);
synth.effects.setPhaser(0.4, 0.7, 0.5, 0.6);
radio.effects.telephone();
```

The pitch shifter and time stretching add about 60 to 80 ms of delay while they're on.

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

A path that ends in `.flac` writes a FLAC file, about half the size of the WAV with the same samples. It works for `startRecording` and the microphone too.

Changing songs on the beat:

```haxe
MiniAudioTransition.start(menuMusic, songPreview, {bpm: 102}, {bpm: 110, offset: 240}, {beats: 8});
```

The preview starts on the next bar of the menu music, at its tempo, and goes back to its own speed after the crossfade.

Render through a group that isn't playing, since the offline pass shares its effect state.

With Lime, `MiniAudio.update()` runs every frame and the device follows the window focus. Set `MiniAudio.autoUpdate` or `MiniAudio.autoSuspend` to `false` to drive them yourself. Without Lime, call `MiniAudio.update()` from your loop.

Check out the [sample](sample/) folder for a command line player.

## License

The bindings are MIT. miniaudio is public domain or MIT-0, see [project/include/LICENSE-miniaudio](project/include/LICENSE-miniaudio). stb_vorbis is public domain or MIT, see the end of [project/include/stb_vorbis.c](project/include/stb_vorbis.c); its `extern "C"` block can be turned off with `STB_VORBIS_NO_EXTERN_C`.
