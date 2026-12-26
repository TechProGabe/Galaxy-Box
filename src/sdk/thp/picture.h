// SPDX-License-Identifier: GPL-3.0-or-later
//
// One picture of a THP movie (G15): a baseline JPEG with two differences, see picture.cpp. No console, no game and no memory of its
// own in here, so tests/thp checks it on any computer with every kind of damage.
#pragma once

namespace gxb::thp {

// Brightness at full size, the two colors at half size each way. Rows follow each other `pitch` bytes apart, which is what the
// graphics chip reads.
struct Planes {
    unsigned char *y, *u, *v;
    int y_pitch, c_pitch;
};

constexpr unsigned kPictureWork = 12 * 1024;  // bytes that decode_picture() needs meanwhile, 16-byte aligned

// `width` and `height`: what the movie's header says, multiples of 16. Null, or what is wrong with it; then some of the picture may
// have been written, but never anything outside it, and nothing after file + size was read.
const char* decode_picture(const unsigned char* file, unsigned size, int width, int height, const Planes& to, void* work);

}  // namespace gxb::thp
