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