//   ____  __   __        ______        __
//  / __ \/ /__/ /__ ___ /_  __/__ ____/ /
// / /_/ / / _  / -_|_-<_ / / / -_) __/ _ \
// \____/_/\_,_/\__/___(@)_/  \__/\__/_// /
//  ~~~ oldes.huhuman at gmail.com ~~~ /_/
//
// Project: Rebol/WebP extension
// SPDX-License-Identifier: MIT
// =============================================================================
// Entry points of the WebP codec extension.
//
//   REB_EXT defined ... standalone webp-x64.rebx
//   REB_EXT absent .... compiled into the host
//
// One-time setup lives in Webp_Init(), called from the generated `_init`
// command when the module body evaluates - not from the entry points, so
// that `Options: [delay]` can postpone it until the module is imported.
//
// The entry points themselves (RX_Init, RX_Quit, RX_Abi, RX_Call of the
// library build, OS_Init_Ext_Webp of the embedded one) are generated into
// gen-webp.c.
//

#include "gen-webp.h"

#ifdef USE_TRACES
#include "sharpyuv/sharpyuv.h"
#endif

// Symbol of the registered WebPAnimEncoder handle type. Declared in the
// generated header (from the spec's `c-header:`), defined here.
REBCNT Handle_WebPAnimEncoder = 0;


// Returns plain TRUE/FALSE, NOT an RXR_* code: RXR_FALSE is 3, which is
// truthy in C. The generated handler raises an error on FALSE, so the
// import fails.
int Webp_Init(void) {
	REBHSP spec;

#ifdef USE_TRACES
	{
		const int version = WebPGetEncoderVersion();
		const int sharpyuv_version = SharpYuvGetVersion();
		debug_print("libwebp: %d.%d.%d ",
			(version >> 16) & 0xff, (version >> 8) & 0xff, version & 0xff);
		debug_print("libsharpyuv: %d.%d.%d\n",
			(sharpyuv_version >> 24) & 0xff, (sharpyuv_version >> 16) & 0xffff,
			sharpyuv_version & 0xff);
	}
#endif

	CLEARS(&spec);
	spec.size  = sizeof(WebPAnimEncoderWrapper);
	// WebPAnimEncoder_free takes the HOB, not the raw data pointer.
	spec.flags = HANDLE_REQUIRES_HOB_ON_FREE;
	spec.free  = WebPAnimEncoder_free;
	spec.mold  = WebPAnimEncoder_mold;
	// No path accessors: the encoder has no fields to read or set.
	Handle_WebPAnimEncoder = RL_REGISTER_HANDLE_SPEC(cb_cast("WebPAnimEncoder"), &spec, sizeof(spec));
	if (!IS_HANDLE_REGISTERED(Handle_WebPAnimEncoder)) return FALSE;

	return Webp_Init_Commands();
}
