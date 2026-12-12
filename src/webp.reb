REBOL [
	Title:   "Rebol WebP Codec Extension"
	Name:    webp
	Version: 1.4.0.2
	Needs:   3.22.5
	Author:  @Oldes
	License: MIT
	Options: [delay]
	Url:     https://github.com/Oldes/Rebol-WebP
	Purpose: {
		Google's WebP image format, using libwebp: encoding and decoding of
		still images, and encoding of animations. Registers itself as the
		`webp` image codec, so `load` and `save` handle .webp files.

		Data only - never evaluated. The C header (gen-webp.h) and the
		command table (gen-webp.c) are generated from this file by
		make-extension.r3.
	}
]

;; ---------------------------------------------------------------------------
;; Banner put on top of the generated files.
logo: {//   ____  __   __        ______        __
//  / __ \/ /__/ /__ ___ /_  __/__ ____/ /
// / /_/ / / _  / -_|_-<_ / / / -_) __/ _ \
// \____/_/\_,_/\__/___(@)_/  \__/\__/_// /
//  ~~~ oldes.huhuman at gmail.com ~~~ /_/
//
// Project: Rebol/WebP extension
// SPDX-License-Identifier: MIT
// =============================================================================
// NOTE: auto-generated file, do not modify!}

;; ---------------------------------------------------------------------------
;; C-side configuration
;;
;; libwebp's headers are included here and not through `c-include:`, which
;; the generator emits only for the library build, while the declarations
;; below need them in both.
c-header: {
#include "webp/encode.h"
#include "webp/decode.h"
#include "webp/mux.h"

extern REBCNT Handle_WebPAnimEncoder;

// The encoder is allocated by libwebp, so the handle only holds a pointer
// to it (small enough to be kept inline in the handle's context).
typedef struct WebPAnimEncoderWrapper {
	WebPAnimEncoder* encoder;
} WebPAnimEncoderWrapper;

int  WebPAnimEncoder_free(void* hndl);
int  WebPAnimEncoder_mold(REBHOB *hob, REBSER *str);
int  Webp_Init_Commands(void);
}

;; ---------------------------------------------------------------------------
;; Words resolved at init time through RL_MAP_WORDS.
;;
;; `arg` must list the names of `config-options` below, `anim` the names of
;; `anim-options`, and `preset` and
;; `hint` the words of `config-presets` and `image-hints` - in the same
;; order, because W_WEBP_PRESET_* and W_WEBP_HINT_* minus one are libwebp's
;; WebPPreset and WebPImageHint values.
words: [
	arg: [
		alpha-compression alpha-filtering alpha-quality autofilter background
		emulate-jpeg-size exact filter-sharpness filter-strength hint lossless
		low-memory method multi-threaded near-lossless partition-limit
		partitions pass preprocessing preset psnr qmax qmin quality segments
		sharp-yuv size sns-strength strong progress verbose
	]
	anim: [allow-mixed background kmax kmin loop-count minimize-size]
	preset: [default picture photo drawing icon text]
	hint:   [default picture photo graph]
]

;; ---------------------------------------------------------------------------
;; Commands. Order is significant - it fixes the command indices.
;; The `_init` command is injected as the first one by the generator.
commands: [
	encode: [
		"Encode an image into WebP format"
		image [image!] "Rebol image to be encoded"
	]
	decode: [
		"Decode a WebP image into a Rebol image"
		data [binary!] "Binary data containing an encoded WebP image"
	]
	config: [
		"Set codec's parameters. They can be useful to better balance the trade-off between compression efficiency and processing time."
		spec [word! block!] "Preset name (photo, picture, drawing, icon, text) or block with parameters"
	]
	anim-encoder: [
		"Initialize a new WebP Image Encoder"
		size [pair!] "Size of the output"
		/options "Encoder options (see `anim-options`)"
		 spec [block!]
	]
	encode-frame: [
		"Encode an image into a WebPAnimEncoder object"
		encoder [handle!] "WebPAnimEncoder object to which the frame is to be added"
		time  [time!]  "Timestamp of this frame"
		image [image! none!] "Rebol image to be added. If none, the animation will be assembled into a binary."
	]
]

;; ---------------------------------------------------------------------------
;; Module body.
mezzanine: [
config-presets: [
	default
	picture  ;; digital picture, like portrait, inner shot
	photo    ;; outdoor photograph, with natural lighting
	drawing  ;; hand or line drawing, with high-contrast details
	icon     ;; small-sized colorful images
	text     ;; text-like
]
image-hints: [
	default
	picture  ;; digital picture, like portrait, inner shot
	photo    ;; outdoor photograph, with natural lighting
	graph    ;; discrete tone image (graph, map-tile etc).
]

config-options: [
	;- Encoder options
    alpha-compression logic!   "Algorithm for encoding the alpha plane (default is compressed with WebP lossless)"
    alpha-filtering   integer! "Predictive filtering method for alpha plane. 0: none, 1: fast, 2: best. Default if 1"
    alpha-quality     number!  "Between 0 (smallest size) and 100 (lossless). Default is 100"
    autofilter        logic!   "Auto adjust filter's strength"
    background        tuple!   "Background color used for alpha blending (or none)"
    emulate-jpeg-size logic!   "If true, compression parameters will be remapped to better match the expected output size from JPEG compression. Generally, the output size will be similar but the degradation will be lower"
    exact             logic!   "Preserve the exact RGB values under transparent area. Otherwise, discard this invisible RGB information for better compression. The default is off"
    filter-sharpness  integer! "Range: [0 = off .. 7 = least sharp]"
    filter-strength   integer! "Range: [0 = off .. 100 = strongest]"
    hint              word!    "Hint for image type (lossless only for now)"
    lossless          logic!   "Lossless encoding (an integer 0..9 selects a lossless preset)"
    low-memory        logic!   "If set, reduce memory usage (but increase CPU use)"
    method            integer! "Quality/speed trade-off (0=fast, 6=slower-better)"
    multi-threaded    logic!   "Try and use multi-threaded encoding"
    near-lossless     integer! "Near lossless encoding [0 = max loss .. 100 = off (default)]"
    partition-limit   integer! "Quality degradation allowed to fit the 512k limit on prediction modes coding (0: no degradation, 100: maximum possible degradation)"
    partitions        integer! "Log2(number of token partitions) in [0..3]. Default is set to 0 for easier progressive decoding"
    pass              integer! "Number of entropy-analysis passes (in [1..10])"
    preprocessing     integer! "0=none, 1=segment-smooth, 2=pseudo-random dithering"
    preset            word!    "One of `config-presets`"
    psnr              number!  "If non-zero, specifies the minimal distortion to try to achieve. Takes precedence over target_size."
    qmax              integer! "Maximum permissible quality factor"
    qmin              integer! "Minimum permissible quality factor"
    quality           number!  "Between 0 and 100 (or 0% .. 100%)"
    segments          integer! "Maximum number of segments to use, in [1..4]"
    sharp-yuv         logic!   "If needed, use sharp (and slow) RGB->YUV conversion"
    size              integer! "If non-zero, set the desired target size in bytes. Takes precedence over the 'compression' parameter."
    sns-strength      integer! "Spatial Noise Shaping. 0=off, 100=maximum."
    strong            logic!   "Filtering type (only used if filter-strength > 0 or autofilter > 0)"

    ;- Output options
    progress          logic!   "Report encoding progress"
    verbose           integer! "Verbosity level (0 = no output 3 = maximum verbosity)"
]

anim-options: [
    allow-mixed       logic!   "Encode each frame both lossy and lossless and keep the smaller one (slower)"
    background        tuple!   "Background color of the canvas (a hint for the viewer; default 255.255.255.255)"
    kmax              integer! "Maximum distance between key frames (0 = no key frames inserted, 1 = all frames are key frames)"
    kmin              integer! "Minimum distance between key frames (adjusted to kmax / 2 + 1 .. kmax - 1)"
    loop-count        integer! "Number of times to repeat the animation (0 = infinite, the default)"
    minimize-size     logic!   "Minimize the output size (slow); disables the key frame insertion"
]

register-codec [
	name:  'webp
	type:  'image
	title: "Google's image file format with lossless and lossy compression"
	suffixes: [%.webp]
	;; Through the module, as `decode` and `encode` here are the codec's own
	;; fields, not the commands.
	decode:  func [data [binary!]][system/modules/webp/decode data]
	encode:  func [data [image! ]][system/modules/webp/encode data]
	identify: func [data [binary!]][parse data [#{52494646} 4 skip #{57454250} to end]]
]
]
