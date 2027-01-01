package miniaudio;

class MiniAudioProfile
{
	public static var presets(get, never):Map<String, MiniAudioProfile>;

	static var known:Null<Map<String, MiniAudioProfile>>;
	static final OFF_WHEN_ZERO:Array<String> = [
		'low', 'mid', 'high', 'drive', 'distortion', 'compress', 'chorusMix', 'phaserMix', 'tremoloDepth', 'panDepth', 'reverbWet', 'echoWet', 'roomWet', 'centerCut', 'virtualBass', 'crossfeed', 'orbit'
	];
	static final NUMBERS:Array<String> = [
		'low', 'lowHz', 'mid', 'midHz', 'high', 'highHz', 'lowPass', 'highPass', 'width', 'drive', 'distortion', 'distortionMix', 'compress', 'chorusRate',
		'chorusDepth', 'chorusDelay', 'chorusFeedback', 'chorusMix', 'phaserRate', 'phaserDepth', 'phaserFeedback', 'phaserMix', 'tremoloRate',
		'tremoloDepth', 'panRate', 'panDepth', 'reverbRoom', 'reverbDamping', 'reverbWet', 'echoDelay', 'echoFeedback', 'echoWet', 'roomSeconds',
		'roomDamping', 'roomWet', 'crushBits', 'crushRate', 'pitch', 'centerCut', 'centerLow', 'centerHigh', 'virtualBass',
		'virtualBassHz', 'crossfeed', 'orbit', 'orbitSeconds'
	];

	public var id:String;
	public var low:Float = 0;
	public var lowHz:Float = 110;
	public var mid:Float = 0;
	public var midHz:Float = 1000;
	public var high:Float = 0;
	public var highHz:Float = 6000;
	public var lowPass:Float = 0;
	public var highPass:Float = 0;
	public var width:Float = 1;
	public var drive:Float = 0;
	public var distortion:Float = 0;
	public var distortionMix:Float = 0.5;
	public var compress:Float = 0;
	public var chorusRate:Float = 0.5;
	public var chorusDepth:Float = 3;
	public var chorusDelay:Float = 15;
	public var chorusFeedback:Float = 0.1;
	public var chorusMix:Float = 0;
	public var phaserRate:Float = 0.3;
	public var phaserDepth:Float = 0.6;
	public var phaserFeedback:Float = 0.4;
	public var phaserMix:Float = 0;
	public var tremoloRate:Float = 4;
	public var tremoloDepth:Float = 0;
	public var panRate:Float = 0.2;
	public var panDepth:Float = 0;
	public var reverbRoom:Float = 0.5;
	public var reverbDamping:Float = 0.5;
	public var reverbWet:Float = 0;
	public var echoDelay:Float = 180;
	public var echoFeedback:Float = 0.25;
	public var echoWet:Float = 0;
	public var roomSeconds:Float = 1.6;
	public var roomDamping:Float = 0.5;
	public var roomWet:Float = 0;
	public var crushBits:Float = 0;
	public var crushRate:Float = 1;
	public var pitch:Float = 0;
	public var centerCut:Float = 0;
	public var centerLow:Float = 120;
	public var centerHigh:Float = 9000;
	public var virtualBass:Float = 0;
	public var virtualBassHz:Float = 150;
	public var crossfeed:Float = 0;
	public var orbit:Float = 0;
	public var orbitSeconds:Float = 8;

	public function new(id:String, ?values:Dynamic)
	{
		this.id = id;
		if (values != null) read(values);
	}

	public static function get(id:String):Null<MiniAudioProfile>
	{
		return id == null ? null : presets.get(id.toLowerCase());
	}

	public static function register(profile:MiniAudioProfile):Void
	{
		if (profile != null && profile.id != null) presets.set(profile.id.toLowerCase(), profile);
	}

	public static function parse(value:Dynamic, id:String = 'custom'):Null<MiniAudioProfile>
	{
		if (value == null) return null;
		if (value is String) return get(value);
		if (value is MiniAudioProfile) return cast value;
		if (!Reflect.isObject(value)) return null;
		var base:Null<MiniAudioProfile> = get(Reflect.field(value, 'base'));
		var result:MiniAudioProfile = base != null ? base.copy(id) : new MiniAudioProfile(id);
		result.read(value);
		return result;
	}

