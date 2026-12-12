//   ____  __   __        ______        __
//  / __ \/ /__/ /__ ___ /_  __/__ ____/ /
// / /_/ / / _  / -_|_-<_ / / / -_) __/ _ \
// \____/_/\_,_/\__/___(@)_/  \__/\__/_// /
//  ~~~ oldes.huhuman at gmail.com ~~~ /_/
//
// Project: Rebol/WebP extension
// SPDX-License-Identifier: MIT
// =============================================================================
// Command implementations of the WebP codec.
//
// One function per command; the enum, the declarations, the dispatch table
// and the `_init` handler are all generated from webp.reb.
//

#include "gen-webp.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "stopwatch.h"

// Codec state, shared by all commands. Static: an embedded build links
// every extension into one binary.
static WebPConfig config;
static int        show_progress    = 0;
static int        verbose_level    = 1;
static int        blend_alpha      = 0;
static uint32_t   background_color = 0xffffffu;
static u32        webp_word        = 0;   // `webp`, arg1 of access/codec-failed errors
////////////////////////////////////////////////////////////////////////////////
#include "webp-output.inc"

#define ARG_Is_None(n)            (RXA_TYPE(frm,n) == RXT_NONE)
#define ARG_Is_Word(n)            (RXA_TYPE(frm,n) == RXT_WORD)
#define ARG_Is_WebPAnimEncoder(n) (FRM_IS_HANDLE(n, Handle_WebPAnimEncoder) && IS_USED_HOB(RXA_HANDLE_CONTEXT(frm, n)))
#define ARG_WebPAnimEncoder(n)    ((WebPAnimEncoderWrapper*)HOB_DATA(RXA_HANDLE_CONTEXT(frm, n)))->encoder

static const char *ERR_INVALID_ENCODER = "Expected an active handle of type: WebPAnimEncoder";
static const char *ERR_NO_HANDLE       = "Failed to make a WebPAnimEncoder handle";
static const char *ERR_NO_IMAGE        = "Failed to allocate the image";
static const char *ERR_NO_MEMORY       = "Not enough memory";
static const char *ERR_UNKNOWN_OPTION  = "Unknown config option";
static const char *ERR_INVALID_VALUE   = "Invalid value of a config option";
static const char *ERR_INVALID_PRESET  = "Unknown preset (see `config-presets`)";
static const char *ERR_INVALID_CONFIG  = "Invalid combination of config values";


// Raises access/codec-failed, which forms as: codec webp failed: "<msg>"
static int Return_Codec_Error(RXIFRM *frm, const char *msg) {
	RXIARG args[3];
	REBLEN len = (REBLEN)strlen(msg);
	REBSER *str = RL_MAKE_STRING(len, FALSE);

	memcpy(SERIES_DATA(str), msg, len);
	SERIES_TAIL(str) = len;

	CLEARS(&args);
	RXI_COUNT(args)   = 2;
	RXI_TYPE(args, 1) = RXT_WORD;
	args[1].int32a    = (i32)webp_word;
	RXI_TYPE(args, 2) = RXT_STRING;
	args[2].series    = str;
	args[2].index     = 0;

	if (!RL_MAKE_ERROR(&RXA_ARG(frm, 1), cb_cast("access"), cb_cast("codec-failed"), args))
		RETURN_ERROR(msg);
	RXA_TYPE(frm, 1) = RXT_ERROR;
	return RXR_ERROR_VALUE;
}

static int Return_Binary(RXIFRM *frm, const uint8_t *data, size_t size) {
	REBSER *ser = (REBSER *)RL_MAKE_STRING((REBLEN)size, FALSE);
	memcpy(SERIES_DATA(ser), data, size);
	SERIES_TAIL(ser) = (REBLEN)size;
	RXA_TYPE(frm, 1)   = RXT_BINARY;
	RXA_SERIES(frm, 1) = ser;
	RXA_INDEX(frm, 1)  = 0;
	return RXR_VALUE;
}

