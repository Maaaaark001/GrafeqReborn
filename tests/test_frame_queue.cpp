// A preview and its final frame can arrive between two message-loop pumps.
// queueFrame coalesces them into one notification.  A final frame carries only
// counts and a stop reason, so replacing a pending progress frame with it used
// to drop the last image and leave the canvas and status bar a pass behind.
#include "app_model.h"

#include <cstdio>

namespace {

Layer image(int w, int h, unsigned char value) {
    Layer layer;
    layer.width = w;
    layer.height = h;
    layer.rgba.assign(std::size_t(w) * std::size_t(h) * 4, value);
    return layer;
}

RenderOutput progress(std::size_t slot, unsigned char value) {
    RenderOutput out;
    out.layerIndex = int(slot);
    out.layers.push_back(image(3, 2, value));
    out.truePixels = 1;
    out.uncertainPixels = 5;
    return out;
}

RenderOutput finalMarker() {
    RenderOutput out;
    out.final = true;
    out.complete = true;
    out.truePixels = 6;
    out.uncertainPixels = 0;
    out.stopReason = 0;
    return out;
}

} // namespace

int main() {
    int failures = 0;
    auto pass = [&](bool ok, const char *what) {
        if (!ok) {
            std::fprintf(stderr, "FAIL: %s\n", what);
            ++failures;
        }
    };

    {
        RenderOutput older = progress(0, 0x33);
        RenderOutput newer = finalMarker();
        coalesceRenderFrames(older, newer);
        pass(newer.layers.size() == 1, "final frame keeps the pending image");
        pass(newer.layers.size() == 1 && newer.layers[0].rgba[0] == 0x33,
             "kept image is the pending progress image");
        pass(newer.final && newer.complete, "final marker fields are kept");
        pass(newer.truePixels == 6 && newer.uncertainPixels == 0,
             "final counts are authoritative");
    }
    {
        RenderOutput older = progress(0, 0x44);
        RenderOutput newer = progress(0, 0x55);
        coalesceRenderFrames(older, newer);
        pass(newer.layers.size() == 1 && newer.layers[0].rgba[0] == 0x55,
             "a newer image replaces an older pending image");
    }
    {
        RenderOutput older = progress(0, 0x66);
        RenderOutput newer = finalMarker();
        newer.layers.push_back(image(3, 2, 0x77));
        coalesceRenderFrames(older, newer);
        pass(newer.layers.size() == 1 && newer.layers[0].rgba[0] == 0x77,
             "a final frame with its own image is not overwritten");
    }
    {
        RenderOutput older;
        RenderOutput newer = finalMarker();
        coalesceRenderFrames(older, newer);
        pass(newer.layers.empty(), "an image-less final frame stays image-less");
    }

    if (failures) {
        std::fprintf(stderr, "%d frame coalescing check(s) failed\n", failures);
        return 1;
    }
    std::printf("ok  coalesced final frames keep the last image\n");
    return 0;
}
