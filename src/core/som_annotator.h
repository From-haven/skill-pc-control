#pragma once

#include "platform/interfaces.h"
#include <vector>

namespace pc::som {

struct Box {
    int id = 0;
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
};

// Draw Set-of-Mark bounding boxes and numeric chips directly onto an in-memory RGB RawImage.
void annotateInPlace(RawImage& img,
                     const std::vector<Box>& boxes,
                     double scale_x = 1.0,
                     double scale_y = 1.0);

} // namespace pc::som