// Fills `pic` with the pixels of the image argument `n`.
//
// Rebol keeps an image as 32-bit pixels in B,G,R,A byte order, which read as
// a native uint32_t are libwebp's 0xAARRGGBB `argb` - so the pixels can be
// used in place. The caller's image must stay untouched, so they are copied
// when `copy` is set or the encoding is going to change them: alpha blending,
// and lossless encoding without `exact`, which clears the colour of the
// transparent pixels in place.
static int Import_Image(RXIFRM *frm, int n, WebPPicture *pic, REBOOL copy) {
	pic->use_argb = 1;
	pic->width    = RXA_IMAGE_WIDTH(frm, n);
	pic->height   = RXA_IMAGE_HEIGHT(frm, n);

	if (copy || blend_alpha || (config.lossless && !config.exact)) {
		if (!WebPPictureAlloc(pic)) return FALSE;
		memcpy(pic->argb, SERIES_DATA((REBSER *)RXA_IMAGE(frm, n)),
			(size_t)pic->width * pic->height * 4);
		if (blend_alpha) WebPBlendAlpha(pic, background_color);
	} else {
		pic->argb        = (uint32_t*)SERIES_DATA((REBSER *)RXA_IMAGE(frm, n));
		pic->argb_stride = pic->width;
	}
	return TRUE;
}


//== handle callbacks =========================================================

int WebPAnimEncoder_free(void* hndl) {
	REBHOB *hob = (REBHOB *)hndl;
	WebPAnimEncoderWrapper *wrapper;

	if (!hob) return 0;
	wrapper = (WebPAnimEncoderWrapper*)HOB_DATA(hob);
	if (wrapper && wrapper->encoder) {
		WebPAnimEncoderDelete(wrapper->encoder);
		wrapper->encoder = NULL;
	}
	UNMARK_HOB(hob);
	return 0;
}

int WebPAnimEncoder_mold(REBHOB *hob, REBSER *str) {
	int len;
	WebPAnimEncoderWrapper *wrapper;

	if (!str || !hob || !(wrapper = (WebPAnimEncoderWrapper*)HOB_DATA(hob))) return 0;
	SERIES_TAIL(str) = 0;
	APPEND_STRING(str, "0#%lx", (unsigned long)(uintptr_t)wrapper->encoder);
	return len;
}


//== commands =================================================================

COMMAND cmd_webp_encode(RXIFRM *frm, void *ctx) {
	WebPPicture picture;
	WebPAuxStats stats;
	WebPMemoryWriter memory_writer;
	Stopwatch stop_watch;
	const char *error = NULL;
	int result;

	WebPMemoryWriterInit(&memory_writer);
	if (!WebPPictureInit(&picture)) return Return_Codec_Error(frm, "WebPPictureInit failed");

	if (!Import_Image(frm, 1, &picture, FALSE)) {
		error = ERR_NO_MEMORY;
		goto finish;
	}

	picture.progress_hook = (show_progress && verbose_level > 0) ? ProgressReport : NULL;
	picture.writer        = WebPMemoryWrite;
	picture.custom_ptr    = (void*)&memory_writer;
	if (verbose_level > 0) picture.stats = &stats;

	if (verbose_level > 2) StopwatchReset(&stop_watch);

	if (!WebPEncode(&config, &picture)) {
		error = (picture.error_code > 0 && picture.error_code < VP8_ENC_ERROR_LAST)
			? kErrorEncMessages[picture.error_code] : "unknown";
		goto finish;
	}

	if (verbose_level > 2) {
		const double encode_time = StopwatchReadAndReset(&stop_watch);
		fprintf(stderr, " [WebP] Time to encode picture: %.3fs\n", encode_time);
	}
	if (verbose_level > 0) {
		if (config.lossless) PrintExtraInfoLossless(&picture);
		else                 PrintExtraInfoLossy(&picture);
	}
	if (verbose_level > 1 && picture.extra_info_type > 0) {
		PrintMapInfo(&picture);
	}

finish:
	// The pixels are released only if they were copied (or converted to
	// YUV for a lossy output) - the caller's image is never freed here.
	WebPPictureFree(&picture);
	if (error) {
		WebPMemoryWriterClear(&memory_writer);
		return Return_Codec_Error(frm, error);
	}
	result = Return_Binary(frm, memory_writer.mem, memory_writer.size);
	WebPMemoryWriterClear(&memory_writer);
	return result;
}

