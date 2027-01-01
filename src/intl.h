#pragma once
#include <quickjs.h>

namespace sbl {
void install_intl_helpers(JSContext* ctx, JSValueConst bridge);
}
