// SPDX-License-Identifier: GPL-3.0-or-later
//
// Plays a movie from the pack (G15): opens it, keeps the frames coming, hands its sound to sound.cpp and decodes the picture that is
// due. There is one at a time. The game's side is in game.cpp, the rules of time are in movie.h. On the game's main thread, but poll().
#pragma once

#include "gxb/texture.h"
#include "sdk/thp/movie.h"

namespace gxb::thp {

enum class State {
    kNone,
    kOpening,  // its first bytes are being read
    kOpen,     // info() and memory() are known: begin() is next
    kPlaying,  // frames are read, and once enough are there, it goes
    kGone,     // it can't be played, or it is over, or was cut: stop() is next
};

struct Player {
    volatile State state;
    Movie movie;

    bool open(const char* path);  // false: another is open. One that isn't there is gone at once
    unsigned memory() const;      // bytes that begin() wants, on a 32-byte boundary
    void begin(unsigned char* memory);
    void step(unsigned long long now);  // in each step of the game, in every state
    // Doesn't wait for the drive, which may say nothing for seconds: until reads() is false, the memory isn't the caller's yet. The
    // next movie may be opened meanwhile.
    void stop();
    bool reads() const;

    const Info& info() const;     // from kOpen on
    // Follows the sound, looking `delay` seconds ahead: a picture that is drawn now is seen later. The frame to decode, or -1.
    int due(unsigned long long now, float delay);
    // Into the textures, once the graphics chip is done with them. A damaged one leaves some of the last picture.
    void decode(int frame);
    int picture() const { return picture_; }  // the frame that is in the textures; -1 before the first
    const GxbTexture* textures() const { return textures_; }  // brightness and the two colors

private:
    unsigned pixel_bytes() const;
    void set_textures(unsigned gpu);

    unsigned char *planes_, *work_;
    GxbTexture* textures_;
    int picture_, opening_;
    unsigned bad_;
};
extern Player player;

void poll();  // starts to read when there is room again. In each round of the audio thread too, so that it doesn't depend on the pictures

}  // namespace gxb::thp
