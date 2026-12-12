Rebol [
	Title:   "Rebol/WebP extension CI test"
	Needs:   3.22.5
	Purpose: {
		Exercises the extension's whole surface - the codec, still image
		encoding and decoding, every config option, the animation encoder,
		and every way the commands can refuse a call.

		Usage:
			r3 ci-test.r3            ;; full run
			r3 ci-test.r3 --quick    ;; skips the recycle loop and the drawing

		Exits with 1 if any assertion failed, so it can gate CI.
	}
]

print ["Running test on Rebol build:" mold to-block system/build]
system/options/quiet: false
system/options/log/rebol: 4

if CI?: any [
	"true" = get-env "CI"
	"true" = get-env "GITHUB_ACTIONS"
	"true" = get-env "TRAVIS"
	"true" = get-env "CIRCLECI"
	"true" = get-env "GITLAB_CI"
][
	;; configure modules location for the CI test
	system/options/modules: dirize to-rebol-file any [
		get-env 'REBOL_MODULES_DIR
		what-dir
	]
]

;; Honour an explicit directory outside CI as well, so a local run can be
;; pointed at the build output without pretending to be a CI runner.
if all [not CI?  modules-dir: get-env 'REBOL_MODULES_DIR][
	system/options/modules: dirize to-rebol-file modules-dir
]

webp: import webp

print as-yellow "Content of the module..."
? webp

;;=============================================================================
;; Minimal self-contained harness
;;=============================================================================

test-count: 0
fail-count: 0
skip-count: 0
failed: copy []

group: func ["Starts a named group of tests" name [string!]][
	print ajoin [lf as-yellow "== " as-yellow name]
]

;; NOTE: plain `func` with explicit locals - `function` would collect the
;; counter set-words as locals and the totals would never move.
;;
;; A test block must EVALUATE to true; anything else counts as a failure and
;; is printed as the detail, so a check can hand back a string saying what
;; went wrong. Never use `return` inside one - it would return from
;; `--test--` itself and the result would never be counted.
--test--: func [
	"Passes when the code block evaluates to true"
	name [string!]
	code [block!]
	/local result
][
	test-count: test-count + 1
	result: try code
	case [
		error? :result [
			fail-count: fail-count + 1
			append failed name
			print [as-red "[FAIL]" name]
			print [as-red "      " mold/flat :result]
		]
		:result = true [
			print [as-green "[ ok ]" name]
		]
		true [
			fail-count: fail-count + 1
			append failed name
			print [as-red "[FAIL]" name "=>" mold/flat/part :result 60]
		]
	]
	:result
]

--skip--: func ["Counts a test which cannot run here" name [string!]][
	skip-count: skip-count + 1
	print [as-purple "[skip]" name]
]

--rejects--: func [
	"Checks that the code is refused with an error"
	label [string!]
	code  [block!]
][
	--test-- ajoin [label " is refused"] compose/only [error? try (code)]
]

summary: does [
	print ajoin [lf as-yellow "-----------------------------------------------------------------------------"]
	print [
		"tests:" test-count
		as-green ajoin ["passed: " test-count - fail-count - skip-count]
		either fail-count > 0 [as-red ajoin ["failed: " fail-count]][ajoin ["failed: " fail-count]]
		as-purple ajoin ["skipped: " skip-count]
	]
	if fail-count > 0 [
		print as-red ajoin ["^/Failed tests:^/  " mold/flat failed]
	]
	print ""
	quit/return either fail-count > 0 [1][0]
]

;;=============================================================================
;; Options and fixtures
;;=============================================================================

args: system/options/args
quick?: did find args "--quick" ;; skip the recycle loop and the drawing

;; A 64x48 gradient. The first 16 columns are fully transparent, the next 16
;; half transparent, the rest opaque - so the alpha plane is not trivial, and
;; the transparent pixels still have a colour which lossless encoding may
;; or may not keep.
make-test-image: function [][
	img: make image! 64x48
	alpha: make binary! 64 * 48
	repeat y 48 [
		repeat x 64 [
			poke img (y - 1 * 64) + x as-color (x * 4 - 1) (y * 5) 128
			append alpha case [x <= 16 [0] x <= 32 [128] true [255]]
		]
	]
	img/alpha: alpha
	img
]
img:  make-test-image
orig: copy img

;; Whether a decoded image has only opaque pixels.
opaque?: func [image [image!]][
	foreach a image/alpha [if a <> 255 [return false]]
	true
]

;; Output is kept quiet, so only the test results are printed.
webp/config [verbose: 0]

;; Encoded with the configuration the extension starts with. Must be the
;; very first encoding of the script.
bin-initial: webp/encode img

;;=============================================================================
group "Module surface"
;;=============================================================================

