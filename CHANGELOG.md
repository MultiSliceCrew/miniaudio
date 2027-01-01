Changelog
=========

1.19.0
------

- `MiniAudioEffects.setVirtualBass` for phones and other small speakers: it adds the harmonics of the bass, which make a 55 Hz note heard on a speaker that starts at 150 Hz, and takes away the part that only makes the speaker distort. It follows the volume of the song and leaves voices as they are.
- `MiniAudioEffects.setCrossfeed` for headphones: the bass of one side reaches the other ear 0.25 ms later. What is in the middle doesn't change at all.
- `MiniAudioEffects.setOrbit` turns the sound around the head, and `setDirection` puts it in one place. The far ear hears it up to 0.6 ms later and with less treble, and the volume stays within 1 dB while it turns.
- `MiniAudioEffects.adaptTo` picks the bass or the headphones for a route of `MiniAudioSystem`. Profiles have `virtualBass`, `virtualBassHz`, `crossfeed`, `orbit` and `orbitSeconds`, and there are three new ones: `around`, `speaker` and `headphones`.
- The lookahead limiter takes 27 times less time, and doesn't clip: its gain is already where it has to be when a peak arrives, so it doesn't distort the bass.
- The graphic equalizer takes about a third of the time, and the compressor 30% less.
- On Android, `MiniAudioStability` and `MiniAudioDebug` count the glitches that AAudio reports, instead of guessing them from the time of each block.

1.18.0
------

- Sounds don't click when they stop, pause, seek, change their volume or are destroyed. The change takes about 3 ms, and starts from the beginning stay untouched. `MiniAudio.smooth` turns it off.
- Fixed `time`, `restart` and every other seek playing up to 11 ms of the old position before the new one.
- Fixed the speed after changing `pitch` or `speed`. miniaudio rounds it down to thousandths, so a sound at 44100 Hz on a device at 48000 Hz came back 0.08% slow, which is 100 ms every two minutes.
- Converting the sample rate takes 40% less time on processors with AVX2.
- `MiniAudioEffects.setCenterCut` takes away what is the same on both sides, which is where the voices of most songs are, and keeps the bass. Profiles have it as `centerCut`, `centerLow` and `centerHigh`.
- Echoes and reverbs of a group ring until the end when its last sound is destroyed.

1.17.0
------

- Fixed the Windows build with compiled scripts turned on: `MiniAudioChain.process` receives a native pointer and Visual C++ could not make its script version.
- `MiniAudioChain`: every effect of the library on sound that something else plays. It takes blocks of float samples, so it works inside the audio of Lime, a video or a recording, without the engine of the library. It keeps the volume of the original whatever the effects do, moves between the original and the changed sound without clicks (`setMix`), and rounds off what goes over the limit. Eight effects at once take about 0.5% of a desktop core.
- `MiniAudioProfile`: a whole sound with one name, such as `hall`, `club`, `street`, `vinyl`, `pixel`, `haunted` or `radio`. There are 20, profiles can be read from JSON and start from another one (`base`), `blend` mixes two, `register` adds more and `apply` puts one on a group, the master output or a chain.
- `MiniAudioTone` measures how a sound is (bass, treble, width, punch and range) from raw samples in a few milliseconds. `MiniAudioProfile.match` picks the profile that suits it, and `tailor` adjusts a profile to it, so a song that already has a lot of bass gets less.
- The Android test uses a current NDK. The old one could not make the library, so the test always failed.

1.16.0
------

- Sounds are converted to the sample rate of the device with a windowed sinc of 48 or more points instead of linear interpolation. Most phones play at 48000 Hz and most songs are at 44100 Hz, and there the distortion of a 10 kHz tone goes from -20 dB to -106 dB. It also covers `pitch` and `speed` without `preservePitch`, streams, 16 bit sounds, `MiniAudioRender` and analysis. Sounds keep their exact length and position, a minute of stereo takes about 0.1 seconds to convert, and NEON and SSE2 do the work. `MiniAudio.bestResampling = false` before `init()` goes back to the old way.
- `MiniAudioStability` grows the buffer of the device when the sound crackles (`enabled`, off by default), up to `maxPeriod`, and calls `onChange` so the game can save the size. `setPeriod` changes it by hand. Sounds keep playing from the same place.
- A failed change of output device no longer leaves the engine without a way to open another one.

