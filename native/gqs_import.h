#pragma once

#include <string>
#include <vector>

struct GqsRelation {
    std::string name;
    std::string expression;
    bool active = true;
    bool hasColor = false;
    unsigned char red = 229;
    unsigned char green = 72;
    unsigned char blue = 77;
};

struct GqsView {
    bool present = false;
    bool blendColors = false;
    double xmin = -10.0;
    double xmax = 10.0;
    double ymin = -8.0;
    double ymax = 8.0;
    bool hasBackground = false;
    unsigned char backgroundRed = 255;
    unsigned char backgroundGreen = 255;
    unsigned char backgroundBlue = 255;
};

std::vector<GqsRelation> importGqsFile(const std::string &path,
                                       std::string *error = nullptr,
                                       GqsView *view = nullptr);
