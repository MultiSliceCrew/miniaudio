package miniaudio;

import haxe.io.Bytes;

typedef MiniAudioArchiveEntry =
{
	var name:String;
	var offset:Int;
	var compressedSize:Int;
	var size:Int;
	var method:Int;
}

/**
 * Plays sounds stored inside a zip file, such as a mod pack, without extracting it.
 * Only the central directory is read when it opens; each sound is read and inflated when asked for.
 */
class MiniAudioArchive
{
	public var path(default, null):String;
	public var entries(default, null):Map<String, MiniAudioArchiveEntry> = new Map();

	var bytes:Null<Bytes>;

	function new() {}

	/**
	 * Opens a zip file on disk. Returns `null` when it is not a readable zip.
	 */
	public static function open(path:String):Null<MiniAudioArchive>
	{
		#if sys
		try
		{
			var archive = new MiniAudioArchive();
			archive.path = path;
			var input = sys.io.File.read(path, true);
			var ok:Bool = archive.readDirectory(function(position:Int, length:Int):Bytes
			{
				input.seek(position, SeekBegin);
				return input.read(length);
			}, sys.FileSystem.stat(path).size);
			input.close();
			return ok ? archive : null;
		}
		catch (_:Dynamic) {}
		#end
		return null;
	}

	/**
	 * Opens a zip that is already in memory, such as one read from the app's assets.
	 */
	public static function fromBytes(data:Bytes):Null<MiniAudioArchive>
	{
		if (data == null) return null;
		var archive = new MiniAudioArchive();
		archive.bytes = data;
		return archive.readDirectory(function(position:Int, length:Int):Bytes return data.sub(position, length), data.length) ? archive : null;
	}

	/**
	 * Names of every file in the archive, optionally only those ending with `extension`.
	 */
	public function list(?extension:String):Array<String>
	{
		var names:Array<String> = [];
		for (name in entries.keys())
			if (extension == null || StringTools.endsWith(name.toLowerCase(), extension.toLowerCase())) names.push(name);
		names.sort(Reflect.compare);
		return names;
	}

	public inline function exists(name:String):Bool
	{
		return entries.exists(normalize(name));
	}

	/**
	 * The uncompressed bytes of a file in the archive.
	 */
	public function read(name:String):Null<Bytes>
	{
		var entry = entries.get(normalize(name));
		if (entry == null) return null;
		var header:Null<Bytes> = slice(entry.offset, 30);
		if (header == null || header.getInt32(0) != 0x04034B50) return null;
		var start:Int = entry.offset + 30 + header.getUInt16(26) + header.getUInt16(28);
		var raw:Null<Bytes> = slice(start, entry.compressedSize);
		if (raw == null) return null;
		return switch (entry.method)
		{
			case 0: raw;
			case 8: inflate(raw, entry.size);
			default: null;
		}
	}

	/**
	 * Loads a sound from the archive. Compressed audio stays compressed in memory and is decoded while it plays,
	 * unless `decode` is true.
	 */
	public function sound(name:String, decode:Bool = false, ?group:MiniAudioGroup):Null<MiniAudioSound>
	{
		var data:Null<Bytes> = read(name);
		if (data == null || !MiniAudioFormat.detect(data).supported) return null;
		return decode ? MiniAudioSound.decoded(data, group) : MiniAudioSound.fromBytes(data, group);
	}

	/**
	 * Decodes a sound from the archive on a background thread.
	 */
	public function soundAsync(name:String, onLoad:MiniAudioSound->Void, ?group:MiniAudioGroup):Null<MiniAudioLoad>
	{
		var data:Null<Bytes> = read(name);
		if (data == null || !MiniAudioFormat.detect(data).supported) return null;
		return MiniAudioLoad.bytes(data, onLoad, group);
	}

	function slice(position:Int, length:Int):Null<Bytes>
	{
		if (length < 0) return null;
		if (bytes != null) return position + length <= bytes.length ? bytes.sub(position, length) : null;
		#if sys
		try
		{
			var input = sys.io.File.read(path, true);
			input.seek(position, SeekBegin);
			var data:Bytes = input.read(length);
			input.close();
			return data;
		}
		catch (_:Dynamic) {}
		#end
		return null;
	}

	function readDirectory(readAt:(Int, Int) -> Bytes, fileSize:Int):Bool
	{
		var tailSize:Int = fileSize < 65557 ? fileSize : 65557;
		if (tailSize < 22) return false;
		var tail:Bytes = readAt(fileSize - tailSize, tailSize);
		var end:Int = -1;
		var i:Int = tail.length - 22;
		while (i >= 0)
		{
			if (tail.getInt32(i) == 0x06054B50)
			{
				end = i;
				break;
			}
			i--;
		}
		if (end < 0) return false;
		var count:Int = tail.getUInt16(end + 10);
		var directorySize:Int = tail.getInt32(end + 12);
		var directoryOffset:Int = tail.getInt32(end + 16);
		if (directoryOffset < 0 || directorySize < 0 || directoryOffset + directorySize > fileSize) return false;
		var directory:Bytes = readAt(directoryOffset, directorySize);
		var position:Int = 0;
		for (_ in 0...count)
		{
			if (position + 46 > directory.length || directory.getInt32(position) != 0x02014B50) return false;
			var method:Int = directory.getUInt16(position + 10);
			var compressedSize:Int = directory.getInt32(position + 20);
			var size:Int = directory.getInt32(position + 24);
			var nameLength:Int = directory.getUInt16(position + 28);
			var extraLength:Int = directory.getUInt16(position + 30);
			var commentLength:Int = directory.getUInt16(position + 32);
			var offset:Int = directory.getInt32(position + 42);
			var name:String = directory.getString(position + 46, nameLength);
			if (!StringTools.endsWith(name, "/"))
				entries.set(normalize(name), {name: name, offset: offset, compressedSize: compressedSize, size: size, method: method});
			position += 46 + nameLength + extraLength + commentLength;
		}
		return true;
	}

	static function inflate(raw:Bytes, size:Int):Null<Bytes>
	{
		try
		{
			#if cpp
			if (size > 0)
			{
				var output:Bytes = Bytes.alloc(size);
				var inflater = new haxe.zip.Uncompress(-15);
				inflater.setFlushMode(FINISH);
				var result = inflater.execute(raw, 0, output, 0);
				inflater.close();
				return result.write == size ? output : null;
			}
			#end
			var inflater = new haxe.zip.InflateImpl(new haxe.io.BytesInput(raw), false, false);
			var buffer = new haxe.io.BytesBuffer();
			var chunk:Bytes = Bytes.alloc(65536);
			while (true)
			{
				var read:Int = inflater.readBytes(chunk, 0, chunk.length);
				buffer.addBytes(chunk, 0, read);
				if (read < chunk.length) break;
			}
			return buffer.getBytes();
		}
		catch (_:Dynamic)
		{
			return null;
		}
	}

	static inline function normalize(name:String):String
	{
		return StringTools.replace(name, "\\", "/").toLowerCase();
	}
}