1.15.0
------

- Renders, conversions, engine recordings and microphone takes are written as FLAC when the path ends in `.flac`, with an encoder of its own: linear prediction, mid/side stereo and an MD5 of the sound. Songs take about half of a WAV without losing anything, and two minutes take about half a second.
- `MiniAudioTransition` changes from one song to another on the beat: the new song starts on the next bar of the old one, both cross over a number of beats and the new one can follow the tempo of the old one and slide back to its own. `nextBeat` and `tempoRatio` do the math alone.
- Converting a 16 bit file keeps every sample as it was. Samples used to be scaled by 32767 instead of 32768 when they were written.

1.14.0
------

- `MiniAudioCodecs`: M4A, AAC, Opus, AMR, WMA, CAF, AC3 and Matroska audio decoded by the system itself, with MediaCodec on Android, AudioToolbox on macOS and iOS and Media Foundation on Windows. They work everywhere a file does: sounds, streams, bytes, analysis, `MiniAudioMusic` and `MiniAudioRender`, with exact seeking and the encoder delay of AAC files removed.
- AIFF and AIFF-C (8, 16, 24 and 32 bit, `sowt` and float) decode on every platform, without the system decoder.
- `MiniAudioCodecs.info` reads the channels, sample rate and length of a file without decoding it, `supports` tells if a format plays here and `extensions` lists them for file dialogs.
- `MiniAudioFormat` detects AAC, CAF, WMA, AMR, AC3 and Matroska too. Raw AAC files were reported as MP3 before.
- The audio thread tells Android 13 and newer how much work it does (`APerformanceHint`), so the system keeps it on a fast enough core and it crackles less when the game is busy. `MiniAudioSystem.performanceHint` tells if it's on.

1.13.0
------

- Convolution reverb on groups and the master output: `setConvolution` loads an impulse response (a recording of a real room, hall or spring) and `setConvolutionRoom` generates one, with `setConvolutionMix` and `convolutionLength`. It uses uniform partitioned FFT convolution with 256 frame blocks and doesn't allocate on the audio thread; a 2 second response costs about 5% of one desktop core.
- Ten band graphic equalizer from 31 Hz to 16 kHz with `setGraphicBand` and `setGraphicEq`.
- Lookahead limiter with `setLookaheadLimiter`: it turns the volume down before a peak arrives instead of clipping it, at the cost of `lookaheadLatency` milliseconds.
- `MiniAudioMusic`: EBU R128 loudness (integrated, loudness range, short-term, momentary, sample and true peak), loudness normalization with a true peak ceiling, key detection with Camelot codes, tempo and first beat detection accurate to about 0.1 BPM, silence detection and silence trimming, each with an async version.
- `MiniAudioSystem`: output route (speaker, headphones, Bluetooth, USB, HDMI), route name and system latency on iOS, media volume, silent mode on Android, the iOS silent switch, interruptions that pause and resume playing sounds, and `compensateRoute` to take the route latency out of `MiniAudio.outputTime`.
- `MiniAudioEffects.clear()` also turns off the graphic equalizer, the lookahead limiter and the convolution reverb.

1.12.0
------

- `MiniAudio.compactMemory`: sounds are decoded as 16 bit at the file's own sample rate instead of 32 bit float at the engine rate, through a resource manager of its own for files, in `decoded`, `fromPcm` and background loads. A 22 kHz effect uses about a quarter of the memory.
- `MiniAudio.streamAboveBytes`: `fromFile` and `fromAsset` stream files bigger than this instead of decoding them.
- `MiniAudio.memoryUsed` and `MiniAudioSound.memoryBytes`, with decoded data shared between sounds of the same file counted once, and `MiniAudioSound.streamed`.
- `MiniAudio.outputTime`: the position being heard right now, smoothed between audio callbacks, never going back, with `outputOffset` for calibration. `MiniAudioSound.heardTime` does the same for one sound.
- `MiniAudio.backends` picks which backends are tried first, and `MiniAudio.exclusive` asks for an exclusive stream (AAudio, WASAPI) with a fallback to a shared one, reported by `exclusiveActive`.
- `MiniAudioDebug`: audio thread load and peak, the longest callback, callbacks that overran their budget or came late, playing voices, ids of playing sounds, memory and a `text()` summary for overlays.
- `MiniAudioFormat` finds the format of a file from its first bytes (WAV, MP3, FLAC, Vorbis, and Opus, AIFF and MP4 reported as not supported).
- `MiniAudioArchive` plays sounds stored in a zip file or in zip bytes without extracting it, reading only the files asked for.
- Fixed the Windows build: the bundled stb_vorbis left macros named `L`, `C`, `R` and others defined, which broke the Windows SDK headers that miniaudio includes after it.