COMMAND cmd_webp_decode(RXIFRM *frm, void *ctx) {
	VP8StatusCode status;
	WebPDecoderConfig dec;
	Stopwatch stop_watch;
	REBSER *ser   = RXA_SERIES(frm, 1);
	REBCNT  index = RXA_INDEX(frm, 1);
	REBCNT  tail  = SERIES_TAIL(ser);
	const uint8_t *data = SERIES_DATA(ser) + index;
	size_t  size  = index < tail ? tail - index : 0;
	REBSER *img;

	if (!WebPInitDecoderConfig(&dec)) return Return_Codec_Error(frm, "WebPInitDecoderConfig failed");

	status = WebPGetFeatures(data, size, &dec.input);
	if (status != VP8_STATUS_OK) goto error;

	// Allocate the Rebol image of the reported size and decode into it.
	img = (REBSER *)RL_MAKE_IMAGE(dec.input.width, dec.input.height);
	if (!img) return Return_Codec_Error(frm, ERR_NO_IMAGE);

	dec.output.colorspace         = MODE_BGRA;
	dec.output.u.RGBA.rgba        = (uint8_t*)SERIES_DATA(img);
	dec.output.u.RGBA.stride      = dec.input.width * 4;
	dec.output.u.RGBA.size        = (size_t)dec.input.width * dec.input.height * 4;
	dec.output.is_external_memory = 1;

	if (verbose_level > 2) StopwatchReset(&stop_watch);

	status = WebPDecode(data, size, &dec);
	if (status != VP8_STATUS_OK) goto error;

	if (verbose_level > 2) {
		const double decode_time = StopwatchReadAndReset(&stop_watch);
		fprintf(stderr, " [WebP] Time to decode picture: %.3fs\n", decode_time);
	}

	RXA_TYPE(frm, 1)         = RXT_IMAGE;
	RXA_IMAGE(frm, 1)        = img;
	RXA_IMAGE_WIDTH(frm, 1)  = dec.input.width;
	RXA_IMAGE_HEIGHT(frm, 1) = dec.input.height;
	RXA_IMAGE_INDEX(frm, 1)  = 0;
	return RXR_VALUE;

error:
	return Return_Codec_Error(frm,
		(status > 0 && status < VP8_DEC_ERROR_LAST) ? kErrorDecMessages[status] : "unknown");
}

static REBOOL Fetch_Word(REBSER *cmds, REBCNT index, u32* words, REBCNT *cmd) {
	RXIARG arg;
	REBCNT type = RL_GET_VALUE(cmds, index, &arg);
	return ((RXT_WORD == type || RXT_SET_WORD == type) && (cmd[0] = RL_FIND_WORD(words, arg.int32a)));
}

// Returns libwebp's WebPPreset for a word of `config-presets`, or -1.
static int Find_Preset(u32 word) {
	REBCNT n = RL_FIND_WORD(Webp_preset_words, word);
	return n ? (int)(n - 1) : -1;
}

