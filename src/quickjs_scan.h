#pragma once
#include <quickjs.h>

// Private entry in the pinned engine. Use a fresh, bounded context with
// a recording loader. The input must have a terminator after its last byte.
extern "C" int SBL_ScanModule(JSContext* ctx, const char* input, size_t length);