--test-- "module imported"             [module? webp]
--test-- "encode is a command"         [command? :webp/encode]
--test-- "decode is a command"         [command? :webp/decode]
--test-- "config is a command"         [command? :webp/config]
--test-- "anim-encoder is a command"   [command? :webp/anim-encoder]
--test-- "encode-frame is a command"   [command? :webp/encode-frame]
;; The generated `_init` command resolves the word lists once and is hidden
;; afterwards, so nothing in the module's interface should mention it.
--test-- "the generated _init command is hidden" [none? in webp '_init]
--test-- "the codec is registered"     [object? system/codecs/webp]
--test-- "the codec handles .webp"     [did find system/codecs/webp/suffixes %.webp]

;;=============================================================================
group "Still images"
;;=============================================================================

--test-- "encode returns a binary"           [binary? bin-initial]
--test-- "the result is a RIFF/WEBP file"    [#{52494646} = copy/part bin-initial 4]
--test-- "the codec identifies the result"   [system/codecs/webp/identify bin-initial]
--test-- "the codec does not identify a PNG" [not system/codecs/webp/identify #{89504E470D0A1A0A}]
--test-- "decode returns an image"           [image? webp/decode bin-initial]
--test-- "the decoded image has its size"    [i: webp/decode bin-initial  64x48 = i/size]
--test-- "the decoded image keeps the alpha" [not opaque? webp/decode bin-initial]

;; The data are read from the binary's index, not from its head.
--test-- "a binary which is not at its head is decoded" [
	image? webp/decode skip join #{CAFEBABE} bin-initial 4
]

webp/config [preset: 'default  lossless: true  exact: true]
--test-- "a lossless round trip is exact" [img = webp/decode webp/encode img]

;; Without `exact`, libwebp clears the colour of the transparent pixels -
;; in its input, which must not be the caller's image.
webp/config [exact: false]
--test-- "lossless encoding without exact keeps the source image" [
	webp/encode img
	img = orig
]
--test-- "lossless encoding without exact drops the hidden colour" [
	img <> webp/decode webp/encode img
]

webp/config [exact: true  background: 255.0.0]
--test-- "blending keeps the source image" [
	webp/encode img
	img = orig
]
--test-- "blending makes the result opaque" [opaque? webp/decode webp/encode img]
--test-- "blending puts the background under transparent pixels" [
	255.0.0.255 = first webp/decode webp/encode img
]
webp/config [background: none]
--test-- "blending can be turned off" [not opaque? webp/decode webp/encode img]

;;=============================================================================
group "Configuration"
;;=============================================================================

--test-- "config returns true" [webp/config [preset: 'default]]

;; A preset word picks the libwebp preset of the same name. (It used to
;; pick the next one, so `default` was really `picture`.)
--test-- "a preset changes the result" [
	webp/config 'photo
	bin-initial <> webp/encode img
]
--test-- "the default preset is the initial configuration" [
	webp/config 'default
	bin-initial == webp/encode img
]
--test-- "a preset in a block is the same as a preset word" [
	webp/config 'photo
	a: webp/encode img
	webp/config [preset: 'photo]
	a == webp/encode img
]

--test-- "quality as a percent is the same as a number" [
	webp/config [preset: 'default  quality: 50]
	a: webp/encode img
	webp/config [preset: 'default  quality: 50%]
	a == webp/encode img
]
--test-- "quality changes the result" [
	webp/config [preset: 'default  quality: 10]
	a: webp/encode img
	webp/config [preset: 'default  quality: 90]
	(length? a) < length? webp/encode img
]

;; Every documented option is accepted with a value of its documented type -
;; this also keeps `config-options` in step with the words the C side knows.
values: #[
	logic!   #(false)
	integer! 1
	number!  50
	tuple!   255.255.255
]
foreach [name type description] webp/config-options [
	;; (both word options, `preset` and `hint`, know `default`)
	value: either type = 'word! [to lit-word! 'default][values/:type]
	--test-- ajoin ["option " name " is accepted"] compose/deep [
		webp/config [(to set-word! name) (value)]
	]
]
webp/config [preset: 'default  background: none  progress: off  verbose: 0]

foreach word webp/config-presets [
	--test-- ajoin ["preset " word " is accepted"] compose [webp/config (to lit-word! word)]
]
foreach word webp/image-hints [
	--test-- ajoin ["hint " word " is accepted"] compose/deep [webp/config [hint: (to lit-word! word)]]
]
webp/config [preset: 'default]

--rejects-- "an unknown preset word"        [webp/config 'nonsense]
--rejects-- "an unknown preset in a block"  [webp/config [preset: 'nonsense]]
--rejects-- "an unknown hint"               [webp/config [hint: 'nonsense]]
--rejects-- "an unknown option"             [webp/config [nonsense: 1]]
--rejects-- "a value of a wrong type"       [webp/config [quality: "high"]]
--rejects-- "a logic option as an integer"  [webp/config [exact: 1]]
--rejects-- "an option without a value"     [webp/config [quality]]
--rejects-- "a value without an option"     [webp/config [50]]
--rejects-- "the quality of a PSNR as a percent" [webp/config [psnr: 50%]]

--test-- "a refusal is an invalid-arg error" [
	e: try [webp/config [nonsense: 1]]
	all [error? e  e/id = 'invalid-arg]
]
--test-- "a refused config leaves the configuration alone" [
	webp/config [preset: 'default  lossless: true  exact: true]
	try [webp/config [lossless: false  quality: "bad"]]
	img = webp/decode webp/encode img
]
webp/config [preset: 'default]

;;=============================================================================
group "Invalid input"
;;=============================================================================

--rejects-- "an empty binary"     [webp/decode #{}]
--rejects-- "a binary of garbage" [webp/decode #{0102030405060708090A0B0C0D0E0F10}]
--rejects-- "a PNG signature"     [webp/decode #{89504E470D0A1A0A0000000D49484452}]
--rejects-- "a truncated image"   [webp/decode copy/part bin-initial (length? bin-initial) - 10]
--test-- "a refusal is a codec-failed error" [
	e: try [webp/decode #{}]
	all [error? e  e/id = 'codec-failed  e/arg1 = 'webp]
]

;;=============================================================================
group "The image codec"
;;=============================================================================

tmp-file: %ci-test-tmp.webp
--test-- "save writes a WebP file" [
	save tmp-file img
	system/codecs/webp/identify read tmp-file
]
--test-- "load reads it back" [
	loaded: load tmp-file
	all [image? loaded  64x48 = loaded/size]
]
attempt [delete tmp-file]

--test-- "encode through the codec" [binary? encode 'webp img]
--test-- "decode through the codec" [image? decode 'webp bin-initial]

;;=============================================================================
group "Animation encoder"
;;=============================================================================

red:  make image! [32x24 255.0.0]
blue: make image! [32x24 0.0.255]

--test-- "anim-encoder returns a handle" [handle? enc: webp/anim-encoder 32x24]
--test-- "a handle can be molded" [string? mold enc]
--test-- "a frame is added"       [webp/encode-frame enc 0:0:0 red]
--test-- "another frame is added" [webp/encode-frame enc 0:0:0.5 blue]
--test-- "the frame is not modified" [red = make image! [32x24 255.0.0]]
--test-- "the animation is assembled" [binary? anim: webp/encode-frame enc 0:0:1 none]
--test-- "the animation is a RIFF/WEBP file" [system/codecs/webp/identify anim]
--test-- "the animation has an ANIM chunk"   [did find anim #{414E494D}]
--test-- "the animation has two frames" [
	n: 0  pos: anim
	while [pos: find/tail pos #{414E4D46}][n: n + 1]  ;; ANMF chunks
	any [n = 2  ajoin ["got " n " frames"]]
]
;; WebPDecode handles still images only.
--rejects-- "decoding an animation" [webp/decode anim]

enc: webp/anim-encoder 32x24
--rejects-- "a frame of another size" [webp/encode-frame enc 0:0:0 make image! 16x16]
enc: webp/anim-encoder 32x24
webp/encode-frame enc 0:0:1 red
--rejects-- "a frame going back in time" [webp/encode-frame enc 0:0:0 blue]

--rejects-- "an anim-encoder of no size"   [webp/anim-encoder 0x0]
--rejects-- "a handle of another type"     [webp/encode-frame binary #{} 0:0:0 none]
enc: webp/anim-encoder 32x24
release enc
--rejects-- "a released encoder"           [webp/encode-frame enc 0:0:0 red]

;;=============================================================================
group "Repeated use and recycling"
;;=============================================================================

either quick? [
	--skip-- "100 round trips and encoders with a recycle between them (--quick)"
][
	webp/config [preset: 'default  lossless: true  exact: true]
	--test-- "100 round trips and encoders with a recycle between them" [
		ok: true
		loop 100 [
			unless img = webp/decode webp/encode img [ok: false]
			enc: webp/anim-encoder 32x24
			webp/encode-frame enc 0:0:0 red
			webp/encode-frame enc 0:0:1 none
			recycle
		]
		ok
	]
	webp/config [preset: 'default]
]

;;=============================================================================
group "Drawing"
;;=============================================================================

;; Draws an animation with the Blend2D extension, which is not available on
;; all platforms, from %fish.png.
test-animation: function [][
	random/seed 2
	size: 480x480 ;; output size
	center: size / 2

	enc: webp/anim-encoder size
	webp/config [lossless: 6]

	img: make image! size
	fish: premultiply load %fish.png
	fish-size: fish/size

	frame-time: 0:0:0
	background: 255.255.255
	offset: center - (fish-size / 2) - 25x25

	loop 30 [
		pos: offset + random 50x50
		draw img [
			fill :background fill-all
			image :fish :pos
		]
		webp/encode-frame enc frame-time img
		frame-time: frame-time + 0.1
	]
	write %anim.webp webp/encode-frame enc frame-time none
]

case [
	quick? [
		--skip-- "fish animation (--quick)"
	]
	not exists? %fish.png [
		--skip-- "fish animation (no fish.png)"
	]
	error? try [import blend2d][
		--skip-- "fish animation (no Blend2D extension)"
	]
	true [
		--test-- "fish animation" [file? test-animation]
		webp/config [preset: 'default]
	]
]

summary
