#pragma once
#include <quickjs.h>

namespace sbl {
void install_fetch_helpers(JSContext* ctx, JSValueConst bridge);
}