	public static function match(tone:MiniAudioTone):MiniAudioProfile
	{
		var best:Null<MiniAudioProfile> = null;
		var least:Float = Math.POSITIVE_INFINITY;
		for (place in PLACES)
		{
			var gap:Float = square(place.at[0] - tone.depth) + square(place.at[1] - tone.brightness) + square(place.at[2] - tone.density) + square(place.at[3] - tone.openness) * 0.7 + square(place.at[4] - tone.motion) * 0.7;
			if (gap >= least) continue;
			var profile:Null<MiniAudioProfile> = get(place.id);
			if (profile == null) continue;
			least = gap;
			best = profile;
		}
		return best ?? new MiniAudioProfile('none');
	}

	static final PLACES:Array<{id:String, at:Array<Float>}> = [
		{id: 'club', at: [0.8, 0.35, 0.95, 0.4, 0.5]},
		{id: 'arena', at: [0.5, 0.75, 0.75, 0.6, 0.35]},
		{id: 'hall', at: [0.35, 0.5, 0.25, 0.6, 0.35]},
		{id: 'stage', at: [0.45, 0.6, 0.5, 0.4, 0.5]},
		{id: 'street', at: [0.55, 0.45, 0.6, 0.4, 0.7]},
		{id: 'breeze', at: [0.35, 0.8, 0.4, 0.75, 0.45]},
		{id: 'dream', at: [0.5, 0.45, 0.3, 0.85, 0.45]},
		{id: 'night', at: [0.8, 0.3, 0.4, 0.4, 0.35]},
		{id: 'vinyl', at: [0.2, 0.25, 0.3, 0.35, 0.4]},
		{id: 'factory', at: [0.65, 0.85, 0.8, 0.4, 0.5]},
		{id: 'haunted', at: [0.5, 0.2, 0.25, 0.35, 0.7]},
		{id: 'mall', at: [0.55, 0.6, 0.25, 0.5, 0.75]}
	];

	public function tailor(tone:MiniAudioTone, amount:Float = 1):MiniAudioProfile
	{
		var result:MiniAudioProfile = copy();
		if (silent) return result;
		var force:Float = clamp(amount);
		var bass:Float = tone.depth - 0.5;
		var bright:Float = tone.brightness - 0.5;
		var dense:Float = tone.density - 0.5;
		var open:Float = tone.openness - 0.5;
		result.low += (low > 0 ? -low * 0.8 * bass : -2 * bass) * force;
		result.high += (high > 0 ? -high * 0.8 * bright : -2 * bright) * force;
		result.lowHz *= 1 + 0.35 * bass * force;
		result.reverbWet = clamp(reverbWet * (1 - 0.7 * dense * force));
		result.echoWet = clamp(echoWet * (1 - 0.7 * dense * force));
		result.reverbRoom = clamp(reverbRoom * (1 - 0.15 * dense * force));
		result.reverbDamping = clamp(reverbDamping + 0.25 * bright * force);
		if (width > 1) result.width = 1 + (width - 1) * (1 - 0.8 * open * force);
		result.echoDelay *= 1 - 0.2 * dense * force;
		return result;
	}

	public function blend(other:MiniAudioProfile, amount:Float, ?id:String):MiniAudioProfile
	{
		var result:MiniAudioProfile = copy(id);
		var t:Float = clamp(amount);
		for (field in NUMBERS)
		{
			var from:Float = Reflect.field(this, field);
			var to:Float = Reflect.field(other, field);
			if (field == 'lowPass') result.lowPass = crossover(from, to, t, 20000);
			else if (field == 'highPass') result.highPass = crossover(from, to, t, 20);
			else if (field == 'crushBits') result.crushBits = from <= 0 && to <= 0 ? 0 : (from <= 0 ? 16 : from) + ((to <= 0 ? 16 : to) - (from <= 0 ? 16 : from)) * t;
			else Reflect.setField(result, field, from + (to - from) * t);
		}
		return result;
	}

	static function crossover(from:Float, to:Float, t:Float, open:Float):Float
	{
		if (from <= 0 && to <= 0) return 0;
		var a:Float = from <= 0 ? open : from;
		var b:Float = to <= 0 ? open : to;
		return a * Math.pow(b / a, t);
	}

