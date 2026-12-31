// What the alpha kit's kernel (XDK 3521) exports and the release's doesn't, or has with other arguments, numbered from
// alpha_kernel.hpp's kAlphaExports up so that they are none of the release's. After kernel_exports.inc.
// {ordinal, name, stdcall argument bytes, data export, fastcall}
{1122, "KeQueryPerformanceCounter (alpha)", 4, false, false},
{1180, "NtBuildNumber (alpha)", 0, true, false},
{1197, "NtGetTickCount (alpha)", 0, false, false},
{1327, "ordinal 327 (alpha)", 0, false, false},
