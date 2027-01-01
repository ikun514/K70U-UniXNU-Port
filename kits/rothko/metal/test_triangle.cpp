// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "RothkoTriangle.hpp"
#include <cassert>
#include <cmath>
int main() {
    using rothko::triangle::verify;
    uint8_t img[128*128*4]{};
    for (int i = 3; i < 128*128*4; i += 4) img[i] = 255;
    assert(!verify(img));
    for (int y = 0; y < 128; ++y) {
        for (int x = 0; x < 128; ++x) {
            auto *p = img + (y*128+x)*4;
            double blue = (112. - (y+.5))/96.;
            double green = (x+.5-16.)/96. - blue/2.;
            double red = 1.-blue-green;
            if (red < 0 || green < 0 || blue < 0) continue;
            p[0] = std::lround(blue*255);
            p[1] = std::lround(green*255);
            p[2] = std::lround(red*255);
        }
    }
    assert(verify(img));
    std::swap(img[(32*128+64)*4],img[(32*128+64)*4+2]);
    assert(!verify(img));
    img[0] = 1;
    assert(!verify(img));
}
