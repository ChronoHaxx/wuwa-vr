#pragma once
// Test pictures that carry a number from 0 to 255: each quarter shows one of four colours, a digit.
#include <vector>
constexpr unsigned char test_colours[4][3]{{200,40,40},{40,190,60},{50,60,210},{180,180,180}};
inline std::vector<unsigned char> numbered_pixels(int number,int side) {  // BGRA
    std::vector<unsigned char> eye(size_t(side)*side*4,255);
    for (int y=0;y<side;++y) for (int x=0;x<side;++x) {
        const auto& c=test_colours[(number>>(2*((y>=side/2)*2+(x>=side/2))))&3]; auto* q=&eye[(size_t(y)*side+x)*4]; q[0]=c[2]; q[1]=c[1]; q[2]=c[0];
    }
    return eye;
}
