#pragma once

#define ONTY_PRODUCT_NAME "OntyTask Silent"
#define ONTY_VERSION_NUMBER 1,0,0,0
#define ONTY_VERSION_TEXT "1.0.0"

#ifndef RC_INVOKED
inline constexpr wchar_t APP_VERSION[] = L"v" ONTY_VERSION_TEXT;
#endif