// The options are applied to copies of the codec state, which replace it
// only when all of them were accepted and the result is a valid
// configuration - a refused call leaves the codec as it was.
COMMAND cmd_webp_config(RXIFRM *frm, void *ctx) {
	WebPConfig cfg      = config;
	int        progress = show_progress;
	int        verbose  = verbose_level;
	int        blend    = blend_alpha;
	uint32_t   bkgnd    = background_color;
	int        preset;

	if (ARG_Is_Word(1)) {
		preset = Find_Preset(RXA_WORD(frm, 1));
		if (preset < 0) RETURN_BAD_ARGS(ERR_INVALID_PRESET);
		if (!WebPConfigPreset(&cfg, (WebPPreset)preset, 75)) RETURN_BAD_ARGS(ERR_INVALID_CONFIG);
	}
	else {
		REBSER *args  = RXA_SERIES(frm, 1);
		REBCNT  index = RXA_INDEX(frm, 1);
		REBCNT  tail  = SERIES_TAIL(args);
		REBCNT  type, option, word;
		RXIARG  arg;
		double  dec;

		while (index < tail) {
			if (!Fetch_Word(args, index++, Webp_arg_words, &option))
				RETURN_BAD_ARGS(ERR_UNKNOWN_OPTION);
			type = RL_GET_VALUE_RESOLVED(args, index++, &arg);

			switch (option) {
			case W_WEBP_ARG_PRESET:
				if (type != RXT_WORD && type != RXT_LIT_WORD) goto invalid;
				preset = Find_Preset(arg.int32a);
				if (preset < 0) RETURN_BAD_ARGS(ERR_INVALID_PRESET);
				if (!WebPConfigPreset(&cfg, (WebPPreset)preset, 75)) goto invalid;
				break;

			case W_WEBP_ARG_QUALITY:
				if      (type == RXT_DECIMAL) dec = arg.dec64;
				else if (type == RXT_PERCENT) dec = arg.dec64 * 100.0;
				else if (type == RXT_INTEGER) dec = (double)arg.int64;
				else goto invalid;
				cfg.quality = (float)MIN(MAX(0.0, dec), 100.0);
				break;

			case W_WEBP_ARG_LOSSLESS:
				if (type == RXT_LOGIC)
					cfg.lossless = arg.int32a;
				else if (type == RXT_INTEGER)
					WebPConfigLosslessPreset(&cfg, (int)MIN(MAX(0, arg.int64), 9));
				else goto invalid;
				break;

			case W_WEBP_ARG_METHOD:
				if (type != RXT_INTEGER) goto invalid;
				cfg.method = (int)MIN(MAX(0, arg.int64), 6);
				break;

			case W_WEBP_ARG_HINT:
				if (type != RXT_WORD && type != RXT_LIT_WORD) goto invalid;
				word = RL_FIND_WORD(Webp_hint_words, arg.int32a);
				if (!word) goto invalid;
				cfg.image_hint = (WebPImageHint)(word - 1);
				break;

			case W_WEBP_ARG_SIZE:
				if (type != RXT_INTEGER) goto invalid;
				cfg.target_size = (int)MIN(MAX(0, arg.int64), MAX_I32);
				break;

			case W_WEBP_ARG_PSNR:
				if      (type == RXT_DECIMAL) dec = arg.dec64;
				else if (type == RXT_INTEGER) dec = (double)arg.int64;
				else goto invalid;
				cfg.target_PSNR = (float)dec;
				break;

			case W_WEBP_ARG_SEGMENTS:
				if (type != RXT_INTEGER) goto invalid;
				cfg.segments = (int)MIN(MAX(1, arg.int64), 4);
				break;

			case W_WEBP_ARG_SNS_STRENGTH:
				if (type != RXT_INTEGER) goto invalid;
				cfg.sns_strength = (int)MIN(MAX(0, arg.int64), 100);
				break;

			case W_WEBP_ARG_FILTER_STRENGTH:
				if (type != RXT_INTEGER) goto invalid;
				cfg.filter_strength = (int)MIN(MAX(0, arg.int64), 100);
				break;

			case W_WEBP_ARG_FILTER_SHARPNESS:
				if (type != RXT_INTEGER) goto invalid;
				cfg.filter_sharpness = (int)MIN(MAX(0, arg.int64), 7);
				break;

			case W_WEBP_ARG_STRONG:
				if (type != RXT_LOGIC) goto invalid;
				cfg.filter_type = arg.int32a;
				break;

			case W_WEBP_ARG_AUTOFILTER:
				if (type != RXT_LOGIC) goto invalid;
				cfg.autofilter = arg.int32a;
				break;

			case W_WEBP_ARG_ALPHA_COMPRESSION:
				if (type != RXT_LOGIC) goto invalid;
				cfg.alpha_compression = arg.int32a;
				break;

			case W_WEBP_ARG_ALPHA_FILTERING:
				if (type != RXT_INTEGER) goto invalid;
				cfg.alpha_filtering = (int)MIN(MAX(0, arg.int64), 2);
				break;

			case W_WEBP_ARG_ALPHA_QUALITY:
				if      (type == RXT_INTEGER) dec = (double)arg.int64;
				else if (type == RXT_DECIMAL) dec = arg.dec64;
				else if (type == RXT_PERCENT) dec = arg.dec64 * 100.0;
				else goto invalid;
				cfg.alpha_quality = (int)MIN(MAX(0.0, dec), 100.0);
				break;

			case W_WEBP_ARG_PASS:
				if (type != RXT_INTEGER) goto invalid;
				cfg.pass = (int)MIN(MAX(1, arg.int64), 10);
				break;

			case W_WEBP_ARG_PREPROCESSING:
				if (type != RXT_INTEGER) goto invalid;
				cfg.preprocessing = (int)MIN(MAX(0, arg.int64), 2);
				break;

			case W_WEBP_ARG_PARTITIONS:
				if (type != RXT_INTEGER) goto invalid;
				cfg.partitions = (int)MIN(MAX(0, arg.int64), 3);
				break;

			case W_WEBP_ARG_PARTITION_LIMIT:
				if (type != RXT_INTEGER) goto invalid;
				cfg.partition_limit = (int)MIN(MAX(0, arg.int64), 100);
				break;

			case W_WEBP_ARG_EMULATE_JPEG_SIZE:
				if (type != RXT_LOGIC) goto invalid;
				cfg.emulate_jpeg_size = arg.int32a;
				break;

			case W_WEBP_ARG_MULTI_THREADED:
				if (type != RXT_LOGIC) goto invalid;
				cfg.thread_level = arg.int32a;
				break;

			case W_WEBP_ARG_LOW_MEMORY:
				if (type != RXT_LOGIC) goto invalid;
				cfg.low_memory = arg.int32a;
				break;

			case W_WEBP_ARG_NEAR_LOSSLESS:
				if (type != RXT_INTEGER) goto invalid;
				cfg.near_lossless = (int)MIN(MAX(0, arg.int64), 100);
				break;

			case W_WEBP_ARG_EXACT:
				if (type != RXT_LOGIC) goto invalid;
				cfg.exact = arg.int32a;
				break;

			case W_WEBP_ARG_SHARP_YUV:
				if (type != RXT_LOGIC) goto invalid;
				cfg.use_sharp_yuv = arg.int32a;
				break;

			case W_WEBP_ARG_QMIN:
				if (type != RXT_INTEGER) goto invalid;
				cfg.qmin = (int)MIN(MAX(0, arg.int64), 100);
				break;

			case W_WEBP_ARG_QMAX:
				if (type != RXT_INTEGER) goto invalid;
				cfg.qmax = (int)MIN(MAX(0, arg.int64), 100);
				break;

			case W_WEBP_ARG_BACKGROUND:
				if      (type == RXT_NONE)  blend = 0;
				else if (type == RXT_LOGIC) blend = arg.int32a;
				else if (type == RXT_TUPLE) {
					blend = 1;
					bkgnd = (uint32_t)arg.tuple_bytes[0] << 16
					      | (uint32_t)arg.tuple_bytes[1] << 8
					      | (uint32_t)arg.tuple_bytes[2];
				}
				else goto invalid;
				break;

			case W_WEBP_ARG_PROGRESS:
				if (type != RXT_LOGIC) goto invalid;
				progress = arg.int32a;
				break;

			case W_WEBP_ARG_VERBOSE:
				if      (type == RXT_INTEGER) verbose = (int)MIN(MAX(0, arg.int64), 3);
				else if (type == RXT_LOGIC)   verbose = arg.int32a;
				else goto invalid;
				break;
			}
			continue;
		invalid:
			RETURN_BAD_ARGS(ERR_INVALID_VALUE);
		}
	}

	if (!WebPValidateConfig(&cfg)) RETURN_BAD_ARGS(ERR_INVALID_CONFIG);

	// Report the options which lossless encoding ignores.
	if (cfg.lossless == 1 && verbose > 0) {
		if (cfg.target_size > 0 || cfg.target_PSNR > 0) {
			fprintf(stderr, " [WebP] Encoding for specified size or PSNR is not supported"
							" for lossless encoding. Ignoring such option(s)!\n");
		}
		if (cfg.partition_limit > 0) {
			fprintf(stderr, " [WebP] Partition limit option is not required for lossless"
							" encoding. Ignoring this option!\n");
		}
	}

	config           = cfg;
	show_progress    = progress;
	verbose_level    = verbose;
	blend_alpha      = blend;
	background_color = bkgnd;
	return RXR_TRUE;
}

