#pragma once

#include "gq.hpp"

#include <string>
#include <vector>

namespace gq {

/* Non-rigorous GPU preview backend (Direct3D 11 compute).
   The result is a per-pixel preview mask (0=false, 1=true, 2=uncertain)
   computed in float32 on the GPU.  It is intended to give the GUI or CLI an
   immediate, sharp preview while the rigorous Arb renderer refines the image;
   it must never be used as the authoritative result or for export. */
struct GpuPreviewOptions {
    double xmin = -10.0, xmax = 10.0, ymin = -10.0, ymax = 10.0;
    int width = 640, height = 640;
};

struct GpuPreviewResult {
    std::vector<unsigned char> state; // 0 false, 1 true, 2 uncertain
    int width = 0, height = 0;
    int pixels_true = 0, pixels_uncertain = 0;
    double compile_ms = 0.0;
    double total_ms = 0.0;
    std::string device;
    std::string error;
    std::string hlsl; // debug: generated shader source
};

/* Returns true on success.  On failure result.error explains why (no GPU,
   unsupported expression node, shader compile error, ...). */
bool gpuPreview(const Relation &rel, const GpuPreviewOptions &opts,
                GpuPreviewResult &out);

/* Tests D3D11 device creation and returns the adapter/feature level text. */
bool gpuPreviewAvailable(std::string *info);

} // namespace gq
