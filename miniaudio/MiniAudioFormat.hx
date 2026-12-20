package miniaudio;

import haxe.io.Bytes;

enum abstract MiniAudioFormat(String) to String
{
	var WAV = "wav";
	var MP3 = "mp3";
	var FLAC = "flac";
	var VORBIS = "vorbis";
	var OPUS = "opus";
	var AIFF = "aiff";
	var MP4 = "mp4";
	var UNKNOWN = "unknown";

	/**
	 * Whether miniaudio can decode this format.
	 */
	public var supported(get, never):Bool;

	inline function get_supported():Bool
	{
		return this == WAV || this == MP3 || this == FLAC || this == VORBIS;
	}

	/**
	 * Finds the format from the first bytes of a file, without trusting its extension.
	 */
	public static function detect(bytes:Bytes):MiniAudioFormat
	{
		if (bytes == null || bytes.length < 12) return UNKNOWN;
		if (tag(bytes, 0, "RIFF") && (tag(bytes, 8, "WAVE") || tag(bytes, 8, "RF64"))) return WAV;
		if (tag(bytes, 0, "RF64") || tag(bytes, 0, "BW64")) return WAV;
		if (tag(bytes, 0, "fLaC")) return FLAC;
		if (tag(bytes, 0, "FORM") && (tag(bytes, 8, "AIFF") || tag(bytes, 8, "AIFC"))) return AIFF;
		if (tag(bytes, 4, "ftyp")) return MP4;
		if (tag(bytes, 0, "OggS"))
		{
			var end:Int = bytes.length < 256 ? bytes.length : 256;
			for (i in 0...end - 8)
			{
				if (tag(bytes, i, "OpusHead")) return OPUS;
				if (bytes.get(i) == 1 && tag(bytes, i + 1, "vorbis")) return VORBIS;
				if (bytes.get(i) == 0x7F && tag(bytes, i + 1, "FLAC")) return FLAC;
			}
			return UNKNOWN;
		}
		if (tag(bytes, 0, "ID3")) return MP3;
		if (bytes.get(0) == 0xFF && (bytes.get(1) & 0xE0) == 0xE0) return MP3;
		return UNKNOWN;
	}

	/**
	 * Reads the first bytes of a file and finds its format.
	 */
	public static function detectFile(path:String):MiniAudioFormat
	{
		#if sys
		try
		{
			var input = sys.io.File.read(path, true);
			var head:Bytes = Bytes.alloc(256);
			var read:Int = 0;
			try
			{
				read = input.readBytes(head, 0, 256);
			}
			catch (_:haxe.io.Eof) {}
			input.close();
			return detect(head.sub(0, read));
		}
		catch (_:Dynamic) {}
		#end
		return UNKNOWN;
	}

	static function tag(bytes:Bytes, offset:Int, text:String):Bool
	{
		if (offset < 0 || offset + text.length > bytes.length) return false;
		for (i in 0...text.length)
			if (bytes.get(offset + i) != text.charCodeAt(i)) return false;
		return true;
	}
}