// Reads the /options block of ANIM-ENCODER into `opts`.
// Returns NULL, or the message of a refused option.
static const char* Read_Anim_Options(REBSER *args, REBCNT index, WebPAnimEncoderOptions *opts) {
	REBCNT tail = SERIES_TAIL(args);
	REBCNT type, option;
	RXIARG arg;

	while (index < tail) {
		if (!Fetch_Word(args, index++, Webp_anim_words, &option)) return ERR_UNKNOWN_OPTION;
		type = RL_GET_VALUE_RESOLVED(args, index++, &arg);

		switch (option) {
		case W_WEBP_ANIM_ALLOW_MIXED:
			if (type != RXT_LOGIC) return ERR_INVALID_VALUE;
			opts->allow_mixed = arg.int32a;
			break;
		case W_WEBP_ANIM_MINIMIZE_SIZE:
			if (type != RXT_LOGIC) return ERR_INVALID_VALUE;
			opts->minimize_size = arg.int32a;
			break;
		case W_WEBP_ANIM_KMIN:
			if (type != RXT_INTEGER) return ERR_INVALID_VALUE;
			opts->kmin = (int)MIN(MAX(0, arg.int64), MAX_I32);
			break;
		case W_WEBP_ANIM_KMAX:
			if (type != RXT_INTEGER) return ERR_INVALID_VALUE;
			opts->kmax = (int)MIN(MAX(0, arg.int64), MAX_I32);
			break;
		case W_WEBP_ANIM_LOOP_COUNT:
			// Stored in 16 bits of the ANIM chunk.
			if (type != RXT_INTEGER) return ERR_INVALID_VALUE;
			opts->anim_params.loop_count = (int)MIN(MAX(0, arg.int64), 65535);
			break;
		case W_WEBP_ANIM_BACKGROUND:
			// 0xAARRGGBB like the `argb` pixels (and like libwebp's own
			// gif2webp makes it - the bit layout in the comment of mux.h
			// does not match the B,G,R,A bytes the container spec defines).
			// A tuple without alpha is opaque.
			if (type != RXT_TUPLE) return ERR_INVALID_VALUE;
			opts->anim_params.bgcolor =
				  (uint32_t)(arg.tuple_len > 3 ? arg.tuple_bytes[3] : 255) << 24
				| (uint32_t)arg.tuple_bytes[0] << 16
				| (uint32_t)arg.tuple_bytes[1] << 8
				| (uint32_t)arg.tuple_bytes[2];
			break;
		}
	}
	return NULL;
}

