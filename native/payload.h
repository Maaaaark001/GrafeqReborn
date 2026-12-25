#pragma once

#include <string>

// The single-file build embeds its runtime DLLs in the executable as the
// IDR_PAYLOAD resource.  prepare() unpacks them into a per-user cache and puts
// that directory on the DLL search path, which is where the delay-loaded
// libflint-24.dll is looked up.
namespace payload {

// Returns the directory holding the DLLs, or an empty string when the
// executable carries no payload (the ordinary side-by-side layout).
std::wstring prepare();

} // namespace payload

// C entry point so plain-C test programs can unpack the embedded runtime
// before the first delay-loaded call.  Returns 1 when a payload was unpacked,
// 0 for the side-by-side layout.
#ifdef __cplusplus
extern "C" {
#endif
int gq_payload_prepare(void);
#ifdef __cplusplus
}
#endif