	public function apply(effects:MiniAudioEffects, amount:Float = 1):Void
	{
		if (amount != 1)
		{
			new MiniAudioProfile(id).blend(this, amount).apply(effects);
			return;
		}
		effects.clear();
		if (highPass > 0) effects.highPass = highPass;
		if (lowPass > 0) effects.lowPass = lowPass;
		if (low != 0 || mid != 0 || high != 0) effects.setEqualizer(low, mid, high, lowHz, midHz, highHz);
		if (compress > 0) effects.setCompressor(-12 - 12 * compress, 1.5 + 2.5 * compress, 12, 160, 3 * compress, 8);
		if (drive > 0) effects.drive = drive;
		if (distortion > 0) effects.setDistortion(TUBE, distortion, distortionMix);
		if (crushBits >= 1 && crushBits < 16 || crushRate >= 2) effects.setBitcrush(crushBits >= 1 && crushBits < 16 ? Math.round(crushBits) : 16, Std.int(Math.max(1, Math.round(crushRate))));
		if (pitch != 0) effects.pitchShift = pitch;
		if (centerCut > 0) effects.setCenterCut(centerCut, centerLow, centerHigh);
		if (chorusMix > 0) effects.setChorus(chorusRate, chorusDepth, chorusDelay, chorusFeedback, chorusMix);
		if (tremoloDepth > 0) effects.setTremolo(tremoloRate, tremoloDepth);
		if (phaserMix > 0) effects.setPhaser(phaserRate, phaserDepth, phaserFeedback, phaserMix);
		if (panDepth > 0) effects.setAutoPan(panRate, panDepth);
		if (reverbWet > 0) effects.setReverb(reverbRoom, reverbDamping, reverbWet);
		if (echoWet > 0) effects.setEcho(echoDelay, echoFeedback, echoWet);
		if (width != 1) effects.width = width;
		if (roomWet > 0) effects.setConvolutionRoom(roomSeconds, roomDamping, roomWet);
		if (virtualBass > 0) effects.setVirtualBass(virtualBass, virtualBassHz);
		if (orbit > 0) effects.setOrbit(orbitSeconds, orbit);
		if (crossfeed > 0) effects.setCrossfeed(crossfeed);
	}

	public function copy(?id:String):MiniAudioProfile
	{
		var result:MiniAudioProfile = new MiniAudioProfile(id ?? this.id);
		for (field in NUMBERS)
			Reflect.setField(result, field, Reflect.field(this, field));
		return result;
	}

	public function read(values:Dynamic):Void
	{
		for (field in NUMBERS)
		{
			if (!Reflect.hasField(values, field)) continue;
			var number:Float = Std.parseFloat(Std.string(Reflect.field(values, field)));
			if (!Math.isNaN(number)) Reflect.setField(this, field, number);
		}
	}

	public function toDynamic():Dynamic
	{
		var plain:MiniAudioProfile = new MiniAudioProfile(id);
		var result:Dynamic = {};
		for (field in NUMBERS)
			if (Reflect.field(this, field) != Reflect.field(plain, field)) Reflect.setField(result, field, Reflect.field(this, field));
		return result;
	}

	public var silent(get, never):Bool;

	function get_silent():Bool
	{
		for (field in OFF_WHEN_ZERO)
			if (Reflect.field(this, field) != 0) return false;
		return width == 1 && lowPass <= 0 && highPass <= 0 && (crushBits < 1 || crushBits >= 16) && crushRate < 2 && pitch == 0;
	}

	static inline function clamp(value:Float):Float
	{
		return value < 0 ? 0 : (value > 1 ? 1 : value);
	}

	static inline function square(value:Float):Float
	{
		return value * value;
	}

	static function get_presets():Map<String, MiniAudioProfile>
	{
		if (known != null) return known;
		known = [];
		for (id => values in BUILT_IN)
			known.set(id, new MiniAudioProfile(id, values));
		return known;
	}

