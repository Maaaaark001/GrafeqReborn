#pragma once

#include "app_model.h"

namespace gu {

// Polar view scope helpers.  Angles are degrees, 0 along +x, counter-clockwise.
// The scope is clipped to the view rectangle as well, so a scope larger than
// the visible area simply fills it.
double polarAutoR(const GraphDoc &doc);
double polarRMax(const GraphDoc &doc);
double polarRMin(const GraphDoc &doc, double rmax);

// Normalized start angle and positive span in degrees.  A span >= 360 means
// the full circle; the return value is false in that case.
bool polarThetaScope(const GraphDoc &doc, double &start, double &span);
bool polarAngleAllowed(const GraphDoc &doc, double deg);
bool polarPointAllowed(const GraphDoc &doc, double wx, double wy);

// Zoom the polar scope about the pole: both radii scale by `factor`, so a
// scope that starts at the origin keeps rmin = 0 (no artificial hole opens
// in the middle).  A partial theta wedge scales about its mid angle.  The
// radial part never degenerates; factor <= 0, NaN or an overflow leaves the
// document unchanged and returns false.  factor < 1 zooms in.
bool zoomPolarScope(GraphDoc &doc, double factor);

// Translate the polar view by a fraction of its width and height.  Positive
// dx moves the picture right and positive dy moves it down.  Panning changes
// only the view; the configured r/theta scope is deliberately untouched.
bool panPolarView(GraphDoc &doc, double dxFraction, double dyFraction);

} // namespace gu
