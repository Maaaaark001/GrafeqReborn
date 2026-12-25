/* Stand-in for the BLAS that libflint links against.  Our code never
   touches FLINT matrices or FFTs, so nothing calls these; they exist so the
   loader is satisfied without shipping a 44 MB OpenBLAS.  If a future code
   path does reach them it fails loudly instead of computing nonsense. */
#include <stdio.h>
#include <stdlib.h>

static void refuse(const char *what) {
    fprintf(stderr, "GrafeqReborn: %s called but BLAS is not shipped\n", what);
    fflush(stderr);
    abort();
}

__declspec(dllexport) void cblas_dgemm(void) { refuse("cblas_dgemm"); }
__declspec(dllexport) void cblas_sgemm(void) { refuse("cblas_sgemm"); }