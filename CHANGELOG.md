Changelog
=========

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