1.11.0
------

- Sounds have a `speed` from 0.25x to 4x. With `preservePitch` (the default) the tone stays the same, using a WSOLA time stretcher with cubic resampling that only runs while the speed or pitch shift isn't 1. `pitchShift` moves the tone in semitones without changing the speed. `time` subtracts the stretcher's delay, and `stretchLatency` reports it.
- Added `MiniAudioStems`: stems start, pause and seek on the same engine sample, can be muted one by one, share speed, pitch shift and looping, report `drift()` and resync when they move apart (for example when a stream can't decode fast enough), and call `onComplete` at the end.
- Native `soundsPlayTogether`, `soundsStopTogether` and `soundsDrift` behind it.
- `MiniAudioSound.fromPcm` plays raw 8, 16, 24 bit or float PCM from `Bytes`.
- Added `MiniAudioStream`, a push stream with a lock free queue for audio made at runtime (voice chat, emulators, video, synthesis), with `queued`, `space`, `underruns` and `clear()`.
- Added `MiniAudioLoad` and `MiniAudioSound.loadAsync`, `loadBytesAsync` and `loadAssetAsync`, which decode on a native thread and hand the sound back from `MiniAudio.update()`. Loads can be cancelled.
- Effects: an eight band parametric equalizer with `MiniAudioFilter` types, a noise gate with hold and range, `MiniAudioDistortion` modes (soft, hard, fold, fuzz, tube) with a mix, a pitch shifter, auto pan, a six stage phaser, and the `telephone()` and `chipmunk()` presets.
- The native test covers the new effects, time stretching, stems, PCM, push streams and async loading.

1.10.0
------

- OGG Vorbis now decodes everywhere: sounds, streams, decoded one shots, analysis and rendering. The bundled stb_vorbis is compiled inside a namespace, so it can't clash with another copy in the same app.
- Added a compressor (threshold, ratio, attack, release, makeup gain and soft knee), a peak limiter with a hard ceiling, chorus with a `flanger` preset, tremolo and stereo `width` to `MiniAudioEffects`, plus `reduction` for gain reduction meters and the `master()` and `underwater()` presets.
- Added `MiniAudioRender`: `mix` renders files with offsets, volume and pan into a WAV, optionally through a group's effects and normalized to a peak; `convert`, `reverse` and `trim` (with fades). Each has an async version that runs on a thread and calls back from `MiniAudio.update()`.
- The effect chain can run on a buffer offline (`effectApplyBuffer`).
- The native test covers the new effects, rendering and OGG decoding.

1.9.0
-----

- Added `MiniAudioTempo.detect(lows, highs, length)`, which estimates the tempo and the first beat of a track from its analysis envelope (onset curve, autocorrelation with a comb over 2 and 4 beats, fine search to 0.01 BPM and phase search). It returns the BPM, the first beat offset in milliseconds and a confidence.

1.8.0
-----

- Added `MiniAudioMeter`, a level meter with attack and release ballistics, peak hold and fall, clip detection and a decibel scale.
- Added `MiniAudioCalibrator`, which keeps a window of drift samples and gives a median offset, jitter, confidence and an `onCalibrated` callback, rejecting outliers.

1.7.0
-----

- Added `MiniAudioSidechain`, which lowers a group while trigger sounds play above a threshold, with depth, attack, hold and release, for music that ducks under vocals or announcers.
- Added `MiniAudioBank` for sound effects with variations that never repeat twice in a row, volume and pitch variance, cooldowns, voice limits and a decoded memory budget that unloads the least recently used sounds.
- Added `MiniAudioMixer` with named snapshots of group volumes, faded transitions, `capture` and a `push` / `pop` stack for menus like pause.
- `MiniAudio.update()` runs per frame updaters, used by the sidechain.

1.6.1
-----

- Fixed a crash at startup on iOS when Lime also builds miniaudio: both defined the Objective-C class `ma_ios_notification_handler`, iOS used Lime's, and creating the device failed with an unrecognized selector. Ours is now `hxminiaudio_ios_notification_handler`.

1.6.0
-----

- Added `MiniAudioLatencyProbe`, which plays clicks through the speaker and hears them through the microphone to measure the round trip latency, with an output latency estimate, the spread between clicks and a noise floor check.
- Added `MiniAudio.outputPeriod`, the playback device's period in milliseconds.
- The engine records when each output callback runs, so engine times can be turned into wall clock times, and the microphone timestamps the first sample above a threshold.
- The native test covers the clock mapping.

1.5.0
-----

- Added `MiniAudioAnalysis` for whole sounds: length, peak, RMS, a gated loudness that skips silence, decibel values, crest factor, clipping, a min/max overview for waveform displays, and `gainTo(targetDb)` to normalize loudness without clipping. It reads files and encoded bytes (WAV, MP3, FLAC) or raw PCM, with a Haxe fallback for PCM on other targets.
- Added `MiniAudio.playTogether()`, which starts several sounds on the same engine time.
- Added `MiniAudioSync`, which keeps sounds such as an instrumental and its vocals aligned to a master sound and corrects drift past a tolerance.
- The native test covers the analysis functions.

1.4.0
-----

- Added time cues on sounds (`addCue`, `removeCue`, `hasCue`, `clearCues`, `cueCount`), fired from `MiniAudio.update()` and again on every loop.
- Added `pause`, `resume`, `restart`, `crossfade`, `progress` and `remaining` on sounds.
- Added `MiniAudioPlaylist` with crossfade, shuffle, repeat modes (`MiniAudioRepeat`), history for `previous` and `onTrackChange` / `onFinish`.
- Added `MiniAudioBeat`, a beat detector on the master spectrum with a BPM estimate.
- Added `MiniAudio.delay` and `MiniAudio.cancelDelay` for callbacks on the update loop.

1.3.0
-----

- Added a three band equalizer (`effects.setEqualizer`), room reverb (`setReverb`), `drive`, `setBitcrush` and a `radio` preset on groups and the master output.
- Added 3D spatial sounds (`spatial`, `setPosition`, `setVelocity`, `setDistance`, `relative`, `doppler`) and the listener (`MiniAudio.setListenerPosition`, `setListenerDirection`, `setListenerVelocity`, `setListenerUp`).
- Added `MiniAudioMicrophone` with input devices, a level meter and recording to WAV.
- The native test covers the new effects, spatial sounds and the microphone API.

1.2.0
-----

- Added output device switching while playing (`MiniAudio.selectDevice`, `selectDeviceByName`, `useDefaultDevice`, `selectedDevice`).
- Added `MiniAudio.onDeviceChange`, called when the output device changes or the system reroutes audio.
- Added `MiniAudio.spectrum` and `MiniAudio.waveform` for visualizers, read from the master output.
- Added recording of the master output to a WAV file (`startRecording`, `stopRecording`, `recording`, `recordingTime`, `recordingDropped`).
- Added tone and noise generators (`MiniAudioSound.tone`, `noise`, `frequency`, `amplitude`, `beep`).
- Added `playAt` and `stopAt` on the engine clock for sample accurate scheduling.
- The engine tries every backend in order until one opens a playback device, so device switching keeps working when the first backend has no device.
- Moved to MultiSliceCrew.

1.1.0
-----

- Added decoded sounds (`MiniAudioSound.decoded` and `decodedAsset`).
- Added one shots with voice limits (`playOneShot`, `maxVoices`, `voices`, `stopVoices`).
- Added effects on groups and the master output (`effects.lowPass`, `highPass`, `filterOrder`, `setEcho`, `gain`, `muffle`, `clear`).
- Added group fades, `duck` and `unduck`, and `onComplete` on sounds.
- Added `MiniAudio.devices()`.
- Releasing a group keeps its child groups playing.
- Added a native test that runs on the null backend.

1.0.0
-----

- First release as a haxelib, moved out of Funkin' Psych.
- Added loop points, `pan` and `pitch` getters on the native side and the playback device name.
- Lime projects get automatic updates and focus based suspend without any framework dependency.
