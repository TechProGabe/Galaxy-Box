// SPDX-License-Identifier: GPL-3.0-or-later
//
// A THP movie while it plays (G15): what its file says, which of its frames are in memory, its sound, and which picture is due. No
// console and no game in here: player.cpp has the drive, the graphics chip and the game's side, sound.cpp the voices. docs/audio.md, "The
// sound of a movie", has the reasons.
//
// The file is big-endian and may be damaged or cut: every number is checked before it is used. Whatever is wrong with a frame costs
// that frame, and whatever is wrong with the chain of frames ends the movie there.
//
// Three sides share it: the pack's reader ends a read on its thread, the audio thread takes the sound, and the game's main thread does all
// else. So everything but start(), picture() and what only looks is called with interrupts off. All of it is short.
#pragma once

namespace gxb::thp {

constexpr unsigned kHeadBytes = 48, kPartsBytes = 48;

struct Info {
    unsigned frames, buffer_bytes;  // the largest frame
    unsigned first_at, first_bytes;
    unsigned parts_at;
    float rate;  // pictures a second
    int width, height;
    int parts;                      // 1: no sound
    int channels, hertz, tracks;
};

// The first kHeadBytes of the file, then the kPartsBytes at info.parts_at, or what there is of them. Null, or what is wrong.
const char* read_head(const unsigned char* head, unsigned file_bytes, Info& info);
const char* read_parts(const unsigned char* parts, unsigned bytes, Info& info);

struct Read {
    unsigned char* to;
    unsigned at, bytes;
};

class Movie {
public:
    static constexpr int kBuffers = 20;       // as on the Wii: two thirds of a second
    static constexpr int kBurst = 8;          // free ones before it reads again, and then all at once: every other load in between costs
                                              // the way there and back
    static constexpr int kReady = 8;          // frames that are there before it goes on after a wait
    static constexpr int kPatience = 600;     // steps without a frame, 10 s, after which it ends

    void start(const Info& info, unsigned file_bytes, unsigned char* buffers);  // of kBuffers frames, each a multiple of 32 bytes
    const Info& info() const { return info_; }

    // --- reading: one at a time ---
    bool next_read(Read* read);  // false: one is under way, or there is no room, or nothing left
    void read_done(bool good);
    bool cut() const { return cut_; }  // it ends before its last frame
    bool waiting() const { return waiting_; }  // for the first frames, or later for new ones: sound and pictures stand still

    // --- the sound, on the audio thread ---
    bool has_sound() const { return info_.parts == 2; }
    void take(short* left, short* right, int count);  // the next samples. Silence when they aren't there
    unsigned sound_at() const;   // where the next sample belongs: frames, in 256ths
    bool sound_over() const { return heard_ >= end_; }
    void sound_plays(bool plays) { sound_plays_ = plays; }  // false: nobody calls take(), and the frames don't wait for it

    // --- the picture, on the main thread ---
    // In each step of the game, 1001 / 60000 s. False: the movie is over.
    bool step();
    // The sound that is heard belongs there, in 256ths of a frame. The pictures come evenly, by the steps, and are moved by whole ones
    // when they are off by more than three quarters of one.
    void follow(unsigned heard);
    // The frame whose picture is to be shown now, or -1: the last one stays.
    int due() const;
    const unsigned char* picture(int frame, unsigned* bytes) const;
    void shown(int frame);       // its buffer may be used again

    // For the log: pictures left out, pictures that stayed longer, times that it stood still, frames without good sound
    struct Counts { unsigned dropped, held, waits, bad_sound; } counts;

private:
    struct Frame { unsigned picture, picture_bytes, sound, sound_bytes; };
    struct Side { const unsigned char* data; short c[8][2]; int y1, y2; unsigned head; };

    unsigned char* buffer(unsigned frame) const { return buffers_ + frame % kBuffers * room_; }
    void begin_sound();
    static int next(Side& side, unsigned n);

    Info info_;
    unsigned char* buffers_;
    unsigned room_, file_;
    unsigned at_, bytes_;              // the next frame in the file
    volatile unsigned read_, heard_, shown_;  // frames that are there; that the sound is in; whose picture comes next at the earliest
    volatile unsigned end_;            // frames in all
    volatile bool reading_, filling_, waiting_, sound_plays_;
    bool cut_;
    Frame frames_[kBuffers];
    // the sound's
    Side sides_[2];
    unsigned samples_, taken_;         // of the frame; 0, 0: it hasn't begun
    bool silent_;
    // the picture's
    unsigned position_, pace_;         // frames in 65536ths, and how many a step has
    int waited_;                       // steps without a new frame
    int before_sound_;                 // steps that the first picture has waited for the sound
    bool heard_any_;
};

}  // namespace gxb::thp