COMMAND cmd_webp_anim_encoder(RXIFRM *frm, void *ctx) {
	REBHOB *hob;
	WebPAnimEncoderOptions enc_options;
	WebPAnimEncoder* enc;
	int width  = (int)RXA_PAIR(frm, 1).x;
	int height = (int)RXA_PAIR(frm, 1).y;

	if (!WebPAnimEncoderOptionsInit(&enc_options))
		return Return_Codec_Error(frm, "WebPAnimEncoderOptionsInit failed");

	if (RXA_REF(frm, 2)) {
		const char *error = Read_Anim_Options(RXA_SERIES(frm, 3), RXA_INDEX(frm, 3), &enc_options);
		if (error) RETURN_BAD_ARGS(error);
	}

	enc = WebPAnimEncoderNew(width, height, &enc_options);
	if (!enc) return Return_Codec_Error(frm, "WebPAnimEncoderNew failed (invalid size?)");

	hob = RL_MAKE_HANDLE_CONTEXT(Handle_WebPAnimEncoder);
	if (hob == NULL) {
		WebPAnimEncoderDelete(enc);
		RETURN_ERROR(ERR_NO_HANDLE);
	}
	((WebPAnimEncoderWrapper*)HOB_DATA(hob))->encoder = enc;

	RETURN_HANDLE(hob);
}

COMMAND cmd_webp_encode_frame(RXIFRM *frm, void *ctx) {
	WebPAnimEncoder* enc;
	WebPPicture frame;
	int time;

	if (!ARG_Is_WebPAnimEncoder(1)) RETURN_ERROR(ERR_INVALID_ENCODER);
	enc = ARG_WebPAnimEncoder(1);
	if (!enc) RETURN_ERROR(ERR_INVALID_ENCODER);

	time = (int)(RXA_TIME(frm, 2) / 1000000L); // nanoseconds to milliseconds

	if (ARG_Is_None(3)) {
		WebPData webp_data;
		int result;

		// The final timestamp gives the duration of the last frame.
		if (!WebPAnimEncoderAdd(enc, NULL, time, &config))
			return Return_Codec_Error(frm, WebPAnimEncoderGetError(enc));

		WebPDataInit(&webp_data);
		if (!WebPAnimEncoderAssemble(enc, &webp_data))
			return Return_Codec_Error(frm, WebPAnimEncoderGetError(enc));

		result = Return_Binary(frm, webp_data.bytes, webp_data.size);
		WebPDataClear(&webp_data);
		return result;
	}

	if (!WebPPictureInit(&frame)) return Return_Codec_Error(frm, "WebPPictureInit failed");
	// The encoder keeps its own copy of the frame, but may also change the
	// one it is given - so it always gets a copy.
	if (!Import_Image(frm, 3, &frame, TRUE)) return Return_Codec_Error(frm, ERR_NO_MEMORY);

	if (!WebPAnimEncoderAdd(enc, &frame, time, &config)) {
		WebPPictureFree(&frame);
		return Return_Codec_Error(frm, WebPAnimEncoderGetError(enc));
	}
	WebPPictureFree(&frame);
	return RXR_TRUE;
}


//== init =====================================================================

// Called from Webp_Init. Returns TRUE/FALSE.
int Webp_Init_Commands(void) {
	webp_word = RL_MAP_WORD(b_cast("webp"));
	return WebPConfigPreset(&config, WEBP_PRESET_DEFAULT, 75);
}