	static final BUILT_IN:Map<String, Dynamic> = [
		'none' => {},
		'stage' => {low: 2.5, high: 2, width: 1.18, reverbRoom: 0.5, reverbDamping: 0.4, reverbWet: 0.28, compress: 0.2},
		'hall' => {low: 1, high: 1.5, width: 1.3, reverbRoom: 0.84, reverbDamping: 0.3, reverbWet: 0.42},
		'club' => {low: 6, lowHz: 85, mid: -2.5, midHz: 700, high: 2, compress: 0.55, drive: 0.04, reverbRoom: 0.3, reverbDamping: 0.75, reverbWet: 0.12},
		'arena' => {low: 3.5, high: -1, width: 1.35, compress: 0.3, reverbRoom: 0.92, reverbDamping: 0.55, reverbWet: 0.3, echoDelay: 145, echoFeedback: 0.2, echoWet: 0.14},
		'haunted' => {low: 2.5, mid: -1, high: -4, lowPass: 9000, width: 1.25, chorusRate: 0.22, chorusDepth: 3.5, chorusDelay: 18, chorusMix: 0.26, reverbRoom: 0.96, reverbDamping: 0.7, reverbWet: 0.42},
		'street' => {highPass: 45, mid: 1.5, midHz: 1500, high: 2, width: 1.2, reverbRoom: 0.35, reverbDamping: 0.2, reverbWet: 0.1, echoDelay: 95, echoFeedback: 0.14, echoWet: 0.2},
		'breeze' => {low: -1, high: 4, highHz: 7000, width: 1.5, reverbRoom: 0.5, reverbDamping: 0.1, reverbWet: 0.14, phaserRate: 0.12, phaserDepth: 0.5, phaserFeedback: 0.2, phaserMix: 0.16},
		'mall' => {highPass: 40, mid: -1, midHz: 500, high: 2, width: 1.3, reverbRoom: 0.86, reverbDamping: 0.2, reverbWet: 0.3, echoDelay: 210, echoFeedback: 0.2, echoWet: 0.1},
		'pixel' => {low: 1.5, high: 3, lowPass: 11000, width: 0.7, crushBits: 7, crushRate: 3, compress: 0.25},
		'glitch' => {low: 2, high: 2, lowPass: 9500, crushBits: 6, crushRate: 4, phaserRate: 0.5, phaserDepth: 0.8, phaserFeedback: 0.6, phaserMix: 0.35, reverbRoom: 0.7, reverbDamping: 0.6, reverbWet: 0.16},
		'battlefield' => {highPass: 80, mid: 3.5, midHz: 1500, high: 1, drive: 0.16, compress: 0.45, width: 1.1, echoDelay: 125, echoFeedback: 0.18, echoWet: 0.16, reverbRoom: 0.4, reverbDamping: 0.6, reverbWet: 0.06},
		'night' => {low: 4, lowHz: 95, high: -3, lowPass: 7500, width: 1.2, reverbRoom: 0.65, reverbDamping: 0.75, reverbWet: 0.2, compress: 0.3},
		'storm' => {low: 4.5, lowHz: 90, high: 2.5, drive: 0.1, compress: 0.5, width: 1.35, reverbRoom: 0.75, reverbDamping: 0.5, reverbWet: 0.2, tremoloRate: 0.3, tremoloDepth: 0.12},
		'dream' => {mid: -1.5, high: 2, width: 1.6, chorusRate: 0.35, chorusDepth: 4, chorusDelay: 20, chorusMix: 0.38, reverbRoom: 0.88, reverbDamping: 0.25, reverbWet: 0.34},
		'vinyl' => {low: 3, high: -2.5, lowPass: 8000, width: 0.85, drive: 0.1, chorusRate: 0.55, chorusDepth: 1.6, chorusDelay: 10, chorusMix: 0.24},
		'factory' => {low: 3, high: 2.5, distortion: 0.22, distortionMix: 0.45, compress: 0.45, width: 1.15, reverbRoom: 0.4, reverbDamping: 0.3, reverbWet: 0.14, echoDelay: 70, echoFeedback: 0.2, echoWet: 0.1},
		'radio' => {highPass: 300, lowPass: 4200, mid: 5, midHz: 1800, drive: 0.2, compress: 0.6, width: 0.4},
		'underwater' => {low: 3, lowPass: 900, width: 1.2, chorusRate: 0.5, chorusDepth: 5, chorusDelay: 20, chorusMix: 0.35, reverbRoom: 0.7, reverbDamping: 0.6, reverbWet: 0.25},
		'cave' => {low: 1, lowPass: 10000, width: 1.3, reverbRoom: 1, reverbDamping: 0.35, reverbWet: 0.5, echoDelay: 320, echoFeedback: 0.35, echoWet: 0.2},
		'around' => {orbit: 1, orbitSeconds: 8, reverbRoom: 0.45, reverbDamping: 0.5, reverbWet: 0.1},
		'speaker' => {virtualBass: 1, virtualBassHz: 170, high: 1, compress: 0.25},
		'headphones' => {crossfeed: 0.6}
	];
}
