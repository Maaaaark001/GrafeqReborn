#pragma once

struct BuiltinExample {
    const char *name;
    const char *relation;
    double xmin, xmax, ymin, ymax;
};

static const BuiltinExample kBuiltinExamples[] = {
    {"Sine wave", "y = sin(x)", -10.0, 10.0, -8.0, 8.0},
    {"Unit circle", "x^2 + y^2 = 25", -6.5, 6.5, -5.2, 5.2},
    {"Disk inequality", "x^2 + y^2 < 16", -5.0, 5.0, -4.0, 4.0},
    {"Lattice of sines", "sin(x) = cos(y)", -6.0, 6.0, -4.8, 4.8},
    {"Diamond", "|x| + |y| = 1", -2.0, 2.0, -1.6, 1.6},
    {"Hyperbola", "x^2 - y^2 = 4", -8.0, 8.0, -6.4, 6.4},
    {"Tangent and poles", "y = tan(x)", -6.283185307, 6.283185307, -5.0, 5.0},
    {"Ripple", "sin(x) * sin(y) = 0.5", -8.0, 8.0, -6.4, 6.4},
    {"Folium of Descartes", "x^3 + y^3 - 3*x*y = 0", -3.0, 3.0, -2.4, 2.4},
    {"Heart curve", "(x^2 + y^2 - 1)^3 - x^2*y^3 = 0", -2.0, 2.0, -1.6, 1.6},
    {"Polar rose", "r = 2*sin(3*theta)", -4.0, 4.0, -3.2, 3.2},
    {"Polar sector", "r = 2*sin(3*theta)", -4.0, 4.0, -3.2, 3.2},
    {"Piecewise V", "y = if(x < 0, -x, x)", -5.0, 5.0, -4.0, 4.0},
    {"Absolute sine", "y = abs(sin(x))", -10.0, 10.0, -8.0, 8.0},
    {"Floor steps", "y = floor(x)", -5.0, 5.0, -4.0, 4.0},
    {"Half annulus", "0 < x^2 + y^2 < 9 && x > 0", -4.0, 4.0, -3.2, 3.2},
    {"Rapid oscillation", "y = sin(10/x)", -4.0, 4.0, -3.2, 3.2},
    {"Reciprocal", "y = 1/x", -5.0, 5.0, -4.0, 4.0},
    {"Upper semicircle", "x^2 + y^2 = 25 && y > 0", -6.5, 6.5, -5.2, 5.2},
};